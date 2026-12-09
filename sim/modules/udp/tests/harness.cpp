#include "harness.hpp"

#include <utility>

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
    auto found = process::oms::oms_pr_process_discover(own_node_, "",
                                                       {{"protocol", AttrValue{std::string(kProtocolUdp)}}});
    if (found && !found->empty())
        if (auto e = op_kp_network()->registry().entry(found->front())) udp_mod_ = e->module;
    // Streams: index 0 of each direction faces udp, index 1 faces the peer node.
    udp_in_ = kStrmUp;
    udp_out_ = kStrmUp;
    net_in_ = kStrmNet;
    net_out_ = kStrmNet;
}

void IpEncapStub::wait_exit() {
    if (op_intrpt_type().value_or(IntrptType::Invalid) != IntrptType::Stream) return;
    const int strm = op_intrpt_strm().value_or(-1);
    auto pk = op_pk_get(strm);
    if (!pk) return;

    if (strm == udp_in_) {
        // Downwards: read the request ICI and carry the datagram to the peer, attaching the
        // indication ICI the receiving side will install.
        std::string dest;
        int tos = 0;
        if (auto ici = op_intrpt_ici(); ici && *ici) {
            dest = op_ici_attr_get_str(**ici, "dest_addr").value_or(std::string{});
            tos = static_cast<int>(op_ici_attr_get_int64(**ici, "Type of Service").value_or(0));
        }
        (void)dest;
        auto ind = op_ici_create(formats::inet_encap_ind_name);
        if (!ind) {
            (void)op_pk_destroy(*pk);
            return;
        }
        (void)op_ici_attr_set_str(*ind, "src_addr", own_addr_.to_string());
        (void)op_ici_attr_set_int64(*ind, "Type of Service", tos);
        (void)op_ici_attr_set_int64(*ind, "incoming_intf_index", 0);
        (void)op_pk_ici_set(*pk, std::move(*ind));
        const SimTime tx = data_rate_ > 0
                               ? SimTime::from_seconds(static_cast<double>(pk->size_bits()) / data_rate_)
                               : SimTime{};
        ++forwarded_;
        (void)op_pk_send_delayed(std::move(*pk), net_out_, tx);
        return;
    }
    if (strm == net_in_) {
        // Upwards: install the indication ICI the sender attached and hand the datagram to udp.
        if (auto* ici = pk->ici_mut()) {
            packet::Ici copy = *ici;
            (void)op_ici_attr_set_str(copy, "dest_addr", own_addr_.to_string());
            (void)op_ici_attr_set_str(copy, "interface_received", own_addr_.to_string());
            pk->clear_ici();
            (void)op_ici_install(std::move(copy));
        }
        (void)op_pk_send_forced(std::move(*pk), udp_out_);
        return;
    }
    (void)op_pk_destroy(*pk);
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
    StreamAttrs s;
    s.src_index = IpEncapStub::kStrmNet;
    s.dest_index = IpEncapStub::kStrmNet;
    s.delay = delay;
    (void)net.add_stream(a.ip, b.ip, s);
    (void)net.add_stream(b.ip, a.ip, s);
    net.set_attr(a.ip, "data rate", AttrValue{data_rate});
    net.set_attr(b.ip, "data rate", AttrValue{data_rate});
}

std::vector<process::Sample> stat(const Network& net, ObjId module, std::string_view name) {
    if (const auto* s = net.local_stat(module, name)) return *s;
    return {};
}

}  // namespace netlab::udp::testing
