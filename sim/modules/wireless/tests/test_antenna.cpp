// Antenna patterns as data, and the two gain stages that read them.
#include <algorithm>
#include <cmath>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "netlab/wireless/pipeline.hpp"

using Catch::Approx;
using namespace netlab;
using namespace netlab::wireless;

TEST_CASE("an empty pattern is isotropic at 0 dB", "[wireless][antenna]") {
    const AntennaPattern iso = AntennaPattern::isotropic();
    CHECK(iso.isotropic_table());
    CHECK(iso.gain_db(0.0, 0.0) == 0.0);
    CHECK(iso.gain_db(137.0, -42.0) == 0.0);
    CHECK(antenna_gain_db(iso, AntennaOrientation{}, Position{0, 0, 0}, Position{10, 10, 0}) == 0.0);
}

TEST_CASE("direction_between is the geometry it claims", "[wireless][antenna]") {
    CHECK(direction_between(Position{0, 0, 0}, Position{1, 0, 0}).azimuth_deg == Approx(0.0));
    CHECK(direction_between(Position{0, 0, 0}, Position{0, 1, 0}).azimuth_deg == Approx(90.0));
    CHECK(direction_between(Position{0, 0, 0}, Position{-1, 0, 0}).azimuth_deg == Approx(180.0));
    CHECK(direction_between(Position{0, 0, 0}, Position{0, -1, 0}).azimuth_deg == Approx(-90.0));
    CHECK(direction_between(Position{0, 0, 0}, Position{1, 1, 0}).azimuth_deg == Approx(45.0));
    // Straight up is 90 degrees of elevation; 45 up and 45 along gives 45.
    CHECK(direction_between(Position{0, 0, 0}, Position{0, 0, 5}).elevation_deg == Approx(90.0));
    CHECK(direction_between(Position{0, 0, 0}, Position{1, 0, 1}).elevation_deg == Approx(45.0));
    CHECK(direction_between(Position{0, 0, 0}, Position{1, 0, -1}).elevation_deg == Approx(-45.0));
    // A coincident pair has no direction, and must not produce a NaN.
    const Direction d = direction_between(Position{3, 4, 5}, Position{3, 4, 5});
    CHECK(d.azimuth_deg == 0.0);
    CHECK(d.elevation_deg == 0.0);
}

TEST_CASE("a declared table is validated and looked up by nearest direction", "[wireless][antenna]") {
    auto bad = AntennaPattern::from_points("bad", {PatternPoint{200.0, 0.0, 0.0}});
    CHECK_FALSE(bad.has_value());
    auto bad2 = AntennaPattern::from_points("bad", {PatternPoint{0.0, 120.0, 0.0}});
    CHECK_FALSE(bad2.has_value());

    auto made = AntennaPattern::from_points("four-lobe", {
                                                             PatternPoint{0.0, 0.0, 10.0},
                                                             PatternPoint{90.0, 0.0, 0.0},
                                                             PatternPoint{180.0, 0.0, -20.0},
                                                             PatternPoint{-90.0, 0.0, 0.0},
                                                         });
    REQUIRE(made.has_value());
    const AntennaPattern& p = *made;
    CHECK_FALSE(p.isotropic_table());
    CHECK(p.name() == "four-lobe");
    CHECK(p.points().size() == 4);
    CHECK(p.gain_db(0.0, 0.0) == 10.0);
    CHECK(p.gain_db(10.0, 0.0) == 10.0);    // nearest is still boresight
    CHECK(p.gain_db(90.0, 0.0) == 0.0);
    CHECK(p.gain_db(170.0, 0.0) == -20.0);
    CHECK(p.gain_db(-170.0, 0.0) == -20.0); // the azimuth wraps
    CHECK(p.gain_db(190.0, 0.0) == -20.0);  // and so does an out-of-range argument
    CHECK(p.gain_db(-90.0, 0.0) == 0.0);
}

TEST_CASE("the orientation rotates the pattern", "[wireless][antenna]") {
    auto made = AntennaPattern::from_points("front-back", {
                                                              PatternPoint{0.0, 0.0, 6.0},
                                                              PatternPoint{180.0, 0.0, -30.0},
                                                          });
    REQUIRE(made.has_value());
    const Position here{0, 0, 0};
    const Position east{100, 0, 0};
    const Position west{-100, 0, 0};
    AntennaOrientation facing_east;
    CHECK(antenna_gain_db(*made, facing_east, here, east) == 6.0);
    CHECK(antenna_gain_db(*made, facing_east, here, west) == -30.0);
    AntennaOrientation facing_west{180.0, 0.0};
    CHECK(antenna_gain_db(*made, facing_west, here, east) == -30.0);
    CHECK(antenna_gain_db(*made, facing_west, here, west) == 6.0);
}

TEST_CASE("the sector pattern has its peak on boresight and -3 dB at the beam edge",
          "[wireless][antenna]") {
    const AntennaPattern s = AntennaPattern::sector(12.0, 60.0, -20.0);
    CHECK(s.gain_db(0.0, 0.0) == Approx(12.0));
    CHECK(s.gain_db(30.0, 0.0) == Approx(9.0));   // the half-beamwidth edge
    CHECK(s.gain_db(15.0, 0.0) == Approx(11.25)); // quadratic in between
    CHECK(s.gain_db(180.0, 0.0) == Approx(-20.0));
    CHECK(s.gain_db(90.0, 0.0) == Approx(-20.0));
    // A zero beamwidth degenerates to the peak only on boresight.
    const AntennaPattern pencil = AntennaPattern::sector(20.0, 0.0, -40.0);
    CHECK(pencil.gain_db(0.0, 0.0) == Approx(20.0));
    CHECK(pencil.gain_db(5.0, 0.0) == Approx(-40.0));
}

TEST_CASE("the tagain and ragain stages apply the mounted pattern", "[wireless][antenna]") {
    AntennaRegistry reg;
    auto made = AntennaPattern::from_points("front-back", {
                                                              PatternPoint{0.0, 0.0, 6.0},
                                                              PatternPoint{180.0, 0.0, -30.0},
                                                          });
    REQUIRE(made.has_value());
    AntennaMount mount;
    mount.pattern = *made;
    // The transmitter is at the origin facing east; the receiver is east of it facing west, so
    // both see each other on boresight and both contribute +6 dB.
    reg.set(ModuleRef{0, 1}, mount);
    AntennaMount rx_mount;
    rx_mount.pattern = *made;
    rx_mount.orientation.boresight_azimuth_deg = 180.0;
    reg.set(ModuleRef{2, 3}, rx_mount);
    CHECK(reg.size() == 2);
    CHECK(reg.find(ModuleRef{9, 9}) == nullptr);

    TxChannelAttrs t;
    t.data_rate_bps = 1'000'000.0;
    t.bandwidth_hz = 22e6;
    t.min_frequency_hz = 2'401'000'000.0;
    t.power_w = 0.005;
    t.modulation = "dpsk";
    RxChannelAttrs r;
    r.data_rate_bps = 1'000'000.0;
    r.bandwidth_hz = 22e6;
    r.min_frequency_hz = 2'401'000'000.0;
    r.modulation = "dpsk";

    TransmissionData td;
    td.tx = ChannelRef{0, 1, 0};
    td.rx = ChannelRef{2, 3, 0};
    td.tx_attrs = &t;
    td.rx_attrs = &r;
    td.tx_pos = Position{0, 0, 0};
    td.rx_pos = Position{100, 0, 0};
    td.tx_pos_end = td.tx_pos;
    td.rx_pos_end = td.rx_pos;
    td.size_bits = 1024;

    StageContext c;
    auto mods = stages::standard_modulations();
    c.modulations = &mods;

    PipelineDefaults d;
    d.antennas = &reg;
    RadioPipeline p = RadioPipeline::standard(d);
    p.run_tx_side(td, c);
    p.run_rx_prologue(td, c);
    CHECK(td.tx_gain_db == Approx(6.0));
    CHECK(td.rx_gain_db == Approx(6.0));
    // 12 dB of combined gain is a factor of 10^1.2 on the isotropic power at 100 m.
    const double iso = 4.891443880259643e-11;
    CHECK(td.rcvd_power_w == Approx(iso * std::pow(10.0, 1.2)).epsilon(1e-10));

    // Turning the receiver round costs it 36 dB (from +6 to -30).
    AntennaMount turned = rx_mount;
    turned.orientation.boresight_azimuth_deg = 0.0;
    reg.set(ModuleRef{2, 3}, turned);
    TransmissionData td2 = td;
    td2.rcvd_power_w = 0.0;
    p.run_tx_side(td2, c);
    p.run_rx_prologue(td2, c);
    CHECK(td2.rx_gain_db == Approx(-30.0));
    CHECK(td2.rcvd_power_w == Approx(iso * std::pow(10.0, (6.0 - 30.0) / 10.0)).epsilon(1e-10));

    // With no registry the stages are flat 0 dB, which is netmodel's behaviour.
    RadioPipeline flat = RadioPipeline::standard();
    TransmissionData td3 = td;
    flat.run_tx_side(td3, c);
    flat.run_rx_prologue(td3, c);
    CHECK(td3.tx_gain_db == 0.0);
    CHECK(td3.rx_gain_db == 0.0);
    CHECK(td3.rcvd_power_w == Approx(iso).epsilon(1e-12));
}
