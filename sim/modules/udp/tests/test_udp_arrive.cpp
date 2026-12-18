// ARRIVE: demultiplexing to the owning application, the application ICI, the receive
// statistics and the silent drop of a datagram for an unbound port.
// Acceptance test 4 of sim/docs/spec-udp-apps.md section 19.
#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

#include "harness.hpp"
#include "netlab/udp/formats.hpp"

using namespace netlab;
using namespace netlab::udp;
using namespace netlab::udp::testing;
using namespace netlab::process;
using namespace netlab::process::kp;

namespace {
// What an application saw of one delivered payload.
struct Received {
    std::uint64_t bits = 0;
    std::string rem_addr, iface;
    std::int64_t rem_port = 0, local_port = 0, tos = 0, intf_index = -999;
    std::int64_t rem_addr_v4 = 0, iface_v4 = 0;
    // Fields the ARRIVE state never writes: they must carry the format's declared defaults.
    std::int64_t src_addr_v4 = 0, src_mac = 0, routing_instance = 0, status = -1, conn_class = -1, strm_index = -1,
                 local_minor_port = -1;
    std::string src_addr;
    bool inet = false;
};

// Issues a CREATE_PORT, so that one application stub can bind several ports.
int bind_port(ObjId udp_module, int port, bool inet) {
    auto ici = op_ici_create(inet ? formats::udp_command_inet_name : formats::udp_command_v3_name);
    if (!ici) return UDPC_IND_NONE;
    (void)op_ici_attr_set_int64(*ici, "local_port", port);
    (void)op_ici_attr_set_int64(*ici, "strm_index", UDPC_STRM_INDEX_UNSPEC);
    (void)op_ici_attr_set_int64(*ici, "inet_support", inet ? 1 : 0);
    (void)op_ici_attr_set_int64(*ici, "status", UDPC_IND_NONE);
    (void)op_ici_install(*ici);
    if (!op_intrpt_force_remote(UDPC_COMMAND_CREATE_PORT, udp_module)) return UDPC_IND_NONE;
    const auto& a = op_kp_module()->installed_ici();
    return a ? static_cast<int>(op_ici_attr_get_int64(*a, "status").value_or(UDPC_IND_NONE)) : UDPC_IND_NONE;
}

// Hands one datagram up to udp the way ip_encap does: the datagram on the stream from IP with
// an inet_encap_ind (or ip_encap_ind_v4) ICI installed.
void deliver_up(ObjId udp_module, int instrm, int src_port, int dest_port, std::uint64_t payload_bits,
                const std::string& src, const std::string& iface, int tos, int intf_index, bool inet = true,
                std::int64_t checksum = 0, std::int64_t length_override = -1) {
    auto ind = op_ici_create(inet ? formats::inet_encap_ind_name : formats::ip_encap_ind_v4_name);
    if (!ind) return;
    if (inet) {
        (void)op_ici_attr_set_str(*ind, "src_addr", src);
        (void)op_ici_attr_set_str(*ind, "interface_received", iface);
        (void)op_ici_attr_set_str(*ind, "dest_addr", iface);
    } else {
        const auto a = InetAddress::parse(src).value_or(InetAddress::invalid());
        const auto b = InetAddress::parse(iface).value_or(InetAddress::invalid());
        (void)op_ici_attr_set_int64(*ind, "src_addr", a.to_ipv4_int());
        (void)op_ici_attr_set_int64(*ind, "interface_received", b.to_ipv4_int());
        (void)op_ici_attr_set_int64(*ind, "dest_addr", b.to_ipv4_int());
    }
    (void)op_ici_attr_set_int64(*ind, "Type of Service", tos);
    (void)op_ici_attr_set_int64(*ind, "incoming_intf_index", intf_index);

    auto payload = op_pk_create(payload_bits);
    if (!payload) return;
    auto dgram = op_pk_create_fmt(formats::udp_dgram_v2_name);
    if (!dgram) return;
    (void)op_pk_nfd_set_int64(*dgram, formats::fd_src_port, src_port);
    (void)op_pk_nfd_set_int64(*dgram, formats::fd_dest_port, dest_port);
    (void)op_pk_nfd_set_int64(*dgram, formats::fd_length,
                              length_override >= 0 ? length_override
                                                   : static_cast<std::int64_t>(8 + payload_bits / 8));
    (void)op_pk_nfd_set_int64(*dgram, formats::fd_checksum, checksum);
    (void)op_pk_nfd_set_pkt(*dgram, formats::fd_data, std::move(*payload));
    (void)op_ici_install(*ind);
    (void)op_pk_deliver_forced(std::move(*dgram), udp_module, instrm);
}

// A node whose udp module is fed from a driver module standing in for ip_encap.
class Driver final : public Process {
public:
    using Job = std::function<void(ObjId udp_module)>;
    explicit Driver(std::shared_ptr<Job> job) : job_(std::move(job)) {}
    static const FsmDef& table() {
        static const FsmDef def = [] {
            FsmDef d;
            d.model = "driver";
            d.initial = "init";
            d.states = {{"init", false, "init", "init_exit", ""}, {"wait", false, "", "wait", ""}};
            d.transitions = {{"init", "wait", "default", "", "tr_0"}, {"wait", "wait", "", "", "tr_1"}};
            d.intrpts.begsim = true;
            return d;
        }();
        return def;
    }
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override {
        b.exec("init", &Driver::init_enter);
        b.exec("init_exit", &Driver::init_exit);
        b.exec("wait", &Driver::wait_exit);
    }

private:
    void init_enter() {
        const ObjId self = op_id_self().value_or(kInvalidObjId);
        const ObjId node = op_topo_parent(self).value_or(kInvalidObjId);
        (void)op_pro_registry_register("driver");
        if (auto h = op_pro_self()) {
            (void)op_pro_registry_attr_set(*h, "protocol", AttrValue{std::string(kProtocolIpEncap)});
            (void)op_pro_registry_attr_set(*h, "node objid", AttrValue{static_cast<std::int64_t>(node)});
            (void)op_pro_registry_attr_set(*h, "module objid", AttrValue{static_cast<std::int64_t>(self)});
            (void)op_pro_registry_attr_set(*h, "primary address", AttrValue{std::string("10.0.0.1")});
        }
        (void)op_intrpt_schedule_self(op_sim_time().value_or(SimTime{}), 0);
    }
    void init_exit() { (void)op_intrpt_schedule_self(SimTime::from_seconds(2), 1); }
    void wait_exit() {
        if (op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Self &&
            op_intrpt_code().value_or(0) == 1) {
            const ObjId self = op_id_self().value_or(kInvalidObjId);
            const ObjId node = op_topo_parent(self).value_or(kInvalidObjId);
            auto found =
                oms::oms_pr_process_discover(node, "", {{"protocol", AttrValue{std::string(kProtocolUdp)}}});
            if (found && !found->empty())
                if (auto e = op_kp_network()->registry().entry(found->front())) (*job_)(e->module);
            return;
        }
        if (op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Stream)
            if (auto pk = op_pk_get(op_intrpt_strm().value_or(-1))) (void)op_pk_destroy(*pk);
    }
    std::shared_ptr<Job> job_;
};

struct Fixture {
    NetworkConfig cfg{};
    Network net{cfg};
    std::vector<Received> got;
    std::shared_ptr<AppHooks> hooks = std::make_shared<AppHooks>();
    std::shared_ptr<Driver::Job> job = std::make_shared<Driver::Job>();
    NodeModules n;

    Fixture() {
        (void)register_udp(net);
        auto j = job;
        (void)net.models().add("driver", [j] { return std::unique_ptr<Process>(std::make_unique<Driver>(j)); });
        // Record every payload the application receives, with the ICI udp installed.
        auto* out = &got;
        hooks->take_packets = false;
        hooks->on_intrpt = [out](Process&, const Interrupt& in) {
            if (in.type != IntrptType::Stream) return;
            Received r;
            if (auto pk = op_pk_get(in.strm)) {
                r.bits = pk->size_bits();
                (void)op_pk_destroy(*pk);
            }
            if (auto ici = op_intrpt_ici(); ici && *ici) {
                const packet::Ici& i = **ici;
                r.inet = op_ici_format(i).value_or(std::string{}) == formats::udp_command_inet_name;
                if (r.inet) {
                    r.rem_addr = op_ici_attr_get_str(i, "rem_addr").value_or(std::string{});
                    r.iface = op_ici_attr_get_str(i, "interface received").value_or(std::string{});
                } else {
                    r.rem_addr_v4 = op_ici_attr_get_int64(i, "rem_addr").value_or(0);
                    r.iface_v4 = op_ici_attr_get_int64(i, "interface received").value_or(0);
                }
                r.rem_port = op_ici_attr_get_int64(i, "rem_port").value_or(0);
                r.local_port = op_ici_attr_get_int64(i, "local_port").value_or(0);
                r.tos = op_ici_attr_get_int64(i, "Type of Service").value_or(0);
                r.intf_index = op_ici_attr_get_int64(i, "incoming_intf_index").value_or(-999);
                if (r.inet) r.src_addr = op_ici_attr_get_str(i, "src_addr").value_or(std::string("(absent)"));
                else r.src_addr_v4 = op_ici_attr_get_int64(i, "src_addr").value_or(0);
                r.src_mac = op_ici_attr_get_int64(i, "src_mac_addr").value_or(0);
                r.routing_instance = op_ici_attr_get_int64(i, "routing instance").value_or(0);
                r.status = op_ici_attr_get_int64(i, "status").value_or(-1);
                r.conn_class = op_ici_attr_get_int64(i, "connection_class").value_or(-1);
                r.strm_index = op_ici_attr_get_int64(i, "strm_index").value_or(-1);
                r.local_minor_port = op_ici_attr_get_int64(i, "local_minor_port").value_or(-1);
            }
            std::lock_guard lk(log_mutex());
            out->push_back(std::move(r));
        };
    }
    void build() {
        register_test_models(net, "app", hooks);
        n.node = *net.add_node("host", 0);
        net.set_attr(n.node, "Primary IP Address", AttrValue{std::string("10.0.0.1")});
        ModuleAttrs a;
        a.process_model = "app";
        n.app = *net.add_module(n.node, "application", ModuleKind::Processor, a);
        a.process_model = std::string(kUdpModel);
        n.udp = *net.add_module(n.node, "udp", ModuleKind::Processor, a);
        a.process_model = "driver";
        n.ip = *net.add_module(n.node, "ip_encap", ModuleKind::Processor, a);
        StreamAttrs s;
        s.src_index = 0;
        s.dest_index = 0;
        (void)net.add_stream(n.app, n.udp, s);
        (void)net.add_stream(n.udp, n.app, s);
        s.src_index = 1;
        s.dest_index = 0;
        (void)net.add_stream(n.udp, n.ip, s);
        s.src_index = 0;
        s.dest_index = 1;
        (void)net.add_stream(n.ip, n.udp, s);
    }
};
}  // namespace

TEST_CASE("a datagram is demultiplexed to the port's owner with a filled ICI") {
    Fixture f;
    f.hooks->wake_at = SimTime::from_seconds(1);
    ObjId udp_mod = kInvalidObjId;
    f.hooks->on_wake = [&](Process&) {
        CHECK(bind_port(udp_mod, 5000, true) == UDPC_IND_SUCCESS);
        CHECK(bind_port(udp_mod, 5001, false) == UDPC_IND_SUCCESS);
    };
    *f.job = [](ObjId udp) {
        deliver_up(udp, 1, 6000, 5000, 8000, "192.0.2.9", "10.0.0.1", 4, 2);
        deliver_up(udp, 1, 6001, 5001, 800, "192.0.2.10", "10.0.0.1", 5, 3, /*inet=*/false);
    };
    f.build();
    udp_mod = f.n.udp;
    REQUIRE(f.net.run_until(SimTime::from_seconds(3)));

    REQUIRE(f.got.size() == 2);
    const Received& a = f.got[0];
    CHECK(a.inet);
    CHECK(a.bits == 8000);  // the payload alone; the UDP header was thrown away
    CHECK(a.rem_addr == "192.0.2.9");
    CHECK(a.iface == "10.0.0.1");
    CHECK(a.rem_port == 6000);
    CHECK(a.local_port == 5000);
    CHECK(a.tos == 4);
    CHECK(a.intf_index == 2);

    // The second block asked for the IPv4-integer form, so it gets integers.
    const Received& b = f.got[1];
    CHECK_FALSE(b.inet);
    CHECK(b.rem_addr_v4 == InetAddress{netaddr::Ipv4Address{192, 0, 2, 10}}.to_ipv4_int());
    CHECK(b.iface_v4 == InetAddress{netaddr::Ipv4Address{10, 0, 0, 1}}.to_ipv4_int());
    CHECK(b.local_port == 5001);
    CHECK(b.tos == 5);

    auto pkts = stat(f.net, f.n.udp, "UDP.Traffic Received (Packets/Sec)");
    auto bytes = stat(f.net, f.n.udp, "UDP.Traffic Received (Bytes/Sec)");
    REQUIRE(pkts.size() == 4);
    CHECK(pkts[0].value == 1.0);
    CHECK(pkts[1].value == 0.0);
    REQUIRE(bytes.size() == 4);
    CHECK(bytes[0].value == 1008.0);  // header included
    CHECK(bytes[1].value == 0.0);
    CHECK(bytes[2].value == 108.0);
}

TEST_CASE("the checksum is never verified and the length field is never used") {
    // RFC 768 allows a zero checksum to mean "none"; this model goes further and neither
    // computes nor checks one, so a datagram with a wrong checksum is delivered unchanged. The
    // length field is likewise carried but never read on receipt: the payload's own size is
    // what counts.
    Fixture f;
    f.hooks->wake_at = SimTime::from_seconds(1);
    ObjId udp_mod = kInvalidObjId;
    f.hooks->on_wake = [&](Process&) { CHECK(bind_port(udp_mod, 5000, true) == UDPC_IND_SUCCESS); };
    *f.job = [](ObjId udp) {
        // A checksum that could not be right for this payload, and a length field that disagrees
        // with the payload by a long way.
        deliver_up(udp, 1, 6000, 5000, 8000, "192.0.2.9", "10.0.0.1", 0, 0, true, 0xFFFF, 1);
        deliver_up(udp, 1, 6000, 5000, 800, "192.0.2.9", "10.0.0.1", 0, 0, true, 0x1234, 60000);
    };
    f.build();
    udp_mod = f.n.udp;
    REQUIRE(f.net.run_until(SimTime::from_seconds(3)));

    REQUIRE(f.got.size() == 2);
    CHECK(f.got[0].bits == 8000);
    CHECK(f.got[1].bits == 800);
    // Both were counted by their real size, not by the length field.
    auto bytes = stat(f.net, f.n.udp, "UDP.Traffic Received (Bytes/Sec)");
    REQUIRE(bytes.size() == 4);
    CHECK(bytes[0].value == 1008.0);
    CHECK(bytes[2].value == 108.0);
    CHECK(f.net.errors().empty());
}

TEST_CASE("a datagram for an unbound port is counted and then dropped") {
    Fixture f;
    f.hooks->wake_at = SimTime::from_seconds(1);
    ObjId udp_mod = kInvalidObjId;
    f.hooks->on_wake = [&](Process&) { CHECK(bind_port(udp_mod, 5000, true) == UDPC_IND_SUCCESS); };
    *f.job = [](ObjId udp) {
        deliver_up(udp, 1, 6000, 7777, 8000, "192.0.2.9", "10.0.0.1", 0, 0);  // nothing bound
        deliver_up(udp, 1, 6000, 5000, 800, "192.0.2.9", "10.0.0.1", 0, 0);   // bound
    };
    f.build();
    udp_mod = f.n.udp;
    REQUIRE(f.net.run_until(SimTime::from_seconds(3)));

    // Only the second datagram reached the application; both were counted as received.
    REQUIRE(f.got.size() == 1);
    CHECK(f.got[0].local_port == 5000);
    CHECK(stat(f.net, f.n.udp, "UDP.Traffic Received (Packets/Sec)").size() == 4);

    // The drop is silent apart from the log entry: no ICMP port unreachable exists in this model.
    bool logged = false;
    for (const auto& line : f.net.logs())
        if (line.find("no application bound to local port 7777") != std::string::npos) logged = true;
    CHECK(logged);
    CHECK(f.net.errors().empty());
}

TEST_CASE("the application ICI of a delivered datagram carries the declared field defaults") {
    // The ARRIVE state writes six fields; everything else must read as the default the
    // reference ICI file declares, not as 0. An application that reads `src_addr` has to see
    // the invalid address, and `routing instance` has to be -1 - the value the SEND state
    // itself tests against when it decides whether to set a VRF.
    Fixture f;
    f.hooks->wake_at = SimTime::from_seconds(1);
    ObjId udp_mod = kInvalidObjId;
    f.hooks->on_wake = [&](Process&) {
        CHECK(bind_port(udp_mod, 4000, true) == UDPC_IND_SUCCESS);
        CHECK(bind_port(udp_mod, 4001, false) == UDPC_IND_SUCCESS);
    };
    *f.job = [](ObjId udp) {
        deliver_up(udp, 1, 1234, 4000, 800, "10.0.0.9", "10.0.0.1", 0, 3);
        deliver_up(udp, 1, 1234, 4001, 800, "10.0.0.9", "10.0.0.1", 0, 3, /*inet=*/false);
    };
    f.build();
    udp_mod = f.n.udp;
    REQUIRE(f.net.run_until(SimTime::from_seconds(3)));

    REQUIRE(f.got.size() == 2);
    const Received& inet = f.got[0];
    CHECK(inet.inet);
    // `rip/udp_command_inet.ic.m` declares `src_addr@structure@OPC_NIL@`: the field HAS a value,
    // the nil one, so the get succeeds and returns it. Contrast `local_minor_port` below, which is
    // declared `@@` -- no value at all. Until 2026-12-18 both read back as a successful zero.
    CHECK(inet.src_addr.empty());
    CHECK(inet.src_mac == -1);
    CHECK(inet.routing_instance == -1);
    CHECK(inet.status == UDPC_IND_NONE);
    CHECK(inet.conn_class == 0);
    CHECK(inet.strm_index == 0);
    // `local_minor_port@integer@@` in both udp_command ICI files: NO declared default, so the
    // attribute has no value until something writes one and `op_ici_attr_get` FAILS (finding K2).
    // The helper's fallback of -1 is what an application actually sees. Asserting 0 here was the
    // old "every get succeeds with zero" behaviour, which erased the difference between a minor
    // port nobody specified and one genuinely specified as 0.
    CHECK(inet.local_minor_port == -1);

    const Received& v4 = f.got[1];
    CHECK(!v4.inet);
    CHECK(v4.src_addr_v4 == kIpv4AddrInvalid);  // -16843010, "let IP choose the interface"
    CHECK(v4.src_mac == -1);
    CHECK(v4.routing_instance == -1);
}

TEST_CASE("the log entries of a per-packet drop path are rate limited") {
    // Every datagram for an unbound port used to append one unbounded log entry under the
    // network-wide log mutex, so memory grew with the number of such datagrams - and traffic to
    // a port nobody listens on is normal, not an error. The first ten are kept (the tenth says
    // the rest are not logged) and the counter keeps the true number.
    Fixture f;
    *f.job = [](ObjId udp) {
        for (int i = 0; i < 25; ++i) deliver_up(udp, 1, 1234, 2999, 800, "10.0.0.9", "10.0.0.1", 0, 0);
    };
    f.build();
    REQUIRE(f.net.run_until(SimTime::from_seconds(3)));

    const auto* udp = dynamic_cast<const UdpProcess*>(f.net.module(f.n.udp)->process(f.net.module(f.n.udp)->root()));
    REQUIRE(udp != nullptr);
    CHECK(udp->dropped_unknown_port() == 25);
    std::size_t lines = 0, notices = 0;
    for (const auto& line : f.net.logs()) {
        if (line.find("no application bound to local port 2999") == std::string::npos) continue;
        ++lines;
        if (line.find("further occurrences") != std::string::npos) ++notices;
    }
    CHECK(lines == LogLimiter::kMax);
    CHECK(notices == 1);
    // Traffic Received counted every one of them.
    CHECK(stat(f.net, f.n.udp, "UDP.Traffic Received (Packets/Sec)").size() == 50);
}
