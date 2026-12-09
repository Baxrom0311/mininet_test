// SEND: encapsulation, the length field, the size limit and the IP request ICI rules.
// Acceptance tests 2, 3 and 5 of sim/docs/spec-udp-apps.md section 19.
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
// What the ip_encap side saw of one datagram.
struct Seen {
    std::uint64_t size_bits = 0;
    std::int64_t src_port = 0, dest_port = 0, length = 0, checksum = -1, src_minor_port = 0;
    std::uint64_t payload_bits = 0;
    std::string dest_addr, src_addr;
    std::int64_t tos = 0, conn_class = 0, mcast_major = -999, mcast_minor = -999, out_intf = -999, ttl = 0,
                 version = 0, src_mac = 0, vrf = 0;
};

// A stand-in for ip_encap that only records what UDP handed down.
class Collector final : public Process {
public:
    explicit Collector(std::vector<Seen>* out) : out_(out) {}
    static const FsmDef& table() {
        static const FsmDef def = [] {
            FsmDef d;
            d.model = "collector";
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
        b.exec("init", &Collector::init_enter);
        b.exec("init_exit", &Collector::init_exit);
        b.exec("wait", &Collector::wait_exit);
    }

private:
    void init_enter() {
        const ObjId self = op_id_self().value_or(kInvalidObjId);
        const ObjId node = op_topo_parent(self).value_or(kInvalidObjId);
        (void)op_pro_registry_register("collector");
        if (auto h = op_pro_self()) {
            (void)op_pro_registry_attr_set(*h, "protocol", AttrValue{std::string(kProtocolIpEncap)});
            (void)op_pro_registry_attr_set(*h, "node objid", AttrValue{static_cast<std::int64_t>(node)});
            (void)op_pro_registry_attr_set(*h, "module objid", AttrValue{static_cast<std::int64_t>(self)});
            (void)op_pro_registry_attr_set(*h, "primary address", AttrValue{std::string("10.0.0.1")});
        }
        (void)op_intrpt_schedule_self(op_sim_time().value_or(SimTime{}), 0);
    }
    void init_exit() {}
    void wait_exit() {
        if (op_intrpt_type().value_or(IntrptType::Invalid) != IntrptType::Stream) return;
        auto pk = op_pk_get(op_intrpt_strm().value_or(-1));
        if (!pk) return;
        Seen s;
        s.size_bits = pk->size_bits();
        s.src_port = op_pk_nfd_get_int64(*pk, formats::fd_src_port).value_or(0);
        s.dest_port = op_pk_nfd_get_int64(*pk, formats::fd_dest_port).value_or(0);
        s.length = op_pk_nfd_get_int64(*pk, formats::fd_length).value_or(0);
        s.checksum = op_pk_nfd_get_int64(*pk, formats::fd_checksum).value_or(-1);
        s.src_minor_port = op_pk_nfd_get_int64(*pk, formats::fd_src_minor_port).value_or(0);
        if (auto inner = op_pk_nfd_access_pkt(*pk, formats::fd_data)) s.payload_bits = inner->size_bits();
        if (auto ici = op_intrpt_ici(); ici && *ici) {
            const packet::Ici& i = **ici;
            s.dest_addr = op_ici_attr_get_str(i, "dest_addr").value_or(std::string{});
            s.src_addr = op_ici_attr_get_str(i, "src_addr").value_or(std::string{});
            s.tos = op_ici_attr_get_int64(i, "Type of Service").value_or(0);
            s.conn_class = op_ici_attr_get_int64(i, "connection_class").value_or(0);
            s.mcast_major = op_ici_attr_get_int64(i, "multicast_major_port").value_or(-999);
            s.mcast_minor = op_ici_attr_get_int64(i, "multicast_minor_port").value_or(-999);
            s.out_intf = op_ici_attr_get_int64(i, "out_intf_index").value_or(-999);
            s.ttl = op_ici_attr_get_int64(i, "TTL").value_or(0);
            s.version = op_ici_attr_get_int64(i, "version").value_or(0);
            s.src_mac = op_ici_attr_get_int64(i, "src_mac_addr").value_or(0);
            s.vrf = op_ici_attr_get_int64(i, "vrf_index").value_or(0);
        }
        {
            std::lock_guard lk(log_mutex());
            out_->push_back(std::move(s));
        }
        (void)op_pk_destroy(*pk);
    }
    std::vector<Seen>* out_;
};

// Sends one payload of `bits` through udp with a fully filled udp_command_inet ICI.
void send_payload(int strm, std::uint64_t bits, const std::string& dest, int rem_port,
                  int local_port, int local_minor_port = 0, int tos = 0, int routing_instance = -1) {
    auto ici = op_ici_create(formats::udp_command_inet_name);
    if (!ici) return;
    (void)op_ici_attr_set_int64(*ici, "inet_support", 1);
    (void)op_ici_attr_set_str(*ici, "rem_addr", dest);
    (void)op_ici_attr_set_str(*ici, "src_addr", std::string{});
    (void)op_ici_attr_set_int64(*ici, "rem_port", rem_port);
    (void)op_ici_attr_set_int64(*ici, "local_port", local_port);
    (void)op_ici_attr_set_int64(*ici, "local_minor_port", local_minor_port);
    (void)op_ici_attr_set_int64(*ici, "Type of Service", tos);
    (void)op_ici_attr_set_int64(*ici, "connection_class", 0);
    (void)op_ici_attr_set_int64(*ici, "src_mac_addr", -1);
    (void)op_ici_attr_set_int64(*ici, "routing instance", routing_instance);
    (void)op_ici_attr_set_int64(*ici, "strm_index", 3);  // doubles as the interface index
    auto pk = op_pk_create(bits);
    if (!pk) return;
    (void)op_ici_install(*ici);
    (void)op_pk_send(std::move(*pk), strm);
}

// Builds a node whose udp module sits between the app stub and a Collector.
struct Fixture {
    NetworkConfig cfg{};
    Network net{cfg};
    std::vector<Seen> seen;
    std::shared_ptr<AppHooks> hooks = std::make_shared<AppHooks>();
    NodeModules n;

    Fixture() {
        (void)register_udp(net);
        auto* out = &seen;
        (void)net.models().add("collector", [out] { return std::unique_ptr<Process>(std::make_unique<Collector>(out)); });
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
        a.process_model = "collector";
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

TEST_CASE("a 1000-byte payload becomes an 8064-bit datagram of length 1008") {
    Fixture f;
    f.hooks->wake_at = SimTime::from_seconds(1);
    f.hooks->on_wake = [&](Process&) {
        send_payload(0, 8000, "192.0.2.9", 6000, 5000, 7, 4);
        send_payload(0, 1001, "192.0.2.9", 6000, 5000);  // not a whole number of bytes
    };
    f.build();
    REQUIRE(f.net.run_until(SimTime::from_seconds(2)));

    REQUIRE(f.seen.size() == 2);
    const Seen& a = f.seen[0];
    CHECK(a.size_bits == 8064);  // 8 header bytes plus the payload
    CHECK(a.payload_bits == 8000);
    CHECK(a.length == 1008);
    CHECK(a.src_port == 5000);
    CHECK(a.dest_port == 6000);
    CHECK(a.src_minor_port == 7);
    CHECK(a.checksum == 0);  // never computed
    CHECK(a.dest_addr == "192.0.2.9");
    CHECK(a.src_addr.empty());  // unset: IP picks the outgoing interface address
    CHECK(a.tos == 4);
    CHECK(a.ttl == 32);
    CHECK(a.version == 6);
    CHECK(a.src_mac == -1);
    CHECK(a.vrf == -1);

    // 1001 bits of payload: the length field divides by 8 and truncates, 8 + 125 = 133, while
    // the datagram itself is 64 + 1001 bits.
    CHECK(f.seen[1].length == 133);
    CHECK(f.seen[1].size_bits == 1065);

    // Each rate statistic is a value followed by a zero.
    auto pkts = stat(f.net, f.n.udp, "UDP.Traffic Sent (Packets/Sec)");
    auto bytes = stat(f.net, f.n.udp, "UDP.Traffic Sent (Bytes/Sec)");
    REQUIRE(pkts.size() == 4);
    REQUIRE(bytes.size() == 4);
    CHECK(pkts[0].value == 1.0);
    CHECK(pkts[1].value == 0.0);
    CHECK(bytes[0].value == 1008.0);
    CHECK(bytes[1].value == 0.0);
    CHECK(bytes[2].value == 133.0);
    CHECK(bytes[3].value == 0.0);
    // Nothing was received, so the receive statistics exist but hold no samples.
    CHECK(stat(f.net, f.n.udp, "UDP.Traffic Received (Packets/Sec)").empty());
}

TEST_CASE("a payload above the maximum is dropped, the maximum itself is sent") {
    Fixture f;
    f.hooks->wake_at = SimTime::from_seconds(1);
    f.hooks->on_wake = [&](Process&) {
        send_payload(0, UDPC_MAX_PAYLOAD + 1, "192.0.2.9", 6000, 5000);
        send_payload(0, UDPC_MAX_PAYLOAD, "192.0.2.9", 6000, 5000);
    };
    f.build();
    REQUIRE(f.net.run_until(SimTime::from_seconds(2)));

    REQUIRE(f.seen.size() == 1);
    CHECK(f.seen[0].payload_bits == UDPC_MAX_PAYLOAD);
    CHECK(f.seen[0].length == 8 + UDPC_MAX_PAYLOAD / 8);  // 65535 bytes exactly

    // The dropped datagram was never counted and left a log entry.
    CHECK(stat(f.net, f.n.udp, "UDP.Traffic Sent (Packets/Sec)").size() == 2);
    bool logged = false;
    for (const auto& line : f.net.logs())
        if (line.find("payload too large") != std::string::npos) logged = true;
    CHECK(logged);
}

TEST_CASE("the IP request ICI special-cases the routing and DHCPv6 ports") {
    Fixture f;
    f.hooks->wake_at = SimTime::from_seconds(1);
    f.hooks->on_wake = [&](Process&) {
        // strm_index 3 and local_minor_port 2 become the multicast ports for a routing port
        // whose destination is a group; a unicast destination on the same port sets neither.
        send_payload(0, 800, "224.0.0.9", kPortRip, 520, 2);
        send_payload(0, 800, "192.0.2.9", kPortRip, 520, 2);
        send_payload(0, 800, "ff02::9", kPortRipng, 521, 2);
        send_payload(0, 800, "224.0.0.2", kPortHsrp, 1985, 2);
        send_payload(0, 800, "224.0.0.109", kPortOlsr, 698, 2);
        send_payload(0, 800, "fe80::1", kPortDhcpv6Client, 547, 2);
        send_payload(0, 800, "192.0.2.9", 9999, 5000, 2, 0, 11);
    };
    f.build();
    REQUIRE(f.net.run_until(SimTime::from_seconds(2)));
    REQUIRE(f.seen.size() == 7);

    CHECK(f.seen[0].mcast_major == 3);
    CHECK(f.seen[0].mcast_minor == 2);
    CHECK(f.seen[0].out_intf == -50);  // untouched default

    // A unicast destination on port 520 sets no multicast ports. The ICI is reused between
    // sends, so the previous values are still there - an observable quirk of the model.
    CHECK(f.seen[1].mcast_major == 3);
    CHECK(f.seen[1].mcast_minor == 2);

    CHECK(f.seen[2].mcast_major == 3);  // 521 to a group
    CHECK(f.seen[3].mcast_major == 3);  // 1985 to a group
    CHECK(f.seen[4].mcast_major == 3);  // 698 (OLSR) to a group

    // Port 546 names the outgoing interface instead, whatever the destination is.
    CHECK(f.seen[5].out_intf == 3);

    // A routing instance other than -1 becomes the VRF index.
    CHECK(f.seen[6].vrf == 11);
}

TEST_CASE("a v3 application may send with IPv4 integers") {
    Fixture f;
    f.hooks->wake_at = SimTime::from_seconds(1);
    f.hooks->on_wake = [&](Process&) {
        auto ici = op_ici_create(formats::udp_command_v3_name);
        REQUIRE(ici);
        (void)op_ici_attr_set_int64(*ici, "inet_support", 0);
        (void)op_ici_attr_set_int64(*ici, "rem_addr",
                                    InetAddress{netaddr::Ipv4Address{192, 0, 2, 9}}.to_ipv4_int());
        (void)op_ici_attr_set_int64(*ici, "src_addr", kIpv4AddrInvalid);
        (void)op_ici_attr_set_int64(*ici, "rem_port", 161);
        (void)op_ici_attr_set_int64(*ici, "local_port", 1500);
        (void)op_ici_attr_set_int64(*ici, "src_mac_addr", -1);
        (void)op_ici_attr_set_int64(*ici, "routing instance", -1);
        auto pk = op_pk_create(400);
        REQUIRE(pk);
        (void)op_ici_install(*ici);
        (void)op_pk_send(std::move(*pk), 0);
    };
    f.build();
    REQUIRE(f.net.run_until(SimTime::from_seconds(2)));

    REQUIRE(f.seen.size() == 1);
    CHECK(f.seen[0].dest_addr == "192.0.2.9");
    CHECK(f.seen[0].src_addr.empty());  // the invalid source address stays unset for IP
    CHECK(f.seen[0].src_port == 1500);
    CHECK(f.seen[0].dest_port == 161);
    CHECK(f.seen[0].length == 58);
}

TEST_CASE("an ICI created with the format's defaults reaches IP with the reference's values") {
    // `packet::FieldDef` carries no default and a fresh record zero-initialises every field, so
    // an application that creates a command ICI with a bare op_ici_create and fills only the
    // destination hands UDP 0 where the reference has -16843010 (`src_addr`), -1
    // (`src_mac_addr`) and -1 (`routing instance`) - and UDP then writes 0.0.0.0 as the source
    // address and VRF 0 into the request towards IP. `formats::create_ici` is the one way to
    // create these ICIs, and this pins what the layer below must see.
    Fixture f;
    f.hooks->wake_at = SimTime::from_seconds(1);
    f.hooks->on_wake = [&](Process&) {
        for (bool inet : {true, false}) {
            auto ici = formats::create_ici(inet ? formats::udp_command_inet_name : formats::udp_command_v3_name);
            REQUIRE(ici);
            if (inet) (void)op_ici_attr_set_str(*ici, "rem_addr", "192.0.2.9");
            else (void)op_ici_attr_set_int64(*ici, "rem_addr",
                                             InetAddress{netaddr::Ipv4Address{192, 0, 2, 9}}.to_ipv4_int());
            (void)op_ici_attr_set_int64(*ici, "rem_port", 6000);
            (void)op_ici_attr_set_int64(*ici, "local_port", 5000);
            auto pk = op_pk_create(800);
            REQUIRE(pk);
            (void)op_ici_install(*ici);
            CHECK(op_pk_send(std::move(*pk), 0));
        }
    };
    f.build();
    REQUIRE(f.net.run_until(SimTime::from_seconds(2)));

    REQUIRE(f.seen.size() == 2);
    for (const Seen& s : f.seen) {
        CHECK(s.dest_addr == "192.0.2.9");
        CHECK(s.src_addr.empty());  // NIL: IP picks the outgoing interface's address
        CHECK(s.src_mac == -1);     // no virtual VRRP/HSRP MAC
        CHECK(s.vrf == -1);         // no VRF was asked for
        CHECK(s.ttl == 32);
        CHECK(s.version == 6);
        CHECK(s.out_intf == -50);
        CHECK(s.dest_port == 6000);
        CHECK(s.src_port == 5000);
    }
}
