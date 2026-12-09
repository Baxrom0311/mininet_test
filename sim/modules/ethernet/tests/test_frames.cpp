// Frame geometry and single-frame timing (acceptance tests 1 and 2 of the Ethernet spec).
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "test_helpers.hpp"

using namespace netlab;
using namespace netlab::ethernet;
using namespace netlab::ethernet::testing;
using Catch::Matchers::WithinAbs;

namespace {

struct TwoStations {
    Scenario s;
    StationNode a, b;

    explicit TwoStations(double rate = kRate100M, SimTime delay = SimTime{}, bool fdx = true) : s(1) {
        a = add_test_station(s, "A", fdx);
        b = add_test_station(s, "B", fdx, kAutoAssignAddr, 0, false);
        LinkSpec spec;
        spec.rate = rate;
        spec.delay = delay;
        s.build->connect(a.port, b.port, spec);
    }
};

}  // namespace

TEST_CASE("frame sizes: header, padding, tag and the maximum payload", "[frames]") {
    TwoStations t(kRate100M, us(10));
    // 46 bytes of payload -> the minimum 576-bit frame; 1500 bytes -> 12208 bits.
    set_injector(t.s.n(), t.a.mac_if, 368, 1, kProtoIp);
    inject(t.s.n(), t.a.mac_if, SimTime::from_seconds(1.0), 1);
    set_injector(t.s.n(), t.b.mac_if, 12000, 0, kProtoIp);
    inject(t.s.n(), t.b.mac_if, SimTime::from_seconds(2.0), 1);
    REQUIRE(t.s.n().run_until(SimTime::from_seconds(3.0)));

    const auto* rx_b = llc_of(t.s.n(), t.b.mac_if);
    const auto* rx_a = llc_of(t.s.n(), t.a.mac_if);
    REQUIRE(rx_b != nullptr);
    REQUIRE(rx_a != nullptr);
    REQUIRE(rx_b->received().size() == 1);
    REQUIRE(rx_a->received().size() == 1);
    // The payload is delivered, not the frame.
    CHECK(rx_b->received()[0].bits == 368);
    CHECK(rx_a->received()[0].bits == 12000);

    // Traffic Received (bits) records the payload size at a station.
    CHECK(stat_sum(t.s.n(), t.b.mac, "Ethernet.Traffic Received (bits)") == 368.0);
    CHECK(stat_sum(t.s.n(), t.a.mac, "Ethernet.Load (bits)") == 368.0);
}

TEST_CASE("frame geometry of the encapsulated frame", "[frames]") {
    Scenario s(1);
    register_formats(s.n().formats());
    auto fmt = s.n().formats().find(fmt_name::kEthernetV2);
    REQUIRE(fmt != nullptr);
    packet::PacketIdGenerator ids(0);
    packet::Packet frame = packet::Packet::create(ids, SimTime{}, fmt);
    refresh_frame_size(frame);
    CHECK(frame.size_bits() == kMacHeaderSize);  // 208 bits of header including the preamble
    packet::Packet payload = packet::Packet::abstract(ids, SimTime{}, 12000);
    frame.encapsulate(std::move(payload));
    CHECK(frame.size_bits() == 12208);
    netaddr::VlanTag tag;
    tag.vid = netaddr::VlanId{10};
    set_vlan_tag(frame, tag);
    CHECK(frame.size_bits() == 12240);
    clear_vlan_tag(frame);
    CHECK(frame.size_bits() == 12208);

    packet::Packet small = packet::Packet::create(ids, SimTime{}, fmt);
    refresh_frame_size(small);
    small.encapsulate(packet::Packet::abstract(ids, SimTime{}, 8));
    pad_to_minimum(small);
    CHECK(small.size_bits() == kMinFrameTotal);
}

TEST_CASE("payloads above the maximum are dropped at the MAC", "[frames]") {
    TwoStations t(kRate100M, us(10));
    set_injector(t.s.n(), t.a.mac_if, kMaxDataSize + 8, 1, kProtoIp);
    inject(t.s.n(), t.a.mac_if, SimTime::from_seconds(1.0), 1);
    REQUIRE(t.s.n().run_until(SimTime::from_seconds(2.0)));
    const auto* rx_b = llc_of(t.s.n(), t.b.mac_if);
    REQUIRE(rx_b != nullptr);
    CHECK(rx_b->received().empty());
    // Load is counted, Traffic Received is not, and the drop is logged once.
    CHECK(stat_sum(t.s.n(), t.a.mac, "Ethernet.Load (bits)") == static_cast<double>(kMaxDataSize + 8));
    CHECK(stat_sum(t.s.n(), t.b.mac, "Ethernet.Traffic Received (bits)") == 0.0);
}

TEST_CASE("single frame delay over a point-to-point link", "[frames][timing]") {
    for (const double rate : {kRate100M, kRate10M}) {
        TwoStations t(rate, us(10));
        set_injector(t.s.n(), t.a.mac_if, 12000, 1, kProtoIp);
        inject(t.s.n(), t.a.mac_if, SimTime::from_seconds(1.0), 1);
        REQUIRE(t.s.n().run_until(SimTime::from_seconds(2.0)));
        const auto* rx = llc_of(t.s.n(), t.b.mac_if);
        REQUIRE(rx != nullptr);
        REQUIRE(rx->received().size() == 1);
        const SimTime expected = SimTime::from_seconds(1.0) + bit_time(12208, rate) + us(10);
        CHECK(rx->received()[0].time == expected);
        // The Ethernet.Delay statistic measures exactly the same interval.
        const auto delay = stat(t.s.n(), t.b.mac, "Ethernet.Delay (sec)");
        REQUIRE(delay.size() == 1);
        CHECK_THAT(delay[0].value, WithinAbs(bit_time(12208, rate).seconds() + 10e-6, 1e-15));
    }
}

TEST_CASE("addresses are assigned 0..N-1 in module order", "[frames][address]") {
    Scenario s(1);
    auto a = add_test_station(s, "A");
    auto b = add_test_station(s, "B");
    auto c = add_test_station(s, "C", true, 7);  // static address outside the pool
    LinkSpec spec;
    spec.rate = kRate100M;
    s.build->connect(a.port, b.port, spec);
    REQUIRE(s.n().run_until(SimTime::from_seconds(0.1)));
    CHECK(mac_of(s.n(), a.mac)->address() == 0);
    CHECK(mac_of(s.n(), b.mac)->address() == 1);
    // C is unconnected: it registers but takes no address.
    CHECK(mac_of(s.n(), c.mac)->mode() == OpMode::NotConnected);
}
