#pragma once
// Test harness: builds small IP networks (host/router nodes with app + ip_encap + ip modules)
// and a scriptable transport stub that sits above ip_encap.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "netlab/ip/ip.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/module.hpp"

namespace netlab::ip::testing {

using namespace netlab::process;
using netlab::SimTime;
namespace netaddr = netlab::netaddr;
using netaddr::Ipv4Address;

inline SimTime sec(double s) { return SimTime::from_seconds(s); }

inline constexpr std::string_view kPduFormat = "udp_test_pdu";
// The "inet" form of the encapsulation request: the same fields `ip_encap` reads, with the two
// addresses as canonical text. This is the shape the transport layer installs.
inline constexpr std::string_view kInetReqFormat = "inet_encap_req_test";

// Interrupt-code stride between two scripted transmissions: code = spec index * stride +
// repetition. A `count` at or above the stride is rejected rather than silently folded.
inline constexpr int kSendCodeStride = 1'000'000;

// One scripted transmission.
struct SendSpec {
    double at = 1.0;
    std::string dest;
    std::string src;                  // empty = let IP choose
    std::uint64_t payload_bits = 8000;
    std::uint32_t tos = 0;
    std::int32_t ttl = kTtlUnset;
    bool df = false;
    std::int32_t out_intf = kIfaceInvalid;
    // A routing protocol multicasting to the link-local control block names the outgoing
    // interface here instead of in `out_intf_index`.
    std::int32_t mcast_port = -1;
    std::uint32_t src_port = 1024;
    std::uint32_t dest_port = 80;
    int count = 1;
    double interval = 0;
    std::int32_t protocol_override = proto::unspecified;  // ICI is built for the app's protocol
    // Install the request ICI in the "inet" form, whose addresses are canonical text rather than
    // int32 (the form the transport layer fills for a protocol that may carry either address
    // family). `ip_encap` must accept both.
    bool inet_addresses = false;
};

struct Rx {
    SimTime time{};
    Ipv4Address src{};
    Ipv4Address dest{};
    std::uint64_t bits = 0;
    std::uint32_t tos = 0;
    bool ce = false;
    std::int32_t incoming_iface = kIfaceInvalid;
    packet::PacketId id = 0;
};

struct AppHooks {
    std::string protocol = "udp";
    std::vector<SendSpec> sends;
    std::vector<Rx> rx;
    std::uint64_t sent = 0;
};

// The transport stub: registers `protocol` in the process registry, sends the scripted packets
// with an `ip_encap_req_v4` ICI and records what comes back up.
class TestApp final : public Process {
public:
    explicit TestApp(std::shared_ptr<AppHooks> h) : hooks_(std::move(h)) {
        def_.model = "ip_test_app";
        def_.initial = "init";
        def_.states = {{"init", true, "", "init", ""}, {"wait", false, "", "wake", ""}};
        def_.transitions = {{"init", "wait", "default", "", "tr_0"}, {"wait", "wait", "", "", "tr_1"}};
        def_.intrpts.begsim = true;
    }
    const FsmDef& fsm() const override { return def_; }
    void bind(Binder& b) override {
        b.exec("init", &TestApp::init_exit);
        b.exec("wake", &TestApp::wake_exit);
    }

private:
    void init_exit() {
        using namespace kp;
        const ObjId module = op_id_self().value_or(kInvalidObjId);
        const ObjId node = op_id_parent(module).value_or(kInvalidObjId);
        (void)oms::oms_pr_process_register(node, module, self(), hooks_->protocol);
        (void)oms::oms_pr_attr_set(self(), "protocol", AttrValue{hooks_->protocol});
        for (std::size_t k = 0; k < hooks_->sends.size(); ++k) {
            const SendSpec& s = hooks_->sends[k];
            // The specification index and the repetition number share one interrupt code. The
            // stride has to be larger than any `count`, or repetitions spill into the next
            // specification's range and are sent as (or mistaken for) its packets.
            if (s.count >= kSendCodeStride) {
                std::fputs("ipnet.hpp: SendSpec::count is too large for the interrupt code\n", stderr);
                std::abort();
            }
            for (int i = 0; i < s.count; ++i) {
                const double at = s.at + static_cast<double>(i) * s.interval;
                (void)op_intrpt_schedule_self(SimTime::from_seconds(at),
                                              static_cast<int>(k) * kSendCodeStride + i);
            }
        }
    }

    void wake_exit() {
        using namespace kp;
        const IntrptType t = op_intrpt_type().value_or(IntrptType::Invalid);
        if (t == IntrptType::Self) {
            const int code = op_intrpt_code().value_or(0);
            const auto index = static_cast<std::size_t>(code / kSendCodeStride);
            if (index < hooks_->sends.size()) send(hooks_->sends[index]);
            return;
        }
        if (t != IntrptType::Stream) return;
        const int strm = op_intrpt_strm().value_or(-1);
        auto pk = op_pk_get(strm);
        if (!pk) return;
        Rx r;
        r.time = op_sim_time().value_or(SimTime{});
        r.bits = pk->size_bits();
        r.id = pk->id();
        if (const packet::Ici* ici = op_intrpt_ici().value_or(nullptr); ici != nullptr) {
            if (auto v = ici->get_int("src_addr")) r.src = Ipv4Address{static_cast<std::uint32_t>(*v)};
            if (auto v = ici->get_int("dest_addr")) r.dest = Ipv4Address{static_cast<std::uint32_t>(*v)};
            if (auto v = ici->get_int("Type of Service")) r.tos = static_cast<std::uint32_t>(*v);
            if (auto v = ici->get_int("congestion_experienced")) r.ce = *v != 0;
            if (auto v = ici->get_int("incoming_intf_index")) r.incoming_iface = static_cast<std::int32_t>(*v);
        }
        hooks_->rx.push_back(r);
        (void)op_pk_destroy(*pk);
    }

    void send(const SendSpec& s) {
        using namespace kp;
        auto pdu = op_pk_create_fmt(kPduFormat);
        if (!pdu) return;
        (void)pdu->set_uint("src_port", s.src_port);
        (void)pdu->set_uint("dest_port", s.dest_port);
        pdu->set_abstract_size(s.payload_bits);
        auto ici = op_ici_create(s.inet_addresses ? kInetReqFormat : fmt_name::encap_req_v4);
        if (!ici) {
            (void)op_pk_destroy(*pdu);
            return;
        }
        auto dest = Ipv4Address::parse(s.dest).value_or(Ipv4Address{});
        if (s.inet_addresses) {
            (void)op_ici_attr_set_str(*ici, "dest_addr", dest.to_string());
            (void)op_ici_attr_set_str(*ici, "src_addr", s.src);
        } else {
            (void)op_ici_attr_set_int64(*ici, "dest_addr", static_cast<std::int64_t>(dest.value()));
            if (s.src.empty()) {
                (void)op_ici_attr_set_int64(*ici, "src_addr", -16843010);
            } else {
                auto src = Ipv4Address::parse(s.src).value_or(Ipv4Address{});
                (void)op_ici_attr_set_int64(*ici, "src_addr", static_cast<std::int64_t>(src.value()));
            }
        }
        (void)op_ici_attr_set_int32(*ici, "Type of Service", static_cast<std::int32_t>(s.tos));
        (void)op_ici_attr_set_int32(*ici, "TTL", s.ttl);
        (void)op_ici_attr_set_int32(*ici, "ECN", 0);
        (void)op_ici_attr_set_int32(*ici, "out_intf_index", s.out_intf);
        (void)op_ici_attr_set_int32(*ici, "multicast_major_port", s.mcast_port);
        (void)op_ici_attr_set_int32(*ici, "version", 4);
        (void)op_ici_attr_set_int32(*ici, "DF", s.df ? 1 : 0);
        (void)op_ici_install(std::move(*ici));
        ++hooks_->sent;
        (void)op_pk_send(std::move(*pdu), 0);
        (void)op_ici_install(std::nullopt);
    }

    std::shared_ptr<AppHooks> hooks_;
    FsmDef def_;
};

// A node: app, ip_encap and ip, with the stream pairs wired up. Interfaces get stream index
// k + 1 on the ip module, and the stream is tagged with `ip addr index` = k so that the model
// discovers it the way the spec describes.
struct Node {
    std::string name;
    ObjId node = kInvalidObjId;
    ObjId app = kInvalidObjId;
    ObjId encap = kInvalidObjId;
    ObjId ip = kInvalidObjId;
    std::shared_ptr<AppHooks> hooks;
    std::size_t interfaces = 0;
};

class Topology {
public:
    explicit Topology(NetworkConfig cfg = {}) : net_(cfg) {
        register_models(net_);
        packet::FormatDef d;
        d.name = std::string(kPduFormat);
        d.fields = {packet::FieldDef::uint_("src_port", 16), packet::FieldDef::uint_("dest_port", 16)};
        (void)net_.formats().add(std::move(d));
        packet::FormatDef r;
        r.name = std::string(kInetReqFormat);
        r.fields = {packet::FieldDef::string("dest_addr"),        packet::FieldDef::string("src_addr"),
                    packet::FieldDef::int_("Type of Service", 32), packet::FieldDef::int_("TTL", 32),
                    packet::FieldDef::int_("ECN", 32),            packet::FieldDef::int_("DF", 32),
                    packet::FieldDef::int_("out_intf_index", 32), packet::FieldDef::int_("connection_class", 32),
                    packet::FieldDef::int_("version", 32)};
        (void)net_.formats().add(std::move(r));
    }

    Network& net() { return net_; }

    Node& add(const std::string& name, const NodeIpConfig& cfg, kernel::PartitionId partition = 0,
              std::string protocol = "udp") {
        Node n;
        n.name = name;
        n.node = *net_.add_node(name, partition);
        n.hooks = std::make_shared<AppHooks>();
        n.hooks->protocol = std::move(protocol);
        const std::string model = "ip_test_app_" + name;
        auto hooks = n.hooks;
        (void)net_.models().add(model, [hooks] { return std::unique_ptr<Process>(std::make_unique<TestApp>(hooks)); });

        ModuleAttrs app_attrs;
        app_attrs.process_model = model;
        n.app = *net_.add_module(n.node, "app", ModuleKind::Processor, app_attrs);
        ModuleAttrs encap_attrs;
        encap_attrs.process_model = std::string(kModelEncap);
        n.encap = *net_.add_module(n.node, "ip_encap", ModuleKind::Processor, encap_attrs);
        ModuleAttrs ip_attrs;
        ip_attrs.process_model = std::string(kModelDispatch);
        n.ip = *net_.add_module(n.node, "ip", ModuleKind::Processor, ip_attrs);

        // app <-> ip_encap on stream 0 of both, ip_encap <-> ip on index 1 / 0.
        (void)net_.add_stream(n.app, n.encap, StreamAttrs{0, 0, SimTime{}, IntrptMethod::Scheduled});
        (void)net_.add_stream(n.encap, n.app, StreamAttrs{0, 0, SimTime{}, IntrptMethod::Scheduled});
        (void)net_.add_stream(n.encap, n.ip, StreamAttrs{1, 0, SimTime{}, IntrptMethod::Scheduled});
        (void)net_.add_stream(n.ip, n.encap, StreamAttrs{0, 1, SimTime{}, IntrptMethod::Scheduled});

        NodeIpConfig applied = cfg;
        // A node with no interface row at all is left without a loopback too, so that the
        // `inactive` state of spec 6.1 can be reached.
        if (applied.loopbacks.empty() && !applied.interfaces.empty()) {
            applied.loopbacks.push_back(default_loopback());
        }
        n.interfaces = applied.interfaces.size();
        apply_config(net_, n.ip, applied);
        nodes_[name] = n;
        return nodes_[name];
    }

    // Connects interface `a_if` of node `a` to interface `b_if` of node `b` with `delay` in each
    // direction. Both interfaces must exist in the nodes' configurations.
    void connect(const std::string& a, std::int32_t a_if, const std::string& b, std::int32_t b_if, SimTime delay) {
        Node& na = nodes_.at(a);
        Node& nb = nodes_.at(b);
        auto s1 = net_.add_stream(na.ip, nb.ip, StreamAttrs{a_if + 1, b_if + 1, delay, IntrptMethod::Scheduled});
        auto s2 = net_.add_stream(nb.ip, na.ip, StreamAttrs{b_if + 1, a_if + 1, delay, IntrptMethod::Scheduled});
        if (s1) net_.set_attr(*s1, "ip addr index", AttrValue{static_cast<std::int64_t>(a_if)});
        if (s2) net_.set_attr(*s2, "ip addr index", AttrValue{static_cast<std::int64_t>(b_if)});
        // The destination end of each stream carries the receiving interface's row index.
        if (s1) net_.set_attr(*s1, "ip addr index dest", AttrValue{static_cast<std::int64_t>(b_if)});
        if (s2) net_.set_attr(*s2, "ip addr index dest", AttrValue{static_cast<std::int64_t>(a_if)});
    }

    Node& node(const std::string& name) { return nodes_.at(name); }
    const Node& node(const std::string& name) const { return nodes_.at(name); }

    KpStatus run(SimTime until, bool final = true) { return net_.run_until(until, final); }

    // Samples of a local statistic of a node's ip module.
    std::vector<Sample> stat(const std::string& name, std::string_view stat_name_,
                             int index = kStatIndexNone) const {
        const auto* s = net_.local_stat(nodes_.at(name).ip, stat_name_, index);
        if (s == nullptr) return {};
        return *s;
    }
    std::size_t stat_count(const std::string& name, std::string_view stat_name_, int index = kStatIndexNone) const {
        // Rate statistics are written as a sample followed by a zero: count only the non-zero ones.
        const auto s = stat(name, stat_name_, index);
        return static_cast<std::size_t>(std::count_if(s.begin(), s.end(), [](const Sample& x) {
            return x.value != 0.0;
        }));
    }
    // The ModuleData of a node (valid after the run has started).
    const ModuleData* data(const std::string& name) const {
        const ProcessorModule* m = net_.module(nodes_.at(name).ip);
        if (m == nullptr) return nullptr;
        return static_cast<const ModuleData*>(m->modmem());
    }

private:
    Network net_;
    std::map<std::string, Node> nodes_;
};

// ---- configuration shorthands ------------------------------------------------------------------

inline IfaceConfig iface(const std::string& address, const std::string& mask, std::uint32_t mtu = 1500,
                         LowerLayer lower = LowerLayer::Unspecified) {
    IfaceConfig f;
    f.name = "IF0";
    f.address = address;
    f.subnet_mask = mask;
    f.mtu = mtu;
    f.lower = lower;
    return f;
}

inline NodeIpConfig router(std::vector<IfaceConfig> ifaces, double rate = -1) {
    NodeIpConfig c;
    c.gateway = true;
    for (std::size_t k = 0; k < ifaces.size(); ++k) ifaces[k].name = "IF" + std::to_string(k);
    c.interfaces = std::move(ifaces);
    c.loopbacks.push_back(default_loopback());
    c.processing.forwarding_rate = rate;  // -1 = Efficiency Mode (no CPU delay)
    c.multipath_threshold = -1;
    return c;
}

inline NodeIpConfig host(std::vector<IfaceConfig> ifaces, const std::string& default_route = "Auto Assigned") {
    NodeIpConfig c;
    c.gateway = false;
    for (std::size_t k = 0; k < ifaces.size(); ++k) ifaces[k].name = "IF" + std::to_string(k);
    c.interfaces = std::move(ifaces);
    c.loopbacks.push_back(default_loopback());
    c.default_route = default_route;
    c.processing.forwarding_rate = -1;
    return c;
}

}  // namespace netlab::ip::testing
