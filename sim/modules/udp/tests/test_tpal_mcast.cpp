// TPAL sends that are not plain unicast: a multicast group, the broadcast address, the passive
// session a second service shares, and the isolation of the simulation-wide tables.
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
packet::FormatDef gna_format() {
    return {"gna",
            {packet::FieldDef::int_("command", 0), packet::FieldDef::int_("response count", 0),
             packet::FieldDef::int_("response size", 0)}};
}

KpResult<packet::Packet> app_packet(std::uint64_t bits, int command) {
    auto pk = op_pk_create_fmt("gna");
    if (!pk) return pk;
    (void)op_pk_nfd_set_int64(*pk, "command", command);
    (void)op_pk_total_size_set(*pk, bits);
    return pk;
}

const TpalIntfUdp* intf_of(Network& net, ObjId tpal_module) {
    auto* m = net.module(tpal_module);
    if (m == nullptr) return nullptr;
    const auto* root = dynamic_cast<const TpalRoot*>(m->process(m->root()));
    if (root == nullptr) return nullptr;
    const auto* t = root->transport(kProtocolUdp);
    return t == nullptr ? nullptr : dynamic_cast<const TpalIntfUdp*>(m->process(t->intf));
}
}  // namespace

TEST_CASE("a multicast group needs no service record and keeps the group as its destination") {
    NetworkConfig cfg;
    Network net(cfg);
    REQUIRE(register_udp(net));
    REQUIRE(net.formats().add(gna_format()));

    OpenResult opened;
    auto hooks = std::make_shared<AppHooks>();
    hooks->wake_at = SimTime::from_seconds(1);
    hooks->on_wake = [&](Process& p) {
        const ObjId tpal = dynamic_cast<AppStub&>(p).tpal();
        OpenRequest req;
        req.protocol = kProtocolUdp;
        req.remote_address = "239.1.2.3";  // a group, not a TPAL host name
        req.service = "Voice";             // no server registered it: a group needs none
        req.remote_port = 5004;
        auto r = tpal_open(tpal, req);
        REQUIRE(r);
        opened = *r;
        if (r->ok()) {
            auto pk = app_packet(1600, TPALC_CMD_UNDEF);
            REQUIRE(pk);
            CHECK(tpal_send(tpal, r->session, std::move(*pk)));
        }
    };
    register_test_models(net, "app", hooks);
    auto a = add_node(net, "sender", "10.0.0.1", "app");
    auto b = add_node(net, "listener", "10.0.0.2", "app");
    link(net, a, b, SimTime::from_us(10), 10e6);
    REQUIRE(net.run_until(SimTime::from_seconds(2)));

    CHECK(opened.ok());
    CHECK(opened.remote_address == "239.1.2.3");
    REQUIRE(intf_of(net, a.tpal) != nullptr);
    REQUIRE(intf_of(net, a.tpal)->sessions().size() == 1);
    const auto& s = intf_of(net, a.tpal)->sessions()[0];
    CHECK(s.rem_addr == "239.1.2.3");
    CHECK(s.rem_ip == *InetAddress::parse("239.1.2.3"));
    CHECK(s.loc_port == 1025);

    // The datagram went out with the group as its IP destination.
    auto sent = stat(net, a.udp, "UDP.Traffic Sent (Packets/Sec)");
    REQUIRE(sent.size() == 2);
    CHECK(sent[0].value == 1.0);
    auto bytes = stat(net, a.udp, "UDP.Traffic Sent (Bytes/Sec)");
    REQUIRE(bytes.size() == 2);
    CHECK(bytes[0].value == 208.0);  // 8 header bytes plus 200
}

TEST_CASE("the broadcast address resolves without a lookup and sends one copy") {
    NetworkConfig cfg;
    Network net(cfg);
    REQUIRE(register_udp(net));
    REQUIRE(net.formats().add(gna_format()));

    OpenResult opened;
    auto hooks = std::make_shared<AppHooks>();
    hooks->wake_at = SimTime::from_seconds(1);
    hooks->on_wake = [&](Process& p) {
        const ObjId tpal = dynamic_cast<AppStub&>(p).tpal();
        OpenRequest req;
        req.protocol = kProtocolUdp;
        req.remote_address = TPALC_BROADCAST_ADDRESS;
        req.remote_port = 520;
        auto r = tpal_open(tpal, req);
        REQUIRE(r);
        opened = *r;
        if (r->ok()) {
            auto pk = app_packet(800, TPALC_CMD_UNDEF);
            REQUIRE(pk);
            CHECK(tpal_send(tpal, r->session, std::move(*pk)));
        }
    };
    register_test_models(net, "app", hooks);
    auto a = add_node(net, "sender", "10.0.0.1", "app");
    auto b = add_node(net, "listener", "10.0.0.2", "app");
    link(net, a, b, SimTime::from_us(10), 10e6);
    REQUIRE(net.run_until(SimTime::from_seconds(2)));

    CHECK(opened.ok());
    REQUIRE(intf_of(net, a.tpal) != nullptr);
    REQUIRE(intf_of(net, a.tpal)->sessions().size() == 1);
    CHECK(intf_of(net, a.tpal)->sessions()[0].rem_addr == TPALC_BROADCAST_ADDRESS);
    // One interface, so one copy; the original packet was destroyed, not sent twice.
    auto sent = stat(net, a.udp, "UDP.Traffic Sent (Packets/Sec)");
    REQUIRE(sent.size() == 2);
    CHECK(sent[0].value == 1.0);
    CHECK(net.errors().empty());
}

TEST_CASE("a second passive session on a bound port is marked bound and binds UDP once") {
    NetworkConfig cfg;
    Network net(cfg);
    REQUIRE(register_udp(net));

    auto hooks = std::make_shared<AppHooks>();
    hooks->wake_at = SimTime::from_seconds(1);
    hooks->on_wake = [](Process& p) {
        const ObjId tpal = dynamic_cast<AppStub&>(p).tpal();
        for (int i = 0; i < 2; ++i) {
            // Two services on the same port, as a node running two applications of one type does.
            ServiceRegistration reg;
            reg.protocol = kProtocolUdp;
            reg.service_name = i == 0 ? "Voice" : "Video";
            reg.port = 2000;
            CHECK(tpal_register_service(tpal, reg));
            OpenRequest req;
            req.protocol = kProtocolUdp;
            req.remote_address = TpalC_Host_Unspec;  // a passive open has no destination yet
            req.service = reg.service_name;
            req.local_port = 2000;
            req.flags = TPALC_OPT_PASSIVE;
            req.want_indication = false;
            auto r = tpal_open(tpal, req);
            REQUIRE(r);
            CHECK(r->ok());
        }
    };
    register_test_models(net, "app", hooks);
    auto n = add_node(net, "server_1", "10.0.0.1", "app", 0, false);
    REQUIRE(net.run_until(SimTime::from_seconds(2)));

    const TpalIntfUdp* si = intf_of(net, n.tpal);
    REQUIRE(si != nullptr);
    REQUIRE(si->sessions().size() == 2);
    for (const auto& s : si->sessions()) {
        CHECK(s.passive());
        CHECK(s.bound());
        CHECK(s.loc_port == 2000);
    }
    // UDP holds exactly one control block for port 2000: TPAL bound it once.
    auto* udp_mod = net.module(n.udp);
    REQUIRE(udp_mod != nullptr);
    const auto* up = dynamic_cast<const UdpProcess*>(udp_mod->process(udp_mod->root()));
    REQUIRE(up != nullptr);
    CHECK(up->tcbs().size() == 1);
    CHECK(up->tcbs()[0].local_port == 2000);
    CHECK(tpal_globals(net).service_count() == 2);
}

TEST_CASE("a bare CLOSE for an unused passive session is a stray packet") {
    // A small `gna` packet whose command is CLOSE, arriving for a passive session that has
    // never carried traffic, is discarded instead of establishing the session: it is the tail of
    // somebody else's conversation. The size test is what keeps a "data plus CLOSE" packet out
    // of this branch, so the same scenario with a larger packet must be delivered.
    const auto run = [](std::uint64_t bits, int command) {
        NetworkConfig cfg;
        Network net(cfg);
        REQUIRE(register_udp(net));
        REQUIRE(net.formats().add(gna_format()));

        std::vector<AppEvent> server_log;
        auto server_hooks = std::make_shared<AppHooks>();
        server_hooks->log = &server_log;
        server_hooks->wake_at = SimTime::from_seconds(1);
        server_hooks->on_wake = [](Process& p) {
            const ObjId tpal = dynamic_cast<AppStub&>(p).tpal();
            ServiceRegistration reg;
            reg.protocol = kProtocolUdp;
            reg.service_name = "Voice";
            reg.port = 2000;
            CHECK(tpal_register_service(tpal, reg));
            OpenRequest req;
            req.protocol = kProtocolUdp;
            req.remote_address = TpalC_Host_Unspec;  // a passive open has no destination yet
            req.service = "Voice";
            req.local_port = 2000;
            req.flags = TPALC_OPT_PASSIVE;
            req.want_indication = false;
            CHECK(tpal_open(tpal, req));
        };
        auto client_hooks = std::make_shared<AppHooks>();
        client_hooks->wake_at = SimTime::from_seconds(2);
        client_hooks->on_wake = [bits, command](Process& p) {
            const ObjId tpal = dynamic_cast<AppStub&>(p).tpal();
            OpenRequest req;
            req.protocol = kProtocolUdp;
            req.remote_address = "server_1";
            req.service = "Voice";
            req.remote_port = 2000;
            req.want_indication = false;
            auto r = tpal_open(tpal, req);
            REQUIRE(r);
            REQUIRE(r->ok());
            auto pk = app_packet(bits, command);
            REQUIRE(pk);
            CHECK(tpal_send(tpal, r->session, std::move(*pk)));
        };
        (void)net.models().add("server_app", [server_hooks] {
            return std::unique_ptr<Process>(std::make_unique<AppStub>(server_hooks));
        });
        register_test_models(net, "client_app", client_hooks);
        auto c = add_node(net, "client_1", "10.0.0.1", "client_app");
        auto s = add_node(net, "server_1", "10.0.0.2", "server_app");
        link(net, c, s, SimTime::from_us(10), 10e6);
        REQUIRE(net.run_until(SimTime::from_seconds(3)));

        struct Outcome {
            int opens = 0, payloads = 0;
            bool stray_logged = false;
            bool session_open = false;
        } out;
        for (const auto& e : server_log) {
            if (e.type == IntrptType::Remote && e.code == TPALC_EV_IND_OPEN) ++out.opens;
            if (e.type == IntrptType::Stream) ++out.payloads;
        }
        for (const auto& line : net.logs())
            if (line.find("stray packet") != std::string::npos) out.stray_logged = true;
        const TpalIntfUdp* si = intf_of(net, s.tpal);
        REQUIRE(si != nullptr);
        REQUIRE(si->sessions().size() == 1);
        out.session_open = si->sessions()[0].open();
        CHECK(net.errors().empty());
        return out;
    };

    const auto stray = run(8, TPALC_CMD_CLOSE);
    CHECK(stray.opens == 0);
    CHECK(stray.payloads == 0);
    CHECK(stray.stray_logged);
    CHECK(stray.session_open);  // the passive session is untouched and still waiting

    // The same command in a packet above 8 bits is real data and establishes the session.
    const auto data = run(16, TPALC_CMD_CLOSE);
    CHECK(data.opens == 1);
    CHECK(data.payloads == 1);
    CHECK_FALSE(data.stray_logged);

    // And an ordinary packet of 8 bits is not a stray either: only the CLOSE command is.
    const auto tiny = run(8, TPALC_CMD_UNDEF);
    CHECK(tiny.opens == 1);
    CHECK(tiny.payloads == 1);
    CHECK_FALSE(tiny.stray_logged);
}

TEST_CASE("the statistic names are exactly the fourteen of the spec, case included") {
    // Acceptance test 33: the names must match byte for byte. The UDP module's four have
    // capitals ("Packets/Sec"), TPAL's ten do not ("packets/sec").
    NetworkConfig cfg;
    Network net(cfg);
    REQUIRE(register_udp(net));
    auto hooks = std::make_shared<AppHooks>();
    register_test_models(net, "app", hooks);
    auto n = add_node(net, "host", "10.0.0.1", "app", 0, false);
    REQUIRE(net.run_until(SimTime::from_seconds(1)));

    const auto names_of = [&net](ObjId module) {
        std::vector<std::string> out;
        const auto* m = net.module(module);
        REQUIRE(m != nullptr);
        for (const auto& s : m->stats()) {
            CHECK(s.scope == StatScope::Local);  // every statistic of these two layers is local
            CHECK(s.dim_index == kStatIndexNone);
            out.push_back(s.name);
        }
        return out;
    };

    CHECK(names_of(n.udp) == std::vector<std::string>{
                                 "UDP.Traffic Sent (Packets/Sec)", "UDP.Traffic Sent (Bytes/Sec)",
                                 "UDP.Traffic Received (Packets/Sec)", "UDP.Traffic Received (Bytes/Sec)"});
    CHECK(names_of(n.tpal) == std::vector<std::string>{
                                  "UDP.Number of Sessions over UDP", "UDP.Session Send Rate (packets)",
                                  "UDP.Session Send Rate (bytes)", "UDP.Session Send Rate (packets/sec)",
                                  "UDP.Session Send Rate (bytes/sec)", "UDP.Session Receive Rate (packets)",
                                  "UDP.Session Receive Rate (bytes)", "UDP.Session Receive Rate (packets/sec)",
                                  "UDP.Session Receive Rate (bytes/sec)", "UDP.Session Delay (sec)"});
}

TEST_CASE("register_udp gives each network its own tables") {
    // The simulation-wide tables are per network, and a network built at a reused address must
    // not inherit the previous one's services or addresses.
    {
        NetworkConfig cfg;
        Network first(cfg);
        REQUIRE(register_udp(first));
        auto hooks = std::make_shared<AppHooks>();
        hooks->wake_at = SimTime::from_seconds(1);
        hooks->on_wake = [](Process& p) {
            ServiceRegistration reg;
            reg.protocol = kProtocolUdp;
            reg.service_name = "Voice";
            reg.port = 2000;
            CHECK(tpal_register_service(dynamic_cast<AppStub&>(p).tpal(), reg));
        };
        register_test_models(first, "app", hooks);
        (void)add_node(first, "server_1", "10.0.0.1", "app", 0, false);
        REQUIRE(first.run_until(SimTime::from_seconds(2)));
        CHECK(tpal_globals(first).service_count() == 1);
        CHECK(tpal_globals(first).any_address_by_name("server_1").has_value());
    }
    NetworkConfig cfg;
    Network second(cfg);
    REQUIRE(register_udp(second));
    CHECK(tpal_globals(second).service_count() == 0);
    CHECK_FALSE(tpal_globals(second).any_address_by_name("server_1").has_value());
}
