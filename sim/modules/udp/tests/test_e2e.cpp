// End to end: an application opens a UDP session through TPAL, sends datagrams over the
// ip_encap stand-in to a passive server session, and the measured session delay matches the
// modelled link exactly. Acceptance tests 8 and 9 of sim/docs/spec-udp-apps.md section 19.
#include <catch2/catch_approx.hpp>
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
constexpr double kLinkRate = 10e6;                                   // 10 Mbps
const SimTime kLinkDelay = SimTime::from_us(10);                     // propagation
constexpr std::uint64_t kAppBits = 8000;                             // 1000-byte application packet
constexpr std::uint64_t kDgramBits = kAppBits + UDPC_DGRAM_HEADER_LEN_BITS;

// One application packet: the `gna` format of the application layer, whose fields are all
// pseudo fields so that the simulated size is exactly what the application asked for.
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

TEST_CASE("a datagram travels application to application and the session delay is exact") {
    NetworkConfig cfg;
    Network net(cfg);
    REQUIRE(register_udp(net));
    REQUIRE(net.formats().add(gna_format()));

    std::vector<AppEvent> server_log, client_log;
    SessionId client_session = kNoSession;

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
        req.sess_type = 2;
        req.type_of_service = -1;  // as requested by the client
        req.want_indication = false;
        CHECK(tpal_open(tpal, req));
    };

    auto client_hooks = std::make_shared<AppHooks>();
    client_hooks->log = &client_log;
    client_hooks->wake_at = SimTime::from_seconds(2);
    client_hooks->on_wake = [&](Process& p) {
        const ObjId tpal = dynamic_cast<AppStub&>(p).tpal();
        OpenRequest req;
        req.protocol = kProtocolUdp;
        req.remote_address = "server_1";
        req.service = "Voice";
        req.remote_port = 2000;
        req.type_of_service = 5;
        req.application_id = 42;
        req.sess_type = 1;
        auto r = tpal_open(tpal, req);
        REQUIRE(r);
        REQUIRE(r->ok());
        client_session = r->session;
        auto pk = app_packet(kAppBits, TPALC_CMD_UNDEF);
        REQUIRE(pk);
        CHECK(tpal_send(tpal, client_session, std::move(*pk)));
    };

    (void)net.models().add("server_app",
                           [server_hooks] { return std::unique_ptr<Process>(std::make_unique<AppStub>(server_hooks)); });
    register_test_models(net, "client_app", client_hooks);
    auto c = add_node(net, "client_1", "10.0.0.1", "client_app");
    auto s = add_node(net, "server_1", "10.0.0.2", "server_app");
    link(net, c, s, kLinkDelay, kLinkRate);
    REQUIRE(net.run_until(SimTime::from_seconds(3)));
    CHECK(net.errors().empty());

    // The one-way time of this datagram: propagation plus the time to clock 8064 bits out at
    // 10 Mbps. Nothing else in the path adds delay (UDP and TPAL use forced, zero-time sends).
    const SimTime expected = kLinkDelay + SimTime::from_seconds(static_cast<double>(kDgramBits) / kLinkRate);
    CHECK(expected == SimTime::from_us(816) + SimTime::from_ps(400'000));

    // The server application saw the open indication and then the payload, both at t = 2 s plus
    // the one-way time.
    const SimTime arrival = SimTime::from_seconds(2) + expected;
    int opens = 0, payloads = 0;
    for (const auto& e : server_log) {
        if (e.type == IntrptType::Remote && e.code == TPALC_EV_IND_OPEN) {
            ++opens;
            CHECK(e.time == arrival);
            REQUIRE(e.ind.has_value());
            CHECK(e.ind->remote_address == "client_1");
            CHECK(e.ind->remote_port == 1025);
            CHECK(e.ind->sess_type == 2);
        }
        if (e.type == IntrptType::Stream) {
            ++payloads;
            CHECK(e.time == arrival);
            CHECK(e.pk_bits == kAppBits);
            REQUIRE(e.ind.has_value());
            CHECK(e.ind->remote_address == "client_1");
            // The receiving interface address reaches the application as an IPv4 integer.
            CHECK(e.ind->interface_received == InetAddress{netaddr::Ipv4Address{10, 0, 0, 2}}.to_ipv4_int());
        }
    }
    CHECK(opens == 1);
    CHECK(payloads == 1);

    // UDP.Session Delay is that one-way time, measured TPAL to TPAL.
    auto delay = stat(net, s.tpal, "UDP.Session Delay (sec)");
    REQUIRE(delay.size() == 1);
    CHECK(delay[0].value == Catch::Approx(expected.seconds()).epsilon(1e-12));
    CHECK(delay[0].time == arrival);

    // The send and receive rates, in packets and bytes, with the trailing zeros only on the
    // per-second variants.
    auto snd_pk = stat(net, c.tpal, "UDP.Session Send Rate (packets)");
    auto snd_by = stat(net, c.tpal, "UDP.Session Send Rate (bytes)");
    auto snd_pks = stat(net, c.tpal, "UDP.Session Send Rate (packets/sec)");
    REQUIRE(snd_pk.size() == 1);
    CHECK(snd_pk[0].value == 1.0);
    REQUIRE(snd_by.size() == 1);
    CHECK(snd_by[0].value == 1000.0);  // the application packet, without the UDP header
    REQUIRE(snd_pks.size() == 2);
    CHECK(snd_pks[0].value == 1.0);
    CHECK(snd_pks[1].value == 0.0);

    auto rcv_by = stat(net, s.tpal, "UDP.Session Receive Rate (bytes)");
    REQUIRE(rcv_by.size() == 1);
    CHECK(rcv_by[0].value == 1000.0);

    // UDP itself counted the datagram with its header on both sides.
    auto sent_bytes = stat(net, c.udp, "UDP.Traffic Sent (Bytes/Sec)");
    REQUIRE(sent_bytes.size() == 2);
    CHECK(sent_bytes[0].value == 1008.0);
    auto recv_bytes = stat(net, s.udp, "UDP.Traffic Received (Bytes/Sec)");
    REQUIRE(recv_bytes.size() == 2);
    CHECK(recv_bytes[0].value == 1008.0);

    // The server's passive session adopted the client and its class of service.
    const TpalIntfUdp* si = intf_of(net, s.tpal);
    REQUIRE(si != nullptr);
    REQUIRE(si->sessions().size() == 1);
    CHECK(si->sessions()[0].rem_addr == "client_1");
    CHECK(si->sessions()[0].rem_port == 1025);
    CHECK(si->sessions()[0].type_of_service == 5);
    CHECK(si->sessions()[0].open());
}

TEST_CASE("the server answers on the adopted session and a CLOSE_CONFIRM ends it") {
    NetworkConfig cfg;
    Network net(cfg);
    REQUIRE(register_udp(net));
    REQUIRE(net.formats().add(gna_format()));

    std::vector<AppEvent> server_log, client_log;

    auto server_hooks = std::make_shared<AppHooks>();
    server_hooks->log = &server_log;
    server_hooks->wake_at = SimTime::from_seconds(1);
    server_hooks->take_packets = false;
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
    // On the client's request the server answers with a packet that also closes the session.
    server_hooks->on_intrpt = [](Process& p, const Interrupt& in) {
        if (in.type != IntrptType::Stream) return;
        if (auto pk = op_pk_get(in.strm)) (void)op_pk_destroy(*pk);
        auto ind = tpal_indication();
        if (!ind) return;
        const ObjId tpal = dynamic_cast<AppStub&>(p).tpal();
        auto reply = app_packet(512, TPALC_CMD_CLOSE_CONFIRM);
        if (reply) CHECK(tpal_send(tpal, ind->session, std::move(*reply)));
    };

    auto client_hooks = std::make_shared<AppHooks>();
    client_hooks->log = &client_log;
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
        auto pk = app_packet(800, TPALC_CMD_UNDEF);
        REQUIRE(pk);
        CHECK(tpal_send(tpal, r->session, std::move(*pk)));
    };

    (void)net.models().add("server_app",
                           [server_hooks] { return std::unique_ptr<Process>(std::make_unique<AppStub>(server_hooks)); });
    register_test_models(net, "client_app", client_hooks);
    auto c = add_node(net, "client_1", "10.0.0.1", "client_app");
    auto s = add_node(net, "server_1", "10.0.0.2", "server_app");
    link(net, c, s, kLinkDelay, kLinkRate);
    REQUIRE(net.run_until(SimTime::from_seconds(3)));
    CHECK(net.errors().empty());

    // The client received the 512-bit reply on its own session.
    int replies = 0;
    for (const auto& e : client_log)
        if (e.type == IntrptType::Stream) {
            ++replies;
            CHECK(e.pk_bits == 512);
        }
    CHECK(replies == 1);

    // The CLOSE_CONFIRM closed the server's session as it was handed down, and the server
    // application was told so.
    const TpalIntfUdp* si = intf_of(net, s.tpal);
    REQUIRE(si != nullptr);
    REQUIRE(si->sessions().size() == 1);
    CHECK_FALSE(si->sessions()[0].open());
    CHECK(si->open_sessions() == 0);
    int closes = 0;
    for (const auto& e : server_log)
        if (e.type == IntrptType::Remote && e.code == TPALC_EV_IND_CLOSE) ++closes;
    CHECK(closes == 1);

    // The gauge went 1 then 0 on the server, and the client's session is still open.
    auto gauge = stat(net, s.tpal, "UDP.Number of Sessions over UDP");
    REQUIRE(gauge.size() >= 1);
    CHECK(gauge.back().value == 0.0);
    REQUIRE(intf_of(net, c.tpal) != nullptr);
    CHECK(intf_of(net, c.tpal)->open_sessions() == 1);
}

TEST_CASE("a datagram whose port nothing listens on is dropped at the far UDP") {
    NetworkConfig cfg;
    Network net(cfg);
    REQUIRE(register_udp(net));
    REQUIRE(net.formats().add(gna_format()));

    std::vector<AppEvent> server_log;
    auto server_hooks = std::make_shared<AppHooks>();
    server_hooks->log = &server_log;  // the server never opens anything

    auto client_hooks = std::make_shared<AppHooks>();
    client_hooks->wake_at = SimTime::from_seconds(2);
    client_hooks->on_wake = [](Process& p) {
        const ObjId tpal = dynamic_cast<AppStub&>(p).tpal();
        OpenRequest req;
        req.protocol = kProtocolUdp;
        req.remote_address = "server_1";
        req.remote_port = 2000;  // an explicit port, so no service record is needed
        auto r = tpal_open(tpal, req);
        REQUIRE(r);
        REQUIRE(r->ok());
        auto pk = app_packet(800, TPALC_CMD_UNDEF);
        REQUIRE(pk);
        CHECK(tpal_send(tpal, r->session, std::move(*pk)));
    };
    (void)net.models().add("server_app",
                           [server_hooks] { return std::unique_ptr<Process>(std::make_unique<AppStub>(server_hooks)); });
    register_test_models(net, "client_app", client_hooks);
    auto c = add_node(net, "client_1", "10.0.0.1", "client_app");
    auto s = add_node(net, "server_1", "10.0.0.2", "server_app");
    link(net, c, s, kLinkDelay, kLinkRate);
    REQUIRE(net.run_until(SimTime::from_seconds(3)));

    CHECK(server_log.empty());
    CHECK(net.errors().empty());
    // The far UDP counted it as received and then dropped it for want of a bound port.
    CHECK(stat(net, s.udp, "UDP.Traffic Received (Packets/Sec)").size() == 2);
    CHECK(stat(net, s.tpal, "UDP.Session Receive Rate (packets)").empty());
    bool logged = false;
    for (const auto& line : net.logs())
        if (line.find("no application bound to local port 2000") != std::string::npos) logged = true;
    CHECK(logged);
}
