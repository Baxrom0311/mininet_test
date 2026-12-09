// Regressions from the three independent reviews of this module: the reserved host names, the
// service-port rule, the per-session indication ICI, the service registry's duplicate test, the
// subnet and IP-mode rules of the random-server choice, the session gauge after a failed open,
// the fatal paths the reference has, and the paths that must not strand a packet.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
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
const TpalIntfUdp* intf_of(Network& net, ObjId tpal_module) {
    auto* m = net.module(tpal_module);
    if (m == nullptr) return nullptr;
    const auto* root = dynamic_cast<const TpalRoot*>(m->process(m->root()));
    if (root == nullptr) return nullptr;
    const auto* t = root->transport(kProtocolUdp);
    if (t == nullptr) return nullptr;
    return dynamic_cast<const TpalIntfUdp*>(m->process(t->intf));
}
std::size_t log_lines_with(const Network& net, std::string_view needle) {
    std::size_t n = 0;
    for (const auto& line : net.logs())
        if (line.find(needle) != std::string::npos) ++n;
    return n;
}
KpResult<packet::Packet> plain_packet(std::uint64_t bits) { return op_pk_create(bits); }
}  // namespace

TEST_CASE("the reserved TPAL host names are the strings the reference uses") {
    // An application of the reference library compares its own `Remote Address` against these
    // constants; the apps module codes against the same four strings, so their *values* are
    // part of the interface, not an implementation detail.
    CHECK(std::string(TpalC_Host_Unspec) == "Unspecified TPAL Host");
    CHECK(std::string(TpalC_Host_Random) == "Random TPAL Host");
    CHECK(std::string(TpalC_Host_Random_Local) == "Random, Local TPAL Host");
    CHECK(std::string(TpalC_Host_Random_Remote) == "Random, Remote TPAL Host");
}

TEST_CASE("a passive open names the unspecified host and has no destination until one sends") {
    NetworkConfig cfg;
    Network net(cfg);
    REQUIRE(register_udp(net));

    SessionId server_session = kNoSession;
    auto server_hooks = std::make_shared<AppHooks>();
    server_hooks->take_packets = false;
    server_hooks->wake_at = SimTime::from_seconds(1);
    server_hooks->on_wake = [&](Process& p) {
        const ObjId tpal = dynamic_cast<AppStub&>(p).tpal();
        ServiceRegistration reg;
        reg.protocol = kProtocolUdp;
        reg.service_name = "Voice";
        reg.port = 2000;
        CHECK(tpal_register_service(tpal, reg));
        OpenRequest req;
        req.protocol = kProtocolUdp;
        req.remote_address = TpalC_Host_Unspec;
        req.service = "Voice";
        req.local_port = 2000;
        req.flags = TPALC_OPT_PASSIVE;
        auto r = tpal_open(tpal, req);
        REQUIRE(r);
        CHECK(r->ok());
        // The unspecified host resolves like any other name - to the invalid address.
        CHECK(r->remote_address == std::string(TpalC_Host_Unspec));
        server_session = r->session;
    };

    auto client_hooks = std::make_shared<AppHooks>();
    client_hooks->wake_at = SimTime::from_seconds(2);
    client_hooks->on_wake = [](Process& p) {
        const ObjId tpal = dynamic_cast<AppStub&>(p).tpal();
        OpenRequest req;
        req.protocol = kProtocolUdp;
        req.remote_address = "server_1";
        req.service = "Voice";
        req.remote_port = 2000;
        auto r = tpal_open(tpal, req);
        REQUIRE(r);
        REQUIRE(r->ok());
        auto pk = plain_packet(800);
        REQUIRE(pk);
        CHECK(tpal_send(tpal, r->session, std::move(*pk)));
    };

    (void)net.models().add("server_app",
                           [server_hooks] { return std::unique_ptr<Process>(std::make_unique<AppStub>(server_hooks)); });
    register_test_models(net, "client_app", client_hooks);
    auto c = add_node(net, "client_1", "10.0.0.1", "client_app");
    auto s = add_node(net, "server_1", "10.0.0.2", "server_app");
    link(net, c, s, SimTime::from_us(10), 10e6);

    // Before any datagram: the session's remote address is the unspecified host, not the
    // server's own name, and it has no remote IP address.
    REQUIRE(net.run_until(SimTime::from_seconds(1.5), /*final=*/false));
    const TpalIntfUdp* si = intf_of(net, s.tpal);
    REQUIRE(si != nullptr);
    REQUIRE(si->sessions().size() == 1);
    CHECK(si->sessions()[0].id == server_session);
    CHECK(si->sessions()[0].rem_addr == std::string(TpalC_Host_Unspec));
    CHECK_FALSE(si->sessions()[0].rem_ip.valid());

    REQUIRE(net.run_until(SimTime::from_seconds(3)));
    CHECK(si->sessions()[0].rem_addr == "client_1");
    CHECK(si->sessions()[0].rem_ip.valid());
    CHECK(net.errors().empty());
}

TEST_CASE("an active open for a named service must ask for the port the server registered") {
    // The registry lets one service live on several ports (a custom application spawns passive
    // clients on further ports), so a registration with a real port is only accepted when the
    // request asks for that very port. This is the reference rule and the one the application
    // layer has to follow: it takes the port from the well-known service table (spec 6.3).
    const auto run = [](int client_port) {
        NetworkConfig cfg;
        Network net(cfg);
        REQUIRE(register_udp(net));
        OpenResult out;
        auto server_hooks = std::make_shared<AppHooks>();
        server_hooks->wake_at = SimTime::from_seconds(1);
        server_hooks->on_wake = [](Process& p) {
            ServiceRegistration reg;
            reg.protocol = kProtocolUdp;
            reg.service_name = "Voice";
            reg.port = 2000;
            CHECK(tpal_register_service(dynamic_cast<AppStub&>(p).tpal(), reg));
        };
        auto client_hooks = std::make_shared<AppHooks>();
        client_hooks->wake_at = SimTime::from_seconds(2);
        client_hooks->on_wake = [&out, client_port](Process& p) {
            OpenRequest req;
            req.protocol = kProtocolUdp;
            req.remote_address = "server_1";
            req.service = "Voice";
            req.remote_port = client_port;
            if (auto r = tpal_open(dynamic_cast<AppStub&>(p).tpal(), req)) out = *r;
        };
        (void)net.models().add("server_app", [server_hooks] {
            return std::unique_ptr<Process>(std::make_unique<AppStub>(server_hooks));
        });
        register_test_models(net, "client_app", client_hooks);
        auto c = add_node(net, "client_1", "10.0.0.1", "client_app");
        auto s = add_node(net, "server_1", "10.0.0.2", "server_app");
        link(net, c, s, SimTime::from_us(10), 10e6);
        REQUIRE(net.run_until(SimTime::from_seconds(3)));
        struct R {
            bool ok;
            int port;
            std::size_t refused;
        };
        return R{out.ok(), out.remote_port, log_lines_with(net, "does not offer service")};
    };

    const auto with_port = run(2000);
    CHECK(with_port.ok);
    CHECK(with_port.port == 2000);
    CHECK(with_port.refused == 0);

    const auto unspecified = run(TPALC_PORT_UNSPEC);
    CHECK_FALSE(unspecified.ok);  // the transport is not invoked at all
    CHECK(unspecified.refused == 1);

    const auto wrong_port = run(9999);
    CHECK_FALSE(wrong_port.ok);
    CHECK(wrong_port.refused == 1);
}

TEST_CASE("want_indication = false opens a session without a confirmation") {
    const auto run = [](bool want) {
        NetworkConfig cfg;
        Network net(cfg);
        REQUIRE(register_udp(net));
        std::vector<AppEvent> log;
        auto hooks = std::make_shared<AppHooks>();
        hooks->log = &log;
        hooks->wake_at = SimTime::from_seconds(1);
        hooks->on_wake = [want](Process& p) {
            OpenRequest req;
            req.protocol = kProtocolUdp;
            req.remote_address = TpalC_Host_Unspec;
            req.local_port = 2000;
            req.flags = TPALC_OPT_PASSIVE;
            req.want_indication = want;
            auto r = tpal_open(dynamic_cast<AppStub&>(p).tpal(), req);
            REQUIRE(r);
            CHECK(r->ok());
        };
        register_test_models(net, "app", hooks);
        auto n = add_node(net, "host_1", "10.0.0.1", "app", 0, false);
        REQUIRE(net.run_until(SimTime::from_seconds(2)));
        int confirms = 0;
        for (const auto& e : log)
            if (e.type == IntrptType::Remote && e.code == TPALC_EV_CONF_OPEN) ++confirms;
        struct R {
            int confirms;
            std::size_t gauge_samples;
        };
        return R{confirms, stat(net, n.tpal, "UDP.Number of Sessions over UDP").size()};
    };

    const auto on = run(true);
    CHECK(on.confirms == 1);
    CHECK(on.gauge_samples == 1);
    // With the flag cleared the session exists but nothing is scheduled; the reference writes
    // the session gauge in the same branch as the confirmation, so that sample is gone too.
    const auto off = run(false);
    CHECK(off.confirms == 0);
    CHECK(off.gauge_samples == 0);
}

TEST_CASE("a request with an unusable session handle does not strand its packet") {
    // A send on a handle TPAL cannot map to a transport used to be logged and dropped *without*
    // taking the packet off the input stream, so the next send on that node picked up the
    // orphan instead of its own packet and every later send was shifted by one. The root's
    // error_trap now identifies the transport by the request's `Protocol` field, as the
    // reference does, and the interface destroys the packet of the unknown session.
    NetworkConfig cfg;
    Network net(cfg);
    REQUIRE(register_udp(net));

    std::vector<std::uint64_t> received;
    auto server_hooks = std::make_shared<AppHooks>();
    server_hooks->take_packets = false;
    server_hooks->wake_at = SimTime::from_seconds(1);
    server_hooks->on_wake = [](Process& p) {
        OpenRequest req;
        req.protocol = kProtocolUdp;
        req.remote_address = TpalC_Host_Unspec;
        req.local_port = 2000;
        req.flags = TPALC_OPT_PASSIVE;
        req.want_indication = false;
        CHECK(tpal_open(dynamic_cast<AppStub&>(p).tpal(), req));
    };
    server_hooks->on_intrpt = [&received](Process&, const Interrupt& in) {
        if (in.type != IntrptType::Stream) return;
        if (auto pk = op_pk_get(in.strm)) {
            std::lock_guard lk(log_mutex());
            received.push_back(pk->size_bits());
            (void)op_pk_destroy(*pk);
        }
    };

    auto client_hooks = std::make_shared<AppHooks>();
    client_hooks->wake_at = SimTime::from_seconds(2);
    client_hooks->on_wake = [](Process& p) {
        const ObjId tpal = dynamic_cast<AppStub&>(p).tpal();
        OpenRequest req;
        req.protocol = kProtocolUdp;
        req.remote_address = "server_1";
        req.remote_port = 2000;
        req.want_indication = false;
        auto r = tpal_open(tpal, req);
        REQUIRE(r);
        REQUIRE(r->ok());
        // A handle that names no transport of this node: 800 bits that must not survive.
        auto bogus = plain_packet(800);
        REQUIRE(bogus);
        CHECK(tpal_send(tpal, 800, std::move(*bogus)));
        auto good = plain_packet(1600);
        REQUIRE(good);
        CHECK(tpal_send(tpal, r->session, std::move(*good)));
    };

    (void)net.models().add("server_app",
                           [server_hooks] { return std::unique_ptr<Process>(std::make_unique<AppStub>(server_hooks)); });
    register_test_models(net, "client_app", client_hooks);
    auto c = add_node(net, "client_1", "10.0.0.1", "client_app");
    auto s = add_node(net, "server_1", "10.0.0.2", "server_app");
    link(net, c, s, SimTime::from_us(10), 10e6);
    REQUIRE(net.run_until(SimTime::from_seconds(3)));

    // The good packet arrived, with its own size, and the orphan is gone.
    REQUIRE(received.size() == 1);
    CHECK(received[0] == 1600);
    CHECK(log_lines_with(net, "closed session") == 1);
    CHECK(net.errors().empty());
}

TEST_CASE("two tpal modules may not claim the same TPAL address") {
    NetworkConfig cfg;
    Network net(cfg);
    REQUIRE(register_udp(net));
    auto hooks = std::make_shared<AppHooks>();
    register_test_models(net, "app", hooks);
    auto a = add_node(net, "node_a", "10.0.0.1", "app", 0, false);
    auto b = add_node(net, "node_b", "10.0.0.2", "app", 0, false);
    net.set_attr(a.tpal, "Address", AttrValue{std::string("printer_7")});
    net.set_attr(b.tpal, "Address", AttrValue{std::string("printer_7")});
    REQUIRE(net.run_until(SimTime::from_seconds(1)));
    CHECK(net.sim_ended());
    CHECK(net.end_message().find("same TPAL address") != std::string::npos);
}

TEST_CASE("the TPAL address of a node defaults to its hierarchical name") {
    NetworkConfig cfg;
    Network net(cfg);
    REQUIRE(register_udp(net));
    auto hooks = std::make_shared<AppHooks>();
    register_test_models(net, "app", hooks);
    auto n = add_node(net, "node_a", "10.0.0.1", "app", 0, false);
    REQUIRE(net.run_until(SimTime::from_seconds(1)));
    CHECK(tpal_globals(net).any_address_by_name(net.hname(n.node)).has_value());
}

TEST_CASE("an identical second service registration is not added twice") {
    NetworkConfig cfg;
    Network net(cfg);
    REQUIRE(register_udp(net));
    auto hooks = std::make_shared<AppHooks>();
    hooks->wake_at = SimTime::from_seconds(1);
    hooks->on_wake = [](Process& p) {
        const ObjId tpal = dynamic_cast<AppStub&>(p).tpal();
        ServiceRegistration reg;
        reg.protocol = kProtocolUdp;
        reg.service_name = "Voice";
        reg.port = 2000;
        reg.popularity = 10.0;
        CHECK(tpal_register_service(tpal, reg));
        CHECK(tpal_register_service(tpal, reg));  // the same row again: dropped
        reg.popularity = 30.0;                    // a different weight is a different service
        CHECK(tpal_register_service(tpal, reg));
    };
    register_test_models(net, "app", hooks);
    (void)add_node(net, "server_1", "10.0.0.1", "app", 0, false);
    REQUIRE(net.run_until(SimTime::from_seconds(2)));
    CHECK(tpal_globals(net).service_count() == 2);
}

TEST_CASE("a random-local open looks in the subnet, a random-remote open outside it") {
    // "Local" is the serving node's subnet, not its node: in a flat network every server is
    // local, so a random-remote open finds nothing at all.
    const auto run = [](const char* host_class) {
        NetworkConfig cfg;
        Network net(cfg);
        REQUIRE(register_udp(net));
        OpenResult out;
        auto server_hooks = std::make_shared<AppHooks>();
        server_hooks->wake_at = SimTime::from_seconds(1);
        server_hooks->on_wake = [](Process& p) {
            ServiceRegistration reg;
            reg.protocol = kProtocolUdp;
            reg.service_name = "Voice";
            reg.port = 2000;
            CHECK(tpal_register_service(dynamic_cast<AppStub&>(p).tpal(), reg));
        };
        auto client_hooks = std::make_shared<AppHooks>();
        client_hooks->wake_at = SimTime::from_seconds(2);
        client_hooks->on_wake = [&out, host_class](Process& p) {
            OpenRequest req;
            req.protocol = kProtocolUdp;
            req.remote_address = host_class;
            req.service = "Voice";
            req.remote_port = 2000;
            if (auto r = tpal_open(dynamic_cast<AppStub&>(p).tpal(), req)) out = *r;
        };
        (void)net.models().add("server_app", [server_hooks] {
            return std::unique_ptr<Process>(std::make_unique<AppStub>(server_hooks));
        });
        register_test_models(net, "client_app", client_hooks);
        auto c = add_node(net, "client_1", "10.0.0.1", "client_app");
        auto s = add_node(net, "server_1", "10.0.0.2", "server_app");
        link(net, c, s, SimTime::from_us(10), 10e6);
        REQUIRE(net.run_until(SimTime::from_seconds(3)));
        return out;
    };

    CHECK(run(TpalC_Host_Random).remote_address == "server_1");
    CHECK(run(TpalC_Host_Random_Local).remote_address == "server_1");
    CHECK_FALSE(run(TpalC_Host_Random_Remote).ok());
}

TEST_CASE("a server this node cannot address is not an eligible random server") {
    // The server's node speaks IPv6 only, the client IPv4 only: the reference's IP-mode test
    // skips that service record before it counts towards the weight total.
    NetworkConfig cfg;
    Network net(cfg);
    REQUIRE(register_udp(net));
    OpenResult out;
    auto server_hooks = std::make_shared<AppHooks>();
    server_hooks->wake_at = SimTime::from_seconds(1);
    server_hooks->on_wake = [](Process& p) {
        ServiceRegistration reg;
        reg.protocol = kProtocolUdp;
        reg.service_name = "Voice";
        reg.port = 2000;
        CHECK(tpal_register_service(dynamic_cast<AppStub&>(p).tpal(), reg));
    };
    auto client_hooks = std::make_shared<AppHooks>();
    client_hooks->wake_at = SimTime::from_seconds(2);
    client_hooks->on_wake = [&out](Process& p) {
        OpenRequest req;
        req.protocol = kProtocolUdp;
        req.remote_address = TpalC_Host_Random;
        req.service = "Voice";
        req.remote_port = 2000;
        if (auto r = tpal_open(dynamic_cast<AppStub&>(p).tpal(), req)) out = *r;
    };
    (void)net.models().add("server_app",
                           [server_hooks] { return std::unique_ptr<Process>(std::make_unique<AppStub>(server_hooks)); });
    register_test_models(net, "client_app", client_hooks);
    auto c = add_node(net, "client_1", "10.0.0.1", "client_app", 0, false);
    auto s = add_node(net, "server_1", "2001:db8::2", "server_app", 0, false);
    (void)c;
    (void)s;
    REQUIRE(net.run_until(SimTime::from_seconds(3)));
    CHECK_FALSE(out.ok());
    CHECK(log_lines_with(net, "no registered server matches") == 1);
}

TEST_CASE("an open whose port is already bound leaves the session gauge one too high") {
    // The reference increments both session counters before it asks UDP to bind the port and
    // never gives them back when the bind fails, so `UDP.Number of Sessions over UDP` is
    // permanently one too high. A 1:1 rebuild has to show the same numbers.
    NetworkConfig cfg;
    Network net(cfg);
    REQUIRE(register_udp(net));
    auto hooks = std::make_shared<AppHooks>();
    hooks->wake_at = SimTime::from_seconds(1);
    hooks->on_wake = [](Process& p) {
        const ObjId tpal = dynamic_cast<AppStub&>(p).tpal();
        OpenRequest passive;
        passive.protocol = kProtocolUdp;
        passive.remote_address = TpalC_Host_Unspec;
        passive.local_port = 2000;
        passive.flags = TPALC_OPT_PASSIVE;
        auto a = tpal_open(tpal, passive);
        REQUIRE(a);
        CHECK(a->ok());

        OpenRequest clash;  // an active session on the very port UDP already bound
        clash.protocol = kProtocolUdp;
        clash.remote_address = "host_1";
        clash.local_port = 2000;
        clash.remote_port = 3000;
        auto b = tpal_open(tpal, clash);
        REQUIRE(b);
        CHECK_FALSE(b->ok());

        OpenRequest good;
        good.protocol = kProtocolUdp;
        good.remote_address = "host_1";
        good.remote_port = 3000;
        auto c = tpal_open(tpal, good);
        REQUIRE(c);
        CHECK(c->ok());
    };
    register_test_models(net, "app", hooks);
    auto n = add_node(net, "host_1", "10.0.0.1", "app", 0, false);
    REQUIRE(net.run_until(SimTime::from_seconds(2)));

    const auto gauge = stat(net, n.tpal, "UDP.Number of Sessions over UDP");
    REQUIRE(gauge.size() == 2);
    CHECK(gauge[0].value == 1.0);
    CHECK(gauge[1].value == 3.0);  // two sessions exist; the failed open still counts
    const TpalIntfUdp* si = intf_of(net, n.tpal);
    REQUIRE(si != nullptr);
    CHECK(si->sessions().size() == 2);
    CHECK(si->open_sessions() == 3);
    CHECK(log_lines_with(net, "the local socket is already bound") == 1);
}

TEST_CASE("the interface a datagram arrived on belongs to the session that received it") {
    // Every session carries its own indication ICI, so an indication for a session that never
    // received anything cannot report the interface of a datagram another session got.
    NetworkConfig cfg;
    Network net(cfg);
    REQUIRE(register_udp(net));

    std::vector<AppEvent> server_log;
    SessionId quiet = kNoSession;
    auto server_hooks = std::make_shared<AppHooks>();
    server_hooks->log = &server_log;
    server_hooks->take_packets = true;
    server_hooks->wake_at = SimTime::from_seconds(1);
    server_hooks->on_wake = [&quiet](Process& p) {
        const ObjId tpal = dynamic_cast<AppStub&>(p).tpal();
        for (int port : {2000, 2001}) {
            OpenRequest req;
            req.protocol = kProtocolUdp;
            req.remote_address = TpalC_Host_Unspec;
            req.local_port = port;
            req.flags = TPALC_OPT_PASSIVE;
            req.want_indication = false;
            auto r = tpal_open(tpal, req);
            REQUIRE(r);
            REQUIRE(r->ok());
            if (port == 2001) quiet = r->session;
        }
        // Close the untouched session once the other one has received its datagram.
        CHECK(op_intrpt_schedule_self(SimTime::from_seconds(3), 88));
    };
    server_hooks->on_intrpt = [&quiet](Process& p, const Interrupt& in) {
        if (in.type == IntrptType::Self && in.code == 88)
            CHECK(tpal_close(dynamic_cast<AppStub&>(p).tpal(), quiet));
    };

    auto client_hooks = std::make_shared<AppHooks>();
    client_hooks->wake_at = SimTime::from_seconds(2);
    client_hooks->on_wake = [](Process& p) {
        const ObjId tpal = dynamic_cast<AppStub&>(p).tpal();
        OpenRequest req;
        req.protocol = kProtocolUdp;
        req.remote_address = "server_1";
        req.remote_port = 2000;
        req.want_indication = false;
        auto r = tpal_open(tpal, req);
        REQUIRE(r);
        REQUIRE(r->ok());
        auto pk = plain_packet(800);
        REQUIRE(pk);
        CHECK(tpal_send(tpal, r->session, std::move(*pk)));
    };

    (void)net.models().add("server_app",
                           [server_hooks] { return std::unique_ptr<Process>(std::make_unique<AppStub>(server_hooks)); });
    register_test_models(net, "client_app", client_hooks);
    auto c = add_node(net, "client_1", "10.0.0.1", "client_app");
    auto s = add_node(net, "server_1", "10.0.0.2", "server_app");
    link(net, c, s, SimTime::from_us(10), 10e6);
    REQUIRE(net.run_until(SimTime::from_seconds(4)));

    const std::int32_t iface = InetAddress{netaddr::Ipv4Address{10, 0, 0, 2}}.to_ipv4_int();
    bool saw_data = false, saw_close = false;
    for (const auto& e : server_log) {
        if (!e.ind) continue;
        if (e.type == IntrptType::Stream) {
            saw_data = true;
            CHECK(e.ind->interface_received == iface);  // the session that received it
            CHECK(e.ind->remote_address == "client_1");
        }
        if (e.type == IntrptType::Remote && e.code == TPALC_EV_IND_OPEN) {
            // The session that was just established by this datagram reports its interface.
            CHECK(e.ind->interface_received == iface);
            CHECK(e.ind->remote_address == "client_1");
        }
        if (e.type == IntrptType::Remote && e.code == TPALC_EV_IND_CLOSE) {
            saw_close = true;
            CHECK(e.ind->session == quiet);
            // Nothing ever arrived on this session.
            CHECK(e.ind->interface_received == kIpv4AddrInvalid);
            CHECK(e.ind->remote_address.empty());
        }
    }
    CHECK(saw_data);
    CHECK(saw_close);
}

TEST_CASE("sending on a session that has no destination ends the simulation") {
    // The reference treats this as a model-configuration error, and so do we: dropping the
    // packet would leave the scenario running with quietly wrong statistics.
    NetworkConfig cfg;
    Network net(cfg);
    REQUIRE(register_udp(net));
    auto hooks = std::make_shared<AppHooks>();
    hooks->wake_at = SimTime::from_seconds(1);
    hooks->on_wake = [](Process& p) {
        const ObjId tpal = dynamic_cast<AppStub&>(p).tpal();
        OpenRequest req;
        req.protocol = kProtocolUdp;
        req.remote_address = TpalC_Host_Unspec;
        req.local_port = 2000;
        req.flags = TPALC_OPT_PASSIVE;
        req.want_indication = false;
        auto r = tpal_open(tpal, req);
        REQUIRE(r);
        REQUIRE(r->ok());
        auto pk = op_pk_create(800);
        REQUIRE(pk);
        CHECK(tpal_send(tpal, r->session, std::move(*pk)));
    };
    register_test_models(net, "app", hooks);
    (void)add_node(net, "host_1", "10.0.0.1", "app", 0, false);
    REQUIRE(net.run_until(SimTime::from_seconds(2)));
    CHECK(net.sim_ended());
    CHECK(net.end_message().find("no remote address") != std::string::npos);
}

TEST_CASE("an address lookup by IP answers the lowest TPAL name behind that address") {
    // Two nodes configured with one address is a model error, but the answer must still be a
    // function of the model and not of which node initialised first.
    NetworkConfig cfg;
    Network net(cfg);
    REQUIRE(register_udp(net));
    auto hooks = std::make_shared<AppHooks>();
    register_test_models(net, "app", hooks);
    (void)add_node(net, "zeta", "10.0.0.5", "app", 0, false);
    (void)add_node(net, "alpha", "10.0.0.5", "app", 0, false);
    REQUIRE(net.run_until(SimTime::from_seconds(1)));
    const auto e = tpal_globals(net).any_address_by_ip(*InetAddress::parse("10.0.0.5"));
    REQUIRE(e.has_value());
    CHECK(e->tpal_addr == "alpha");
    CHECK_FALSE(tpal_globals(net).any_address_by_ip(*InetAddress::parse("10.0.0.6")).has_value());
}
