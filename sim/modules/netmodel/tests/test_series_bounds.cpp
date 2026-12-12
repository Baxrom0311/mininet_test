// What the SERIES of a node/link statistic writes at the very start of a run - the E-V8 family.
//
// MEASURED on the reference install and verified again, independently, over the 840 vectors of
// every series export this project has staged (sim/docs/validation.md section 22): every statistic
// attached to an object opens with exactly one row at the run's start, carrying the value the
// statistic has at that instant or nothing when it has none. In this module the kernel maintains
// the link and channel statistics, so a level or a rate opens with 0 (an idle link's utilization
// and throughput really are 0) and a per-observation value opens with no value; a module's own
// local statistic is written by a model and so opens with no value whatever its kind.
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "netlab/results/reader.hpp"
#include "test_helpers.hpp"

using namespace nmtest;
using behaviours::PeriodicSource;
using behaviours::Sink;

namespace {

struct Row {
    SimTime t;
    double v;
};

// Every row of one vector as it reaches a reader, the opening row included.
std::vector<Row> rows_of(const results::RunReader& r, const std::string& owner, const std::string& name) {
    auto v = r.open_vector(owner, name);
    REQUIRE(v.has_value());
    std::vector<Row> out;
    v->for_each([&](std::int64_t t_ps, double value) { out.push_back(Row{SimTime::from_ps(t_ps), value}); });
    return out;
}

struct Written {
    std::filesystem::path dir;
    explicit Written(const std::string& tag) : dir(std::filesystem::temp_directory_path() / tag) {
        std::filesystem::remove_all(dir);
    }
    ~Written() { std::filesystem::remove_all(dir); }
    Written(const Written&) = delete;
    Written& operator=(const Written&) = delete;
};

// One duplex 1 Mbit/s link, A sending five 8000-bit packets every 10 ms, B silent. The reverse
// direction therefore carries nothing at all, which is the "registered but never written" case.
struct OneLink {
    Network net{7};
    PtpHost a, b;
    OneLink() {
        a = add_ptp_host(net, "A", std::make_unique<PeriodicSource>(SimTime::from_ms(1), SimTime::from_ms(10), 8000, 5),
                         std::make_unique<Sink>());
        b = add_ptp_host(net, "B", std::make_unique<Sink>(), std::make_unique<Sink>());
        LinkAttrs la;
        la.data_rate_bps = 1e6;
        la.delay = SimTime::from_ms(1);
        REQUIRE(net.add_ptp_link("l", Endpoint{a.node, a.tx, a.rx}, Endpoint{b.node, b.tx, b.rx}, la));
    }
};

}  // namespace

TEST_CASE("a kernel level or rate opens with 0 and a per-observation value opens with nothing",
          "[statistics][series_bounds]") {
    OneLink s;
    // Every one of the four shapes the rule has to tell apart, on ONE link in ONE run - which is
    // how the reference settled it too: throughput and utilization opening 0 while queuing delay
    // opens `Undefined` on the same channel is what showed that the value is the statistic's value
    // at the start rather than a property of who owns it.
    s.net.request_vectors("l", "point-to-point.utilization -->");              // level, written
    s.net.request_vectors("l", "point-to-point.throughput (bits/sec) -->");    // rate, written
    s.net.request_vectors("l", "point-to-point.queuing delay (sec) -->");      // per-packet, written
    s.net.request_vectors("l", "point-to-point.throughput (bits/sec) <--");    // rate, never written
    s.net.request_vectors("l", "point-to-point.queuing delay (sec) <--");      // per-packet, never written
    REQUIRE(run_network(s.net, SimTime::from_ms(100)));

    Written w("netlab_nm_bounds_kernel");
    {
        auto rw = results::RunWriter::create(w.dir, results::RunMeta{1, s.net.seed(), 0});
        REQUIRE(rw.has_value());
        REQUIRE(s.net.write_results(*rw));
        REQUIRE(rw->close());
    }
    auto rr = results::RunReader::open(w.dir);
    REQUIRE(rr.has_value());

    const auto util = rows_of(*rr, "l", "point-to-point.utilization -->");
    REQUIRE(util.size() == 11);  // the opening row + 5 packets x (rise, fall)
    CHECK(util[0].t == SimTime{});
    CHECK(util[0].v == 0.0);
    CHECK(util[1].v == 100.0);

    const auto thr = rows_of(*rr, "l", "point-to-point.throughput (bits/sec) -->");
    REQUIRE(thr.size() == 11);
    CHECK(thr[0].t == SimTime{});
    CHECK(thr[0].v == 0.0);

    const auto qd = rows_of(*rr, "l", "point-to-point.queuing delay (sec) -->");
    REQUIRE(qd.size() == 6);  // the opening row + one sample per packet
    CHECK(qd[0].t == SimTime{});
    CHECK(std::isnan(qd[0].v));
    for (std::size_t i = 1; i < qd.size(); ++i) CHECK_FALSE(std::isnan(qd[i].v));

    // The silent direction: registered, never written, so it is exactly the opening row - with its
    // value, 0, for the rate, and with no value for the per-packet one.
    const auto back_thr = rows_of(*rr, "l", "point-to-point.throughput (bits/sec) <--");
    REQUIRE(back_thr.size() == 1);
    CHECK(back_thr[0].t == SimTime{});
    CHECK(back_thr[0].v == 0.0);
    const auto back_qd = rows_of(*rr, "l", "point-to-point.queuing delay (sec) <--");
    REQUIRE(back_qd.size() == 1);
    CHECK(std::isnan(back_qd[0].v));

    // A statistic nothing ever wrote still gets no SCALAR: the reference's own summary export of
    // one prints every numeric column empty.
    CHECK(rr->scalars().find("l", "point-to-point.throughput (bits/sec) <--") == nullptr);
}

TEST_CASE("a module's own local statistic opens with no value whatever its kind",
          "[statistics][series_bounds]") {
    OneLink s;
    s.net.request_vectors("B", "Traffic Sink.End-to-End Delay (seconds)");
    s.net.request_vectors("B", "Traffic Sink.Traffic Received (packets/sec)");
    REQUIRE(run_network(s.net, SimTime::from_ms(100)));

    Written w("netlab_nm_bounds_local");
    {
        auto rw = results::RunWriter::create(w.dir, results::RunMeta{1, s.net.seed(), 0});
        REQUIRE(rw.has_value());
        REQUIRE(s.net.write_results(*rw));
        REQUIRE(rw->close());
    }
    auto rr = results::RunReader::open(w.dir);
    REQUIRE(rr.has_value());

    // A per-packet value and a rate, both written by a model, both opening with no value - the
    // reference's `Traffic Sink.Traffic Received (packets/sec)`, a rate, opens `Undefined` where a
    // link channel's rate opens 0, so the kind is not what decides it.
    for (const char* name : {"Traffic Sink.End-to-End Delay (seconds)", "Traffic Sink.Traffic Received (packets/sec)"}) {
        INFO(name);
        const auto rows = rows_of(*rr, "B.sink", name);
        REQUIRE(rows.size() == 6);  // the opening row + one per received packet
        CHECK(rows[0].t == SimTime{});
        CHECK(std::isnan(rows[0].v));
        // First packet: offered at 1 ms, 8000 bits at 1 Mbit/s is 8 ms on the wire, 1 ms of link
        // delay on top.
        CHECK(rows[1].t == SimTime::from_ms(10));
    }
}

TEST_CASE("the opening row does not depend on the thread count or the partitioning",
          "[statistics][series_bounds][determinism]") {
    // The project's promise is bit-identical results for any partitioning and any thread count,
    // and a row written outside the event loop is exactly the kind of thing that can break it. The
    // bytes of the whole run directory are compared, not only the row this test is about.
    auto bytes_of = [](std::uint32_t partitions, std::uint32_t threads, const std::string& tag) {
        OneLink s;
        s.net.request_vectors("*", "*");
        REQUIRE(run_network(s.net, SimTime::from_ms(100), partitions, threads));
        Written w(tag);
        {
            auto rw = results::RunWriter::create(w.dir, results::RunMeta{1, s.net.seed(), 0});
            REQUIRE(rw.has_value());
            REQUIRE(s.net.write_results(*rw));
            REQUIRE(rw->close());
        }
        // Every vector, in the writer's own order, with its rows: a map would hide an ordering
        // difference and a hash would hide which row moved.
        auto rr = results::RunReader::open(w.dir);
        REQUIRE(rr.has_value());
        std::vector<std::string> out;
        for (const auto& v : rr->vectors()) {
            std::string line = v.owner + "|" + v.name;
            auto rows = rows_of(*rr, v.owner, v.name);
            for (const Row& r : rows)
                line += " " + std::to_string(r.t.ps()) + ":" + (std::isnan(r.v) ? std::string("nan") : std::to_string(r.v));
            out.push_back(std::move(line));
        }
        return out;
    };
    const auto one = bytes_of(1, 1, "netlab_nm_bounds_p1t1");
    REQUIRE_FALSE(one.empty());
    CHECK(bytes_of(2, 1, "netlab_nm_bounds_p2t1") == one);
    CHECK(bytes_of(2, 2, "netlab_nm_bounds_p2t2") == one);
    CHECK(bytes_of(4, 4, "netlab_nm_bounds_p4t4") == one);
    // And the opening row really is in there: every vector of this network is object-attached.
    CHECK(std::all_of(one.begin(), one.end(), [](const std::string& l) { return l.find(" 0:") != std::string::npos; }));
}
