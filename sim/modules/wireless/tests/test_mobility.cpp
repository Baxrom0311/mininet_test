// Mobility: a node whose position is a function of time, read by the propagation-delay and
// received-power stages, without the result depending on anything but simulated time.
#include <algorithm>
#include <cmath>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "test_helpers.hpp"

using Catch::Approx;
using namespace netlab;
using namespace netlab::wireless;
using namespace netlab::wireless::test;

namespace {

StationOptions station(double x, std::int64_t address, std::int64_t dest) {
    StationOptions o;
    o.address = address;
    o.bss_id = kBssidNotUsed;
    o.position = Position{x, 0, 0};
    o.data_rate_bps = 11'000'000.0;
    o.transmit_power_w = 0.005;
    o.rx_power_threshold_dbm = -95.0;
    o.traffic_destination = dest;
    o.packet_size = "constant (8184)";
    o.interarrival = "constant (0.01)";
    o.start_time = 0.1;
    return o;
}

}  // namespace

TEST_CASE("a trajectory is a function of simulated time and nothing else", "[wireless][mobility]") {
    // The geometry on its own, before any radio uses it. A straight-line segment is linear in
    // time between its endpoints, is clamped at both ends, and gives the same answer however
    // many times and in whatever order it is asked.
    auto traj = Trajectory::make({netmodel::Waypoint{SimTime::from_seconds(10.0), Position{100, 0, 0}}});
    REQUIRE(traj.has_value());
    const Position start{0, 0, 0};

    CHECK(traj->at(SimTime{}, start).x == Approx(0.0));
    CHECK(traj->at(SimTime::from_seconds(2.5), start).x == Approx(25.0));
    CHECK(traj->at(SimTime::from_seconds(5.0), start).x == Approx(50.0));
    CHECK(traj->at(SimTime::from_seconds(10.0), start).x == Approx(100.0));
    // Clamped after the last waypoint: the node stops, it does not fly on.
    CHECK(traj->at(SimTime::from_seconds(99.0), start).x == Approx(100.0));
    // Asking out of order gives the same answers.
    CHECK(traj->at(SimTime::from_seconds(2.5), start).x == Approx(25.0));
    CHECK(traj->at(SimTime{}, start).x == Approx(0.0));

    // Several segments, with a turn.
    auto two = Trajectory::make({netmodel::Waypoint{SimTime::from_seconds(4.0), Position{40, 0, 0}},
                                 netmodel::Waypoint{SimTime::from_seconds(8.0), Position{40, 40, 0}}});
    REQUIRE(two.has_value());
    CHECK(two->at(SimTime::from_seconds(2.0), start).x == Approx(20.0));
    CHECK(two->at(SimTime::from_seconds(2.0), start).y == Approx(0.0));
    CHECK(two->at(SimTime::from_seconds(6.0), start).x == Approx(40.0));
    CHECK(two->at(SimTime::from_seconds(6.0), start).y == Approx(20.0));
}

TEST_CASE("a receiver driving away loses the link where the static model says it should",
          "[wireless][mobility]") {
    // The static sweep in test_medium measured the cliff: everything delivered to 850 m, 36 of
    // 40 at 900 m, 6 at 1000 m, nothing from 1200 m. A node that drives out through that range
    // must lose the link in the same place, because the power stage reads its position at the
    // moment of the transmission and nothing else.
    //
    // The receiver starts beside the sender and drives to 2000 m over 20 s - 100 m/s, about
    // Mach 0.3, which is absurd for a WLAN station and exactly what makes the test short.
    Scenario s;
    (void)s.b().add_station("a", station(0.0, 1, 2));
    StationOptions bo = station(0.0, 2, 1);
    bo.start_time = -1.0;
    bo.interarrival = "constant (1000.0)";
    bo.trajectory = straight_line(Position{2000, 0, 0}, SimTime::from_seconds(20.0));
    auto b = s.b().add_station("b", bo);
    REQUIRE(s.n().run_until(SimTime::from_seconds(20.0)).has_value());
    CHECK(s.n().errors().empty());

    // Every delivery, with the distance it happened at. The MSDUs are offered every 10 ms, so
    // the receiver has moved 1 m between one and the next.
    const auto delays = s.stat_values(b.mac, stat::kDelay);
    REQUIRE(!delays.empty());
    WlanMac* mb = s.mac_of(b);
    REQUIRE(mb != nullptr);

    // Find when delivery stopped, from the Throughput statistic's sample times.
    const auto* thr = s.n().local_stat(b.mac, stat::kThroughput);
    REQUIRE(thr != nullptr);
    SimTime last_delivery{};
    for (const auto& x : *thr)
        if (x.value > 0.0) last_delivery = x.time;
    // Position at that moment: 100 m per second from t = 0.
    const double lost_at = last_delivery.seconds() * 100.0;
    // The static sweep put the knee between 900 and 1200 m. A moving node must lose it there
    // too, and the margin is wide only because a 10 ms offer interval samples the range coarsely
    // and the retry logic buys a few hundred metres' worth of extra attempts.
    CHECK(lost_at > 800.0);
    CHECK(lost_at < 1300.0);

    // And it really did deliver plenty before that: about 90 MSDUs over the first 900 m.
    CHECK(mb->msdus_delivered() > 70);
    // After the link is gone, delivery really has stopped: no Throughput sample after it.
    for (const auto& x : *thr) CHECK((x.time <= last_delivery || x.value == 0.0));
}

TEST_CASE("the propagation delay follows the node as it moves", "[wireless][mobility]") {
    // The delay a frame takes to arrive is computed from the positions at the moment it is sent,
    // so a node receding at 100 m/s sees its first bit arrive later with every frame. This is
    // the stage reading the trajectory, measured to the picosecond.
    Scenario s;
    StationOptions ao = station(0.0, 1, kBroadcastAddr);
    ao.interarrival = "constant (1.0)";  // one frame per second, so the geometry is unambiguous
    ao.start_time = 1.0;
    auto a = s.b().add_station("a", ao);
    StationOptions bo = station(0.0, 2, 1);
    bo.start_time = -1.0;
    bo.interarrival = "constant (1000.0)";
    // 300 m per second, straight out, so the distance at t seconds is 300 * t metres and the
    // one-way delay is t microseconds to within a rounding.
    bo.trajectory = straight_line(Position{3000, 0, 0}, SimTime::from_seconds(10.0));
    auto b = s.b().add_station("b", bo);
    REQUIRE(s.n().run_until(SimTime::from_seconds(6.0)).has_value());
    CHECK(s.n().errors().empty());

    // The rising edges of a's transmitter and of b's received power: the difference between a
    // pair is the flight time at that instant.
    auto rises = [&](ObjId module, std::string_view name) {
        std::vector<SimTime> out;
        const auto* sm = s.n().local_stat(module, name);
        REQUIRE(sm != nullptr);
        bool on = false;
        for (const auto& x : *sm) {
            if (x.value > 0.0 && !on) {
                out.push_back(x.time);
                on = true;
            } else if (x.value == 0.0 && on) {
                on = false;
            }
        }
        return out;
    };
    const auto sent = rises(a.tx, stat::kRadioTxBusy);
    const auto arrived = rises(b.rx, stat::kRadioRxPower);
    REQUIRE(sent.size() >= 5);
    REQUIRE(arrived.size() >= 5);

    std::vector<std::int64_t> flights;
    for (std::size_t i = 0; i < sent.size() && i < arrived.size(); ++i)
        flights.push_back((arrived[i] - sent[i]).ps());
    // Each frame leaves one second after the last, by which time b is 300 m further out, so each
    // flight is about 300 / 299 792 458 s = 1 000 692 ps longer than the one before it.
    REQUIRE(flights.size() >= 5);
    for (std::size_t i = 1; i < flights.size(); ++i) {
        const std::int64_t step = flights[i] - flights[i - 1];
        CHECK(step > 900'000);
        CHECK(step < 1'100'000);
    }
    // And the absolute values. The first frame goes at t = 1 s when b is at 300 m, and each
    // figure is d / 299 792 458 s rounded to the nearest picosecond - rounded per distance, so
    // the sequence is not exactly five times the first.
    CHECK(flights[0] == 1'000'692);  //  300 m: 1 000 692.2856 ps
    CHECK(flights[1] == 2'001'385);  //  600 m: 2 001 384.5712 ps
    CHECK(flights[2] == 3'002'077);  //  900 m: 3 002 076.8568 ps
    CHECK(flights[3] == 4'002'769);  // 1200 m: 4 002 769.1424 ps
    CHECK(flights[4] == 5'003'461);  // 1500 m: 5 003 461.4280 ps
}

TEST_CASE("a node moving towards the transmitter gains the link", "[wireless][mobility]") {
    // The other direction, so the test cannot pass by the link simply decaying with time.
    Scenario s;
    (void)s.b().add_station("a", station(0.0, 1, 2));
    StationOptions bo = station(2000.0, 2, 1);
    bo.start_time = -1.0;
    bo.interarrival = "constant (1000.0)";
    bo.trajectory = straight_line(Position{0, 0, 0}, SimTime::from_seconds(20.0));
    auto b = s.b().add_station("b", bo);
    REQUIRE(s.n().run_until(SimTime::from_seconds(20.0)).has_value());
    CHECK(s.n().errors().empty());

    const auto* thr = s.n().local_stat(b.mac, stat::kThroughput);
    REQUIRE(thr != nullptr);
    SimTime first_delivery = SimTime::max();
    for (const auto& x : *thr)
        if (x.value > 0.0) {
            first_delivery = x.time;
            break;
        }
    REQUIRE(first_delivery != SimTime::max());
    // Position at that moment: 2000 m less 100 m per second.
    const double gained_at = 2000.0 - first_delivery.seconds() * 100.0;
    CHECK(gained_at > 800.0);
    CHECK(gained_at < 1300.0);
    CHECK(s.mac_of(b)->msdus_delivered() > 70);
}
