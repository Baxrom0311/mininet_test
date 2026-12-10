#include "netlab/ip/routing_api.hpp"

#include <algorithm>

namespace netlab::ip {

using namespace netlab::process;
using namespace netlab::process::kp;

RouteApi RouteApi::attach(ObjId node) {
    auto handles = oms::oms_pr_process_discover(node, "ip", {{"protocol", AttrValue{std::string("ip")}}});
    if (!handles || handles->empty()) return RouteApi{};
    auto mod = op_kp_module_of(handles->front().module);
    if (!mod) return RouteApi{};
    // A routing protocol always lives in the same node, hence the same partition, as its IP
    // module, so reaching into the module's shared memory is the same access `op_pro_modmem_*`
    // gives a child process.
    return RouteApi{static_cast<ModuleData*>((*mod)->modmem())};
}

AddResult RouteApi::install(const RouteSpec& spec) {
    if (md_ == nullptr) return AddResult{};
    NextHop hop;
    hop.addr = spec.next_hop;
    hop.metric = spec.metric;
    if (spec.out_iface != kIfaceInvalid) hop.port = PortInfo{spec.out_iface, spec.minor_port};
    AddOptions opt;
    opt.indirect_next_hop = spec.indirect_next_hop;
    const std::uint32_t distance = spec.admin_distance.value_or(default_admin_distance(spec.proto));
    return md_->fib.add(spec.prefix, hop, spec.proto, distance, spec.source_id, opt);
}

bool RouteApi::withdraw(const netaddr::Ipv4Prefix& prefix, RouteProto proto, std::int64_t source_id) {
    if (md_ == nullptr) return false;
    return md_->fib.route_delete(prefix, proto, source_id);
}

bool RouteApi::withdraw_next_hop(const netaddr::Ipv4Prefix& prefix, netaddr::Ipv4Address next_hop, RouteProto proto,
                                 std::int64_t source_id) {
    if (md_ == nullptr) return false;
    return md_->fib.entry_delete(prefix, next_hop, proto, source_id);
}

void RouteApi::set_install_hook(RouteProto proto, std::int64_t source_id, InstallHook hook) {
    if (md_ == nullptr) return;
    md_->fib.register_install_hook(proto, source_id, std::move(hook));
}

bool RouteApi::register_routing_process(RouteProto proto, std::int64_t source_id,
                                       std::vector<RouteProto> redist_sources) {
    if (md_ == nullptr) return false;
    auto self = process::kp::op_pro_self();
    if (!self) return false;
    md_->fib.register_routing_process(proto, source_id, *self, std::move(redist_sources));
    return true;
}

void RouteApi::unregister_routing_process(RouteProto proto, std::int64_t source_id) {
    if (md_ == nullptr) return;
    md_->fib.unregister_routing_process(proto, source_id);
}

RedistInfo* RouteApi::redist_info_of_current_interrupt() {
    auto ici = process::kp::op_intrpt_ici();
    if (!ici || *ici == nullptr) return nullptr;
    auto p = process::kp::op_ici_attr_get_ptr(**ici, "redist info");
    if (!p) return nullptr;
    return static_cast<RedistInfo*>(*p);
}

void RouteApi::set_link_state(std::int32_t iface, bool up) {
    if (md_ == nullptr || !md_->ifaces.valid(iface)) return;
    Iface& f = md_->ifaces.at(iface);
    if (f.link_up == up) return;
    f.link_up = up;
    auto each_range = [&](auto&& fn) {
        fn(f.primary);
        for (const AddressRange& r : f.secondary) fn(r);
    };
    if (!up) {
        each_range([&](const AddressRange& r) {
            // Only this interface's own next hop goes: two interfaces in one subnet share the
            // connected entry, and the survivor must keep forwarding (spec 13.6).
            (void)md_->fib.entry_delete(r.prefix, r.addr, RouteProto::DirectlyConnected, 0);
            if (r.prefix.length() != 32) {
                (void)md_->fib.route_delete(netaddr::Ipv4Prefix::host(r.addr), RouteProto::Local, 0);
            }
        });
        return;
    }
    if (f.status == IfaceStatus::Shutdown || !f.has_address) return;
    each_range([&](const AddressRange& r) {
        NextHop hop;
        hop.addr = r.addr;
        hop.port = PortInfo{iface, 0};
        AddOptions opt;
        opt.indirect_next_hop = true;
        (void)md_->fib.add(r.prefix, hop, RouteProto::DirectlyConnected, 0, 0, opt);
        if (r.prefix.length() != 32) {
            (void)md_->fib.add(netaddr::Ipv4Prefix::host(r.addr), hop, RouteProto::Local, 0, 0, opt);
        }
    });
}

void RouteApi::multicast_join(std::int32_t iface, netaddr::Ipv4Address group) {
    if (md_ == nullptr || !group.is_multicast()) return;
    auto& v = md_->mcast_groups[iface];
    if (std::find(v.begin(), v.end(), group) == v.end()) v.push_back(group);
}

void RouteApi::multicast_leave(std::int32_t iface, netaddr::Ipv4Address group) {
    if (md_ == nullptr) return;
    const auto it = md_->mcast_groups.find(iface);
    if (it == md_->mcast_groups.end()) return;
    auto& v = it->second;
    v.erase(std::remove(v.begin(), v.end(), group), v.end());
}

bool RouteApi::multicast_joined(std::int32_t iface, netaddr::Ipv4Address group) const {
    if (md_ == nullptr) return false;
    const auto it = md_->mcast_groups.find(iface);
    if (it == md_->mcast_groups.end()) return false;
    return std::find(it->second.begin(), it->second.end(), group) != it->second.end();
}

void RouteApi::subscribe_events(ObjId module) {
    if (md_ == nullptr) return;
    auto& v = md_->fail_rec_clients;
    if (std::find(v.begin(), v.end(), module) == v.end()) v.push_back(module);
}

void RouteApi::unsubscribe_events(ObjId module) {
    if (md_ == nullptr) return;
    auto& v = md_->fail_rec_clients;
    v.erase(std::remove(v.begin(), v.end(), module), v.end());
}

}  // namespace netlab::ip
