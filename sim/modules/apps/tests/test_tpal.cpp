// TPAL: service registration, passive and active sessions, data transfer, session statistics
// and the acceptance tests of spec 19 items 7 and 8 (adapted to the Direct Delivery transport,
// which is what this module can exercise without the udp/tcp modules).
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "appnet.hpp"
#include "testapp.hpp"

using namespace netlab;
using namespace netlab::apps;
using Catch::Matchers::WithinAbs;

namespace {

struct Setup {
    testing::Scenario sc;
    testing::Station server, client;

    explicit Setup(std::uint64_t seed = 1, std::uint32_t partitions = 1, std::uint32_t threads = 1,
                   int sessions = 1, const char* peer = "server")
        : sc(seed, partitions, threads) {
        testing::register_test_app(sc.net());
        server = sc.add_station("server", "test_app", 0);
        client = sc.add_station("client", "test_app", partitions > 1 ? 1u : 0u);
        sc.link(server, client, SimTime::from_ms(1));
        sc.net().set_attr(server.app, "Role", process::AttrValue{std::string("server")});
        sc.net().set_attr(client.app, "Role", process::AttrValue{std::string("client")});
        sc.net().set_attr(client.app, "Peer", process::AttrValue{std::string(peer)});
        sc.net().set_attr(client.app, "Sessions", process::AttrValue{std::int64_t{sessions}});
    }
    void run(double seconds = 5) { (void)sc.net().run_until(SimTime::from_seconds(seconds)); }
    std::vector<process::Sample> stat(ObjId mod, std::string_view name) {
        if (const auto* v = sc.net().local_stat(mod, name)) return *v;
        return {};
    }
};

}  // namespace

TEST_CASE("a server registers its service with TPAL and opens one passive session", "[tpal]") {
    Setup s;
    s.run();
    CHECK(s.sc.net().errors().empty());
    const auto services = s.sc.env().services();
    REQUIRE(services.size() == 1);
    CHECK(services[0].host == "server");
    CHECK(services[0].protocol == "ddp");
    CHECK(services[0].service == "svc");
    CHECK(services[0].port == 80);
    CHECK(services[0].popularity == 10);
    // the TPAL address map holds both stations under their node names (Auto Assigned)
    REQUIRE(s.sc.env().address("server"));
    REQUIRE(s.sc.env().address("client"));
}

TEST_CASE("an active session is established instantly and carries data both ways", "[tpal]") {
    Setup s;
    s.run();
    CHECK(s.sc.net().errors().empty());

    // the client's first ephemeral port is 1024 (spec 5.3)
    const auto ports = s.stat(s.client.app, "Test.Local Port");
    REQUIRE(ports.size() == 1);
    CHECK(ports[0].value == 1024);
    CHECK(s.stat(s.client.app, "Test.Open Failed").empty());

    // the server received the 1000-byte request one link delay after the open (t = 1 s)
    const auto got = s.stat(s.server.app, "Test.Received (bytes)");
    REQUIRE(got.size() == 1);
    CHECK(got[0].value == 1000);
    CHECK_THAT(got[0].time.seconds(), WithinAbs(1.001, 1e-9));

    // the client got the 200-byte response after the second link delay
    const auto resp = s.stat(s.client.app, "Test.Received (bytes)");
    REQUIRE(resp.size() == 1);
    CHECK(resp[0].value == 200);
    CHECK_THAT(resp[0].time.seconds(), WithinAbs(1.002, 1e-9));
    // response time measured from the request stamp = both link delays
    const auto rtt = s.stat(s.client.app, "Test.Response Time (sec)");
    REQUIRE(rtt.size() == 1);
    CHECK_THAT(rtt[0].value, WithinAbs(0.002, 1e-9));

    // the server's application was told IND_OPEN, the client's CONF_OPEN (spec 5.3, 5.5)
    const auto cev = s.stat(s.client.app, "Test.Event");
    REQUIRE(cev.size() >= 1);
    CHECK(cev[0].value == tpal::kEvConfOpen);
    CHECK_THAT(cev[0].time.seconds(), WithinAbs(1.0, 1e-12));
    const auto sev = s.stat(s.server.app, "Test.Event");
    REQUIRE(sev.size() >= 1);
    CHECK(sev[0].value == tpal::kEvIndOpen);
    CHECK_THAT(sev[0].time.seconds(), WithinAbs(1.001, 1e-9));
}

TEST_CASE("session statistics: counts, byte rates and the TPAL-to-TPAL session delay", "[tpal]") {
    Setup s;
    s.run();
    const auto delay = s.stat(s.server.app == kInvalidObjId ? 0 : s.server.tpal, "DDP.Session Delay (sec)");
    REQUIRE(delay.size() == 1);
    CHECK_THAT(delay[0].value, WithinAbs(0.001, 1e-9));  // the Direct Delivery stream delay

    const auto sent = s.stat(s.client.tpal, "DDP.Session Send Rate (bytes)");
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].value == 1000);
    const auto sent_rate = s.stat(s.client.tpal, "DDP.Session Send Rate (bytes/sec)");
    REQUIRE(sent_rate.size() == 2);  // the value, then the trailing 0.0
    CHECK(sent_rate[0].value == 1000);
    CHECK(sent_rate[1].value == 0);

    const auto recv = s.stat(s.server.tpal, "DDP.Session Receive Rate (packets)");
    REQUIRE(recv.size() == 1);
    CHECK(recv[0].value == 1);

    // the gauge of open sessions: the server has its passive session, the client one active
    const auto cs = s.stat(s.client.tpal, "DDP.Number of Sessions over DDP");
    REQUIRE(!cs.empty());
    CHECK(cs.back().value == 1);
    // the server: the session the client took plus the fresh standing passive one
    const auto ss = s.stat(s.server.tpal, "DDP.Number of Sessions over DDP");
    REQUIRE(ss.size() == 2);
    CHECK(ss[0].value == 1);
    CHECK(ss[1].value == 2);
}

TEST_CASE("ephemeral ports are handed out in sequence from 1024", "[tpal]") {
    Setup s(1, 1, 1, 3);
    s.run();
    const auto ports = s.stat(s.client.app, "Test.Local Port");
    REQUIRE(ports.size() == 3);
    CHECK(ports[0].value == 1024);
    CHECK(ports[1].value == 1025);
    CHECK(ports[2].value == 1026);
}

TEST_CASE("an open to an unknown host fails with a NIL session id", "[tpal]") {
    Setup s(1, 1, 1, 1, "nowhere");
    s.run();
    const auto failed = s.stat(s.client.app, "Test.Open Failed");
    REQUIRE(failed.size() == 1);
    CHECK(s.stat(s.client.app, "Test.Local Port").empty());
    CHECK(s.stat(s.server.app, "Test.Received (bytes)").empty());
    // The failure is a recoverable error, not an abort and not a mere log line: a silent
    // session that never opens must be visible in `Network::errors()`, or a test that only
    // checks `errors().empty()` cannot see a scenario in which nothing ran at all.
    CHECK_FALSE(s.sc.net().sim_ended());
    bool reported = false;
    for (const auto& e : s.sc.net().errors())
        if (e.message.find("host not found") != std::string::npos) reported = true;
    CHECK(reported);
}

TEST_CASE("TPAL results are identical across partitions and thread counts", "[tpal][determinism]") {
    auto run = [](std::uint32_t parts, std::uint32_t threads) {
        Setup s(7, parts, threads, 3);
        s.run();
        std::vector<std::pair<double, double>> out;
        for (const auto& v : s.stat(s.client.app, "Test.Response Time (sec)")) out.push_back({v.time.seconds(), v.value});
        for (const auto& v : s.stat(s.server.app, "Test.Received (bytes)")) out.push_back({v.time.seconds(), v.value});
        for (const auto& v : s.stat(s.client.tpal, "DDP.Session Send Rate (bytes)"))
            out.push_back({v.time.seconds(), v.value});
        for (const auto& v : s.stat(s.client.app, "Test.Local Port")) out.push_back({v.time.seconds(), v.value});
        return out;
    };
    const auto base = run(1, 1);
    REQUIRE(base.size() >= 9);
    for (auto [p, t] : {std::pair{1u, 2u}, std::pair{2u, 1u}, std::pair{2u, 2u}, std::pair{2u, 4u}, std::pair{2u, 8u}}) {
        INFO("partitions " << p << " threads " << t);
        CHECK(run(p, t) == base);
    }
}
