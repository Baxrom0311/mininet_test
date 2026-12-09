// TPAL: the service registry and its weighted server choice, the address map, session opens
// (active and passive), the ephemeral port sequence, the session statistics and the close paths.
// Acceptance tests 7 and 8 of sim/docs/spec-udp-apps.md section 19.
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
const TpalIntfUdp* intf_of(Network& net, ObjId tpal_module) {
    auto* m = net.module(tpal_module);
    if (m == nullptr) return nullptr;
    const auto* root = dynamic_cast<const TpalRoot*>(m->process(m->root()));
    if (root == nullptr) return nullptr;
    const auto* t = root->transport(kProtocolUdp);
    if (t == nullptr) return nullptr;
    return dynamic_cast<const TpalIntfUdp*>(m->process(t->intf));
}
const TpalRoot* root_of(Network& net, ObjId tpal_module) {
    auto* m = net.module(tpal_module);
    if (m == nullptr) return nullptr;
    return dynamic_cast<const TpalRoot*>(m->process(m->root()));
}
}  // namespace

TEST_CASE("TPAL discovers its applications and transports and learns the node's address") {
    NetworkConfig cfg;
    Network net(cfg);
    REQUIRE(register_udp(net));
    auto hooks = std::make_shared<AppHooks>();
    register_test_models(net, "app", hooks);
    auto n = add_node(net, "client_1", "10.0.0.1", "app");
    auto m = add_node(net, "server_1", "10.0.0.2", "app");
    link(net, n, m, SimTime::from_us(10), 10e6);
    REQUIRE(net.run_until(SimTime::from_seconds(1)));

    const TpalRoot* r = root_of(net, n.tpal);
    REQUIRE(r != nullptr);
    // The TPAL address defaults to the node name.
    CHECK(r->address() == "client_1");
    // The application neighbour registered no protocol, the udp neighbour did.
    REQUIRE(r->apps().size() == 1);
    CHECK(r->apps()[0].objid == n.app);
    REQUIRE(r->transports().size() == 1);
    CHECK(r->transports()[0].name == kProtocolUdp);
    CHECK(r->transports()[0].mod_objid == n.udp);
    REQUIRE(r->transport(kProtocolUdp) != nullptr);
    CHECK(r->transport(kProtocolTcp) == nullptr);

    // Both nodes' addresses are in the simulation-wide map.
    const TpalGlobals& g = tpal_globals(net);
    REQUIRE(g.any_address_by_name("client_1").has_value());
    CHECK(g.any_address_by_name("client_1")->ipv4.to_string() == "10.0.0.1");
    REQUIRE(g.any_address_by_name("server_1").has_value());
    CHECK(g.any_address_by_name("server_1")->node == m.node);
    CHECK(!g.any_address_by_name("nobody").has_value());
    REQUIRE(g.any_address_by_ip(*InetAddress::parse("10.0.0.2")).has_value());
    CHECK(g.any_address_by_ip(*InetAddress::parse("10.0.0.2"))->tpal_addr == "server_1");
}

TEST_CASE("an explicit Address attribute overrides the node name") {
    NetworkConfig cfg;
    Network net(cfg);
    REQUIRE(register_udp(net));
    auto hooks = std::make_shared<AppHooks>();
    register_test_models(net, "app", hooks);
    auto n = add_node(net, "node_a", "10.0.0.1", "app", 0, false);
    net.set_attr(n.tpal, "Address", AttrValue{std::string("printer_7")});
    REQUIRE(net.run_until(SimTime::from_seconds(1)));
    REQUIRE(root_of(net, n.tpal) != nullptr);
    CHECK(root_of(net, n.tpal)->address() == "printer_7");
    CHECK(tpal_globals(net).any_address_by_name("printer_7").has_value());
}

TEST_CASE("a service registration reaches the registry, an unattached transport does not") {
    NetworkConfig cfg;
    Network net(cfg);
    REQUIRE(register_udp(net));
    auto hooks = std::make_shared<AppHooks>();
    hooks->wake_at = SimTime::from_seconds(1);
    hooks->on_wake = [](Process& p) {
        const ObjId tpal = dynamic_cast<AppStub&>(p).tpal();
        ServiceRegistration a;
        a.protocol = kProtocolUdp;
        a.service_name = "Voice";
        a.port = 1024;
        a.popularity = 30.0;
        CHECK(tpal_register_service(tpal, a));
        ServiceRegistration b;
        b.protocol = kProtocolTcp;  // no tcp module is attached in this build
        b.service_name = "Http";
        b.port = 80;
        CHECK(tpal_register_service(tpal, b));
    };
    register_test_models(net, "app", hooks);
    auto n = add_node(net, "server_1", "10.0.0.2", "app", 0, false);
    REQUIRE(net.run_until(SimTime::from_seconds(2)));

    const auto services = tpal_globals(net).all_services();
    REQUIRE(services.size() == 1);
    CHECK(services[0].host == "server_1");
    CHECK(services[0].protocol == kProtocolUdp);
    CHECK(services[0].service == "Voice");
    CHECK(services[0].port == 1024);
    CHECK(services[0].popularity == 30.0);
    CHECK(services[0].tpal_module == n.tpal);
    bool logged = false;
    for (const auto& line : net.logs())
        if (line.find("not attached to this node") != std::string::npos) logged = true;
    CHECK(logged);
}

TEST_CASE("an active UDP open completes at once and ephemeral ports count up from 1025") {
    NetworkConfig cfg;
    Network net(cfg);
    REQUIRE(register_udp(net));

    std::vector<OpenResult> opens;
    std::vector<AppEvent> client_log;

    auto server_hooks = std::make_shared<AppHooks>();
    server_hooks->wake_at = SimTime::from_seconds(1);
    server_hooks->on_wake = [](Process& p) {
        const ObjId tpal = dynamic_cast<AppStub&>(p).tpal();
        ServiceRegistration reg;
        reg.protocol = kProtocolUdp;
        reg.service_name = "Voice";
        reg.port = 2000;
        CHECK(tpal_register_service(tpal, reg));
        // One passive session per service, bound to the service's port.
        OpenRequest req;
        req.protocol = kProtocolUdp;
        req.remote_address = TpalC_Host_Unspec;  // a passive open has no destination yet
        req.service = "Voice";
        req.local_port = 2000;
        req.flags = TPALC_OPT_PASSIVE;
        req.sess_type = 2;
        req.want_indication = false;
        auto r = tpal_open(tpal, req);
        CHECK(r);
        CHECK(r->ok());
    };

    auto client_hooks = std::make_shared<AppHooks>();
    client_hooks->log = &client_log;
    client_hooks->wake_at = SimTime::from_seconds(2);
    client_hooks->on_wake = [&](Process& p) {
        const ObjId tpal = dynamic_cast<AppStub&>(p).tpal();
        for (int i = 0; i < 2; ++i) {
            OpenRequest req;
            req.protocol = kProtocolUdp;
            req.remote_address = "server_1";
            req.service = "Voice";
            req.remote_port = 2000;
            req.application_id = static_cast<std::uint64_t>(100 + i);
            req.sess_type = 1;
            auto r = tpal_open(tpal, req);
            if (r) opens.push_back(*r);
        }
    };

    (void)net.models().add("server_app",
                           [server_hooks] { return std::unique_ptr<Process>(std::make_unique<AppStub>(server_hooks)); });
    register_test_models(net, "client_app", client_hooks);
    auto c = add_node(net, "client_1", "10.0.0.1", "client_app");
    auto s = add_node(net, "server_1", "10.0.0.2", "server_app");
    link(net, c, s, SimTime::from_us(10), 10e6);
    REQUIRE(net.run_until(SimTime::from_seconds(3)));

    REQUIRE(opens.size() == 2);
    CHECK(opens[0].ok());
    CHECK(opens[1].ok());
    CHECK(opens[0].remote_address == "server_1");
    CHECK(opens[0].remote_port == 2000);
    // The port counter is raised before it is tested, so the first session gets 1025.
    CHECK(opens[0].local_port == 1025);
    CHECK(opens[1].local_port == 1026);
    CHECK(opens[0].session != opens[1].session);
    CHECK(session_transport(opens[0].session) == c.udp);

    // The open confirmation arrives at the same simulation time as the request: UDP has no
    // handshake.
    int confirms = 0;
    for (const auto& e : client_log)
        if (e.type == IntrptType::Remote && e.code == TPALC_EV_CONF_OPEN) {
            ++confirms;
            CHECK(e.time == SimTime::from_seconds(2));
            REQUIRE(e.ind.has_value());
            CHECK(e.ind->sess_type == 1);
            // The confirmation carries only what the session's indication ICI holds at that
            // moment: Session ID, Application ID, Sess Type, Application Type. The remote
            // address is written into it when a passive session adopts its peer, so an active
            // client's confirmation does not carry one (the resolved host is in the OpenResult).
            CHECK(e.ind->remote_address.empty());
            CHECK(e.ind->application_id >= 100);
        }
    CHECK(confirms == 2);

    // Both sessions bound their own port at UDP; the server's passive session bound 2000.
    const TpalIntfUdp* ci = intf_of(net, c.tpal);
    REQUIRE(ci != nullptr);
    REQUIRE(ci->sessions().size() == 2);
    CHECK(ci->sessions()[0].loc_port == 1025);
    CHECK(ci->sessions()[0].active());
    CHECK(ci->sessions()[0].bound());
    CHECK(ci->open_sessions() == 2);

    const TpalIntfUdp* si = intf_of(net, s.tpal);
    REQUIRE(si != nullptr);
    REQUIRE(si->sessions().size() == 1);
    CHECK(si->sessions()[0].passive());
    CHECK(si->sessions()[0].loc_port == 2000);
    CHECK(si->sessions()[0].rem_port == TPALC_PORT_UNSPEC);

    // The session gauge was written once per open.
    auto gauge = stat(net, c.tpal, "UDP.Number of Sessions over UDP");
    REQUIRE(gauge.size() == 2);
    CHECK(gauge[0].value == 1.0);
    CHECK(gauge[1].value == 2.0);
}

TEST_CASE("an open to an unknown host or an unknown service fails cleanly") {
    NetworkConfig cfg;
    Network net(cfg);
    REQUIRE(register_udp(net));

    std::vector<OpenResult> opens;
    auto hooks = std::make_shared<AppHooks>();
    hooks->wake_at = SimTime::from_seconds(1);
    hooks->on_wake = [&](Process& p) {
        const ObjId tpal = dynamic_cast<AppStub&>(p).tpal();
        OpenRequest a;  // no such TPAL address
        a.remote_address = "ghost";
        a.remote_port = 2000;
        if (auto r = tpal_open(tpal, a)) opens.push_back(*r);
        OpenRequest b;  // the host exists but offers no such service
        b.remote_address = "client_1";
        b.service = "Voice";
        if (auto r = tpal_open(tpal, b)) opens.push_back(*r);
        OpenRequest c;  // no server has registered the service at all
        c.remote_address = "";
        c.service = "Voice";
        if (auto r = tpal_open(tpal, c)) opens.push_back(*r);
    };
    register_test_models(net, "app", hooks);
    auto n = add_node(net, "client_1", "10.0.0.1", "app", 0, false);
    REQUIRE(net.run_until(SimTime::from_seconds(2)));

    REQUIRE(opens.size() == 3);
    for (const auto& o : opens) CHECK_FALSE(o.ok());
    // No session record was left behind by any of the three.
    REQUIRE(intf_of(net, n.tpal) != nullptr);
    CHECK(intf_of(net, n.tpal)->sessions().empty());
    CHECK(intf_of(net, n.tpal)->open_sessions() == 0);
    CHECK(net.errors().empty());
}

TEST_CASE("a random host is chosen with probability proportional to the selection weight") {
    // Two servers register the same service with weights 30 and 10, so the first is picked
    // three times out of four. The draw is one op_dist_uniform over the total weight walked in
    // registry order, so the split is exact for a large sample.
    NetworkConfig cfg;
    cfg.seed = 12345;
    Network net(cfg);
    REQUIRE(register_udp(net));

    std::vector<std::string> picks;
    auto server_hooks = std::make_shared<AppHooks>();
    server_hooks->wake_at = SimTime::from_seconds(1);
    server_hooks->on_wake = [](Process& p) {
        auto& app = dynamic_cast<AppStub&>(p);
        ServiceRegistration reg;
        reg.protocol = kProtocolUdp;
        reg.service_name = "Voice";
        reg.port = 2000;
        reg.popularity = app.module().hname().find("server_a") != std::string::npos ? 30.0 : 10.0;
        CHECK(tpal_register_service(app.tpal(), reg));
    };
    auto client_hooks = std::make_shared<AppHooks>();
    client_hooks->wake_at = SimTime::from_seconds(2);
    client_hooks->on_wake = [&](Process& p) {
        const ObjId tpal = dynamic_cast<AppStub&>(p).tpal();
        for (int i = 0; i < 400; ++i) {
            OpenRequest req;
            req.protocol = kProtocolUdp;
            req.remote_address = "";  // "random host"
            req.service = "Voice";
            req.remote_port = 2000;
            req.want_indication = false;
            auto r = tpal_open(tpal, req);
            if (r && r->ok()) picks.push_back(r->remote_address);
            if (r && r->ok()) CHECK(tpal_close(tpal, r->session));
        }
    };
    (void)net.models().add("server_app",
                           [server_hooks] { return std::unique_ptr<Process>(std::make_unique<AppStub>(server_hooks)); });
    register_test_models(net, "client_app", client_hooks);
    auto c = add_node(net, "client_1", "10.0.0.1", "client_app");
    auto a = add_node(net, "server_a", "10.0.0.2", "server_app");
    auto b = add_node(net, "server_b", "10.0.0.3", "server_app");
    link(net, c, a, SimTime::from_us(10), 10e6);
    link(net, c, b, SimTime::from_us(10), 10e6);
    REQUIRE(net.run_until(SimTime::from_seconds(3)));

    REQUIRE(picks.size() == 400);
    std::size_t to_a = 0;
    for (const auto& h : picks) {
        CHECK((h == "server_a" || h == "server_b"));
        if (h == "server_a") ++to_a;
    }
    // 0.75 of 400 is 300; three standard deviations of the binomial are about 26.
    CHECK(to_a > 265);
    CHECK(to_a < 335);
}

TEST_CASE("an explicit close reports an indication and lowers the session gauge") {
    NetworkConfig cfg;
    Network net(cfg);
    REQUIRE(register_udp(net));

    std::vector<AppEvent> log;
    SessionId session = kNoSession;
    auto hooks = std::make_shared<AppHooks>();
    hooks->log = &log;
    hooks->wake_at = SimTime::from_seconds(1);
    hooks->on_wake = [&](Process& p) {
        const ObjId tpal = dynamic_cast<AppStub&>(p).tpal();
        OpenRequest req;
        req.protocol = kProtocolUdp;
        req.remote_address = "client_1";  // a loopback-style open to its own TPAL address
        req.remote_port = 3000;
        req.local_port = 4000;
        auto r = tpal_open(tpal, req);
        REQUIRE(r);
        REQUIRE(r->ok());
        session = r->session;
        CHECK(tpal_close(tpal, session));
        // Closing twice is ignored with a warning, not an error.
        CHECK(tpal_close(tpal, session));
    };
    register_test_models(net, "app", hooks);
    auto n = add_node(net, "client_1", "10.0.0.1", "app", 0, false);
    REQUIRE(net.run_until(SimTime::from_seconds(2)));

    REQUIRE(intf_of(net, n.tpal) != nullptr);
    REQUIRE(intf_of(net, n.tpal)->sessions().size() == 1);
    CHECK_FALSE(intf_of(net, n.tpal)->sessions()[0].open());
    CHECK(intf_of(net, n.tpal)->open_sessions() == 0);

    int closes = 0, confirms = 0;
    for (const auto& e : log) {
        if (e.code == TPALC_EV_IND_CLOSE && e.type == IntrptType::Remote) ++closes;
        if (e.code == TPALC_EV_CONF_OPEN && e.type == IntrptType::Remote) ++confirms;
    }
    CHECK(confirms == 1);
    CHECK(closes == 1);  // the second close was ignored

    auto gauge = stat(net, n.tpal, "UDP.Number of Sessions over UDP");
    REQUIRE(gauge.size() == 2);
    CHECK(gauge[0].value == 1.0);
    CHECK(gauge[1].value == 0.0);
    bool warned = false;
    for (const auto& line : net.logs())
        if (line.find("CLOSE/ABORT request for a closed session") != std::string::npos) warned = true;
    CHECK(warned);
}

TEST_CASE("a closed active session's record and port are recycled by the next open") {
    NetworkConfig cfg;
    Network net(cfg);
    REQUIRE(register_udp(net));

    std::vector<OpenResult> opens;
    auto hooks = std::make_shared<AppHooks>();
    hooks->wake_at = SimTime::from_seconds(1);
    hooks->on_wake = [&](Process& p) {
        const ObjId tpal = dynamic_cast<AppStub&>(p).tpal();
        OpenRequest req;
        req.protocol = kProtocolUdp;
        req.remote_address = "client_1";
        req.remote_port = 3000;
        req.want_indication = false;
        auto first = tpal_open(tpal, req);
        REQUIRE(first);
        opens.push_back(*first);
        CHECK(tpal_close(tpal, first->session));
        auto second = tpal_open(tpal, req);
        REQUIRE(second);
        opens.push_back(*second);
    };
    register_test_models(net, "app", hooks);
    auto n = add_node(net, "client_1", "10.0.0.1", "app", 0, false);
    REQUIRE(net.run_until(SimTime::from_seconds(2)));

    REQUIRE(opens.size() == 2);
    CHECK(opens[0].local_port == 1025);
    // The closed active record is reused, and with it the port it held: no second bind at UDP.
    CHECK(opens[1].local_port == 1025);
    REQUIRE(intf_of(net, n.tpal) != nullptr);
    CHECK(intf_of(net, n.tpal)->sessions().size() == 1);
    CHECK(intf_of(net, n.tpal)->sessions()[0].open());
}
