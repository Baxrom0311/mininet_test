#include "harness.hpp"

#include <algorithm>
#include <cstdlib>
#include <utility>

// A link the builder could not create would silently change the topology under a test, so the
// builder refuses to carry on instead.
#define REQUIRE_LINK(expr)        \
    do {                          \
        if (!(expr)) std::abort(); \
    } while (false)

#include "netlab/udp/formats.hpp"

namespace netlab::udp::testing {

using namespace process::kp;
using process::AttrValue;
using process::Binder;
using process::FsmDef;
using process::IntrptType;
using process::ModuleAttrs;
using process::ModuleKind;
using process::ObjType;
using process::StreamAttrs;

std::mutex& log_mutex() {
    static std::mutex m;
    return m;
}

// ---- AppStub -----------------------------------------------------------------------------------

const FsmDef& AppStub::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "app_stub";
        d.initial = "init";
        d.states = {{"init", true, "init", "", ""}, {"wait", false, "", "wait", ""}};
        d.transitions = {{"init", "wait", "default", "", "tr_0"}, {"wait", "wait", "", "", "tr_1"}};
        d.intrpts.begsim = true;
        return d;
    }();
    return def;
}

void AppStub::bind(Binder& b) {
    b.exec("init", &AppStub::init_enter);
    b.exec("wait", &AppStub::wait_exit);
}

void AppStub::init_enter() {
    // An application registers nothing in the process registry: that is how TPAL tells an
    // application neighbour from a transport neighbour.
    const ObjId self = op_id_self().value_or(process::kInvalidObjId);
    tpal_ = tpal_module_of(self).value_or(process::kInvalidObjId);
    if (hooks_->wake_at) (void)op_intrpt_schedule_self(*hooks_->wake_at, hooks_->wake_code);
    if (hooks_->on_init) hooks_->on_init(*this);
}

void AppStub::wait_exit() {
    const process::Interrupt& in = intrpt();
    if (tpal_ == process::kInvalidObjId) {
        const ObjId self = op_id_self().value_or(process::kInvalidObjId);
        tpal_ = tpal_module_of(self).value_or(process::kInvalidObjId);
    }
    if (in.type == IntrptType::Self && in.code == hooks_->wake_code) {
        if (hooks_->on_wake) hooks_->on_wake(*this);
        return;
    }
    AppEvent e;
    e.module = module().hname();
    e.type = in.type;
    e.code = in.code;
    e.strm = in.strm;
    e.time = in.time;
    if (auto ind = tpal_indication()) e.ind = *ind;
    if (in.type == IntrptType::Stream && hooks_->take_packets) {
        if (auto pk = op_pk_get(in.strm)) {
            e.pk = pk->id();
            e.pk_bits = pk->size_bits();
            (void)op_pk_destroy(*pk);
        }
    }
    if (hooks_->log) {
        std::lock_guard lk(log_mutex());
        hooks_->log->push_back(std::move(e));
    }
    if (hooks_->on_intrpt) hooks_->on_intrpt(*this, in);
}

// ---- IpEncapStub -------------------------------------------------------------------------------

const FsmDef& IpEncapStub::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "ip_encap_stub";
        d.initial = "init";
        d.states = {{"init", false, "init", "init_exit", ""}, {"wait", false, "", "wait", ""}};
        d.transitions = {{"init", "wait", "default", "", "tr_0"}, {"wait", "wait", "", "", "tr_1"}};
        d.attributes = {{"data rate", AttrValue{0.0}, "bits/sec", "0 = no transmission delay", {}}};
        d.intrpts.begsim = true;
        return d;
    }();
    return def;
}

void IpEncapStub::bind(Binder& b) {
    b.exec("init", &IpEncapStub::init_enter);
    b.exec("init_exit", &IpEncapStub::init_exit);
    b.exec("wait", &IpEncapStub::wait_exit);
}

void IpEncapStub::init_enter() {
    own_mod_ = op_id_self().value_or(process::kInvalidObjId);
    own_node_ = op_topo_parent(own_mod_).value_or(process::kInvalidObjId);
    own_addr_ = InetAddress::parse(op_ima_obj_attr_get_str(own_node_, "Primary IP Address").value_or(std::string{}))
                    .value_or(InetAddress::invalid());
    data_rate_ = op_ima_obj_attr_get_dbl(own_mod_, "data rate").value_or(0.0);
    (void)op_pro_registry_register("ip_encap_stub");
    if (auto self = op_pro_self()) {
        (void)op_pro_registry_attr_set(*self, "protocol", AttrValue{std::string(kProtocolIpEncap)});
        (void)op_pro_registry_attr_set(*self, "node objid", AttrValue{static_cast<std::int64_t>(own_node_)});
        (void)op_pro_registry_attr_set(*self, "module objid", AttrValue{static_cast<std::int64_t>(own_mod_)});
        (void)op_pro_registry_attr_set(*self, "primary address", AttrValue{own_addr_.to_string()});
    }
    (void)op_intrpt_schedule_self(op_sim_time().value_or(SimTime{}), 0);
}

void IpEncapStub::init_exit() {
    // Every output stream above index 0 reaches one peer node; its address is the route.
    const int outs = op_topo_assoc_count(own_mod_, process::TopoAssoc::Out, ObjType::Stream).value_or(0);
    for (int i = 0; i < outs; ++i) {
        auto s = op_topo_assoc(own_mod_, process::TopoAssoc::Out, ObjType::Stream, i);
        if (!s) continue;
        int idx = -1;
        if (auto v = op_ima_obj_attr_get(*s, "src stream"))
            if (const auto* n = std::get_if<std::int64_t>(&*v)) idx = static_cast<int>(*n);
        if (idx < kFirstNetStrm) continue;
        const ObjId peer = op_topo_connect(*s, own_mod_).value_or(process::kInvalidObjId);
        const ObjId peer_node = op_topo_parent(peer).value_or(process::kInvalidObjId);
        auto addr = InetAddress::parse(
            op_ima_obj_attr_get_str(peer_node, "Primary IP Address").value_or(std::string{}));
        if (!addr || !addr->valid()) continue;
        routes_.push_back(Route{*addr, idx});
    }
    std::sort(routes_.begin(), routes_.end(),
              [](const Route& a, const Route& b) { return a.out_strm < b.out_strm; });
}

int IpEncapStub::route_to(const InetAddress& dest) const {
    for (const Route& r : routes_)
        if (r.addr == dest) return r.out_strm;
    // Broadcast and multicast leave on the lowest-numbered peer stream, which is all a
    // single-interface stand-in can do.
    if ((dest.is_limited_broadcast() || dest.is_multicast()) && !routes_.empty()) return routes_.front().out_strm;
    return -1;
}

void IpEncapStub::wait_exit() {
    if (op_intrpt_type().value_or(IntrptType::Invalid) != IntrptType::Stream) return;
    const int strm = op_intrpt_strm().value_or(-1);
    auto pk = op_pk_get(strm);
    if (!pk) return;

    if (strm == kStrmUp) {
        // Downwards: read the request ICI, route by destination address and carry the datagram
        // to that peer, attaching the indication ICI the receiving side will install.
        std::string dest;
        int tos = 0;
        if (auto ici = op_intrpt_ici(); ici && *ici) {
            dest = op_ici_attr_get_str(**ici, "dest_addr").value_or(std::string{});
            tos = static_cast<int>(op_ici_attr_get_int64(**ici, "Type of Service").value_or(0));
        }
        const int out = route_to(InetAddress::parse(dest).value_or(InetAddress::invalid()));
        if (out < 0) {
            ++unroutable_;
            (void)op_pk_destroy(*pk);
            return;
        }
        auto ind = op_ici_create(formats::inet_encap_ind_name);
        if (!ind) {
            (void)op_pk_destroy(*pk);
            return;
        }
        (void)op_ici_attr_set_str(*ind, "src_addr", own_addr_.to_string());
        (void)op_ici_attr_set_str(*ind, "dest_addr", dest);
        (void)op_ici_attr_set_int64(*ind, "Type of Service", tos);
        (void)op_ici_attr_set_int64(*ind, "incoming_intf_index", 0);
        (void)op_pk_ici_set(*pk, std::move(*ind));
        const SimTime tx = data_rate_ > 0
                               ? SimTime::from_seconds(static_cast<double>(pk->size_bits()) / data_rate_)
                               : SimTime{};
        ++forwarded_;
        (void)op_pk_send_delayed(std::move(*pk), out, tx);
        return;
    }
    // Upwards: install the indication ICI the sender attached and hand the datagram to udp.
    if (auto* ici = pk->ici_mut()) {
        packet::Ici copy = *ici;
        (void)op_ici_attr_set_str(copy, "interface_received", own_addr_.to_string());
        pk->clear_ici();
        (void)op_ici_install(std::move(copy));
    }
    (void)op_pk_send_forced(std::move(*pk), kStrmUp);
}

// ---- builder -----------------------------------------------------------------------------------

void register_test_models(Network& net, const std::string& app_model, std::shared_ptr<AppHooks> hooks) {
    (void)net.models().add(app_model,
                           [hooks] { return std::unique_ptr<Process>(std::make_unique<AppStub>(hooks)); });
    (void)net.models().add<IpEncapStub>("ip_encap_stub");
}

namespace {
void join(Network& net, ObjId a, ObjId b, int a_out, int b_in, int b_out, int a_in) {
    StreamAttrs down;
    down.src_index = a_out;
    down.dest_index = b_in;
    (void)net.add_stream(a, b, down);
    StreamAttrs up;
    up.src_index = b_out;
    up.dest_index = a_in;
    (void)net.add_stream(b, a, up);
}
ObjId add_module(Network& net, ObjId node, const std::string& name, const std::string& model) {
    ModuleAttrs a;
    a.process_model = model;
    return net.add_module(node, name, ModuleKind::Processor, a).value_or(process::kInvalidObjId);
}
}  // namespace

NodeModules add_node(Network& net, const std::string& name, const std::string& address, const std::string& app_model,
                     kernel::PartitionId part, bool with_ip) {
    NodeModules n;
    n.node = net.add_node(name, part).value_or(process::kInvalidObjId);
    net.set_attr(n.node, "Primary IP Address", AttrValue{address});
    n.app = add_module(net, n.node, "application", app_model);
    n.tpal = add_module(net, n.node, "tpal", std::string(kTpalModel));
    n.udp = add_module(net, n.node, "udp", std::string(kUdpModel));
    // app <-> tpal: tpal's output 0 faces the application, input 0 is fed by it.
    join(net, n.app, n.tpal, 0, 0, 0, 0);
    // tpal <-> udp: tpal's output 1 and input 1 face the transport.
    join(net, n.tpal, n.udp, 1, 0, 0, 1);
    if (with_ip) {
        n.ip = add_module(net, n.node, "ip_encap", "ip_encap_stub");
        // udp <-> ip_encap: udp's output/input 1 face IP, the stub's 0 faces udp.
        join(net, n.udp, n.ip, 1, IpEncapStub::kStrmUp, IpEncapStub::kStrmUp, 1);
    }
    return n;
}

NodeModules add_udp_node(Network& net, const std::string& name, const std::string& address,
                         const std::string& app_model, kernel::PartitionId part, bool with_ip) {
    NodeModules n;
    n.node = net.add_node(name, part).value_or(process::kInvalidObjId);
    net.set_attr(n.node, "Primary IP Address", AttrValue{address});
    n.app = add_module(net, n.node, "application", app_model);
    n.udp = add_module(net, n.node, "udp", std::string(kUdpModel));
    join(net, n.app, n.udp, 0, 0, 0, 0);
    if (with_ip) {
        n.ip = add_module(net, n.node, "ip_encap", "ip_encap_stub");
        join(net, n.udp, n.ip, 1, IpEncapStub::kStrmUp, IpEncapStub::kStrmUp, 1);
    }
    return n;
}

void link(Network& net, const NodeModules& a, const NodeModules& b, SimTime delay, double data_rate) {
    // Each new link takes the next free stream index on both stubs, so a node may have several
    // peers and the stub can route between them.
    const auto next_out = [&net](ObjId m) {
        return static_cast<int>(net.associations(m, process::TopoAssoc::Out, ObjType::Stream).size());
    };
    const auto next_in = [&net](ObjId m) {
        return static_cast<int>(net.associations(m, process::TopoAssoc::In, ObjType::Stream).size());
    };
    StreamAttrs ab;
    ab.src_index = next_out(a.ip);
    ab.dest_index = next_in(b.ip);
    ab.delay = delay;
    REQUIRE_LINK(net.add_stream(a.ip, b.ip, ab));
    StreamAttrs ba;
    ba.src_index = next_out(b.ip);
    ba.dest_index = next_in(a.ip);
    ba.delay = delay;
    REQUIRE_LINK(net.add_stream(b.ip, a.ip, ba));
    net.set_attr(a.ip, "data rate", AttrValue{data_rate});
    net.set_attr(b.ip, "data rate", AttrValue{data_rate});
}

std::vector<process::Sample> stat(const Network& net, ObjId module, std::string_view name) {
    if (const auto* s = net.local_stat(module, name)) return *s;
    return {};
}

}  // namespace netlab::udp::testing
