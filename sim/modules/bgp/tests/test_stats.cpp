// spec-bgp.md section 16 and acceptance tests 69-71: the statistics.
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <memory>
#include <string>
#include <vector>

#include "bgpfix.hpp"
#include "netlab/bgp/stats.hpp"

using namespace netlab::bgp;
using namespace netlab::bgp::testing;
using netlab::process::StatScope;

namespace {

// A one-module network whose process registers the BGP statistics and then runs `body`.
struct StatsRun {
    netlab::process::Network net{netlab::process::NetworkConfig{}};
    netlab::process::ObjId module = netlab::process::kInvalidObjId;
    std::shared_ptr<Stats> stats = std::make_shared<Stats>();

    void run(const std::function<void(Stats&)>& body) {
        (void)register_formats(net.formats());
        auto s = stats;
        auto holder = std::make_shared<std::function<void()>>([s, body] {
            if (!s->registered()) (void)s->register_all();
            body(*s);
        });
        (void)net.models().add("bgp_test_body", [holder] {
            return std::unique_ptr<netlab::process::Process>(std::make_unique<BodyProcess>(holder));
        });
        const auto node = *net.add_node("n");
        netlab::process::ModuleAttrs attrs;
        attrs.process_model = "bgp_test_body";
        module = *net.add_module(node, "bgp", netlab::process::ModuleKind::Processor, attrs);
        (void)net.run_until(sec(1));
    }

    std::size_t samples(std::string_view name, int index = netlab::process::kStatIndexNone) const {
        const auto* v = net.local_stat(module, name, index);
        return v == nullptr ? 0 : v->size();
    }
    std::size_t global_samples(std::string_view name) const { return net.global_stat(name).size(); }
};

}  // namespace

TEST_CASE("20.11 test 69 the registration table: 11 local statistics and 2 global ones") {
    const auto rows = stat_registrations();
    const auto local = static_cast<std::size_t>(
        std::count_if(rows.begin(), rows.end(), [](const StatRegistration& r) { return r.scope == StatScope::Local; }));
    const auto global = static_cast<std::size_t>(std::count_if(
        rows.begin(), rows.end(), [](const StatRegistration& r) { return r.scope == StatScope::Global; }));
    CHECK(local == 11);
    CHECK(global == 2);
    CHECK(rows.size() == 13);

    // The literal table of 16.1 and 16.2.
    struct Expect {
        std::string_view name;
        int index;
        StatScope scope;
        std::string_view display;
    };
    const std::vector<Expect> expected = {
        {"BGP.Traffic Sent (bits/sec)", -1, StatScope::Local, ""},
        {"BGP.Traffic Received (bits/sec)", -1, StatScope::Local, ""},
        {"BGP.Traffic Sent (packets/sec)", 0, StatScope::Local, "Traffic Sent (packets/sec)"},
        {"BGP.Traffic Received (packets/sec)", 0, StatScope::Local, "Traffic Received (packets/sec)"},
        {"BGP.Traffic Sent (packets/sec)", 1, StatScope::Local, "Updates Sent (packets/sec)"},
        {"BGP.Traffic Received (packets/sec)", 1, StatScope::Local, "Updates Received (packets/sec)"},
        {"BGP.Traffic Sent (packets/sec)", 2, StatScope::Local, "Notification Messages Sent (packets/sec)"},
        {"BGP.Traffic Received (packets/sec)", 2, StatScope::Local, "Notification Messages Received (packets/sec)"},
        {"BGP.Traffic Sent (packets/sec)", 3, StatScope::Local, "Keepalive Messages Sent (packets/sec)"},
        {"BGP.Traffic Received (packets/sec)", 3, StatScope::Local, "Keepalive Messages Received (packets/sec)"},
        {"BGP.Policy Discards", -1, StatScope::Local, ""},
        {"BGP.Traffic Sent (bits/sec)", -1, StatScope::Global, ""},
        {"BGP.Traffic Received (bits/sec)", -1, StatScope::Global, ""},
    };
    REQUIRE(rows.size() == expected.size());
    for (std::size_t i = 0; i < rows.size(); ++i) {
        INFO("row " << i);
        CHECK(rows[i].name == expected[i].name);
        CHECK(rows[i].index == expected[i].index);
        CHECK(rows[i].scope == expected[i].scope);
        CHECK(rows[i].display == expected[i].display);
    }
    // 16.4: no statistic reports a route count.
    for (const StatRegistration& r : rows) {
        CHECK(r.name.find("entries") == std::string_view::npos);
        CHECK(r.name.find("Routes") == std::string_view::npos);
        CHECK(r.display.find("entries") == std::string_view::npos);
    }
}

TEST_CASE("16.1 the registration applies the display names") {
    StatsRun r;
    r.run([](Stats&) {});
    const auto* m = r.net.module(r.module);
    REQUIRE(m != nullptr);
    const auto* t1 = m->find_stat("BGP.Traffic Sent (packets/sec)", 1);
    REQUIRE(t1 != nullptr);
    CHECK(t1->shown_name() == "Updates Sent (packets/sec)");
    const auto* bits = m->find_stat("BGP.Traffic Sent (bits/sec)");
    REQUIRE(bits != nullptr);
    CHECK(bits->shown_name() == "BGP.Traffic Sent (bits/sec)");
    // Every registration exists, local and global.
    for (const StatRegistration& row : stat_registrations()) {
        INFO(row.name << " [" << row.index << "]");
        CHECK(m->find_stat(row.name, row.index, row.scope) != nullptr);
    }
}

TEST_CASE("20.11 test 70 one KEEPALIVE writes 8 samples, and none on the other indices") {
    StatsRun r;
    r.run([](Stats& s) { s.traffic_sent(kKeepaliveBits, PacketType::KeepAlive); });
    CHECK(r.samples("BGP.Traffic Sent (bits/sec)") == 2);
    CHECK(r.samples("BGP.Traffic Sent (packets/sec)", 0) == 2);
    CHECK(r.samples("BGP.Traffic Sent (packets/sec)", 3) == 2);
    CHECK(r.global_samples("BGP.Traffic Sent (bits/sec)") == 2);
    CHECK(r.samples("BGP.Traffic Sent (packets/sec)", 1) == 0);
    CHECK(r.samples("BGP.Traffic Sent (packets/sec)", 2) == 0);
    CHECK(r.stats->writes() == 8);
    // 16.5: the pulse is the value then 0.0, both at the same simulated time.
    const auto* v = r.net.local_stat(r.module, "BGP.Traffic Sent (bits/sec)");
    REQUIRE(v != nullptr);
    REQUIRE(v->size() == 2);
    CHECK((*v)[0].value == 152.0);
    CHECK((*v)[1].value == 0.0);
    CHECK((*v)[0].time == (*v)[1].time);
}

TEST_CASE("20.11 test 71 an OPEN has no per-type statistic: 6 samples") {
    StatsRun r;
    r.run([](Stats& s) { s.traffic_sent(kOpenBits, PacketType::Open); });
    CHECK(r.stats->writes() == 6);
    CHECK(r.samples("BGP.Traffic Sent (packets/sec)", 0) == 2);
    CHECK(r.samples("BGP.Traffic Sent (packets/sec)", 1) == 0);
    CHECK(r.samples("BGP.Traffic Sent (packets/sec)", 2) == 0);
    CHECK(r.samples("BGP.Traffic Sent (packets/sec)", 3) == 0);
}

TEST_CASE("16.1 the received side and the per-type indices of UPDATE and NOTIFICATION") {
    StatsRun r;
    r.run([](Stats& s) {
        s.traffic_received(384, PacketType::Update);
        s.traffic_received(kNotificationBits, PacketType::Notification);
    });
    CHECK(r.samples("BGP.Traffic Received (bits/sec)") == 4);
    CHECK(r.samples("BGP.Traffic Received (packets/sec)", 0) == 4);
    CHECK(r.samples("BGP.Traffic Received (packets/sec)", 1) == 2);
    CHECK(r.samples("BGP.Traffic Received (packets/sec)", 2) == 2);
    CHECK(r.samples("BGP.Traffic Received (packets/sec)", 3) == 0);
    CHECK(r.samples("BGP.Traffic Sent (bits/sec)") == 0);
}

TEST_CASE("20.8 test 54 two policy discards are two 1.0 samples and two paired zeroes") {
    StatsRun r;
    r.run([](Stats& s) {
        s.policy_discard();
        s.policy_discard();
    });
    const auto* v = r.net.local_stat(r.module, "BGP.Policy Discards");
    REQUIRE(v != nullptr);
    REQUIRE(v->size() == 4);
    CHECK((*v)[0].value == 1.0);
    CHECK((*v)[1].value == 0.0);
    CHECK((*v)[2].value == 1.0);
    CHECK((*v)[3].value == 0.0);
    const auto ones = std::count_if(v->begin(), v->end(), [](const netlab::process::Sample& s) {
        return s.value == 1.0;
    });
    CHECK(ones == 2);
}
