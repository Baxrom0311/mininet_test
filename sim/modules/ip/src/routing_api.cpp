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

void RouteApi::set_redistribution_sink(RouteProto proto, std::int64_t source_id, RedistSink sink) {
    if (md_ == nullptr) return;
    md_->fib.set_redist_sink(proto, source_id, std::move(sink));
}

void RouteApi::clear_redistribution_sink(RouteProto proto, std::int64_t source_id) {
    if (md_ == nullptr) return;
    md_->fib.clear_redist_sink(proto, source_id);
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
