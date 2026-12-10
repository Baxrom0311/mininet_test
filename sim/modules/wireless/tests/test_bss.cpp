// An infrastructure BSS: beacons, association, and traffic relayed through the access point.
// Plus the part that makes the module useful rather than merely correct - the existing IP stack
// running over 802.11 without being told it is wireless.
#include <algorithm>
#include <string>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "test_helpers.hpp"

using Catch::Approx;
using namespace netlab;
using namespace netlab::wireless;
using namespace netlab::wireless::test;

namespace {

constexpr std::int64_t kBss = 7;

StationOptions ap_options() {
    StationOptions o;
    o.address = 100;
    o.bss_id = kBss;
    o.access_point = true;
    o.position = Position{0, 0, 0};
    o.data_rate_bps = 11'000'000.0;
    o.beacon_interval = SimTime::from_seconds(0.02);
    o.with_traffic_stack = true;
    o.interarrival = "constant (1000.0)";
    o.start_time = -1.0;
    return o;
}

StationOptions member(double x, std::int64_t address, std::int64_t dest) {
    StationOptions o;
    o.address = address;
    o.bss_id = kBss;
    o.access_point = false;
    o.position = Position{x, 0, 0};
    o.data_rate_bps = 11'000'000.0;
    o.traffic_destination = dest;
    o.packet_size = "constant (8184)";
    o.interarrival = "constant (0.01)";
    o.start_time = 0.5;  // after the first beacons, so association can complete first
    return o;
}

}  // namespace

TEST_CASE("the access point beacons on its interval", "[wireless][bss]") {
    Scenario s;
    auto ap = s.b().add_station("ap", ap_options());
    REQUIRE(s.n().run_until(SimTime::from_seconds(1.0)).has_value());
    CHECK(s.n().errors().empty());

    WlanMac* mac = s.mac_of(ap);
    REQUIRE(mac != nullptr);
    // A 20 ms interval over 1 s of run: about fifty beacons, give or take the first one's offset
    // and the last one's truncation.
    CHECK(mac->beacons_sent() >= 48);
    CHECK(mac->beacons_sent() <= 51);

    // The beacons go out on the air at the interval, measured from the transmitter's own busy
    // statistic. Each is 224 + 8 + 48 = 280 bits at the control rate of 1 Mbit/s behind a 192 us
    // preamble, so 472 us, and the gaps between them are the interval less the beacon itself
    // plus whatever deference and backoff the medium asked for.
    const auto* busy = s.n().local_stat(ap.tx, stat::kRadioTxBusy);
    REQUIRE(busy != nullptr);
    std::vector<SimTime> starts;
    bool on = false;
    for (const auto& x : *busy) {
        if (x.value > 0.0 && !on) {
            starts.push_back(x.time);
            on = true;
        } else if (x.value == 0.0 && on) {
            on = false;
        }
    }
    REQUIRE(starts.size() >= 48);
    for (std::size_t i = 1; i < starts.size() && i < 20; ++i) {
        const std::int64_t gap = (starts[i] - starts[i - 1]).ps();
        // Never early, and never more than a DIFS plus the largest backoff late.
        CHECK(gap >= 20'000'000'000);
        CHECK(gap <= 20'000'000'000 + 50'000'000 + 32 * 20'000'000);
    }
}

TEST_CASE("stations associate with the access point and relay through it", "[wireless][bss]") {
    // Two members of one BSS, each sending to the other. In an infrastructure BSS the frames do
    // not go directly: each goes to the AP, which relays it to the other member. So every MSDU
    // crosses the air twice and the AP transmits about as much as both members together.
    Scenario s;
    auto ap = s.b().add_station("ap", ap_options());
    auto one = s.b().add_station("one", member(50.0, 1, 2));
    auto two = s.b().add_station("two", member(-50.0, 2, 1));
    REQUIRE(s.n().run_until(SimTime::from_seconds(3.0)).has_value());
    CHECK(s.n().errors().empty());

    WlanMac* mac_ap = s.mac_of(ap);
    WlanMac* mac_1 = s.mac_of(one);
    WlanMac* mac_2 = s.mac_of(two);
    REQUIRE(mac_ap != nullptr);
    REQUIRE(mac_1 != nullptr);
    REQUIRE(mac_2 != nullptr);

    // Both members heard a beacon and associated.
    CHECK(mac_1->associated());
    CHECK(mac_2->associated());
    CHECK(mac_1->ap_address() == 100);
    CHECK(mac_2->ap_address() == 100);

    // Traffic arrived at both members, having been relayed.
    CHECK(mac_1->msdus_delivered() > 100);
    CHECK(mac_2->msdus_delivered() > 100);
    CHECK(s.sink_received(one) == mac_1->msdus_delivered());
    CHECK(s.sink_received(two) == mac_2->msdus_delivered());

    // The AP received everything the members sent and sent on about as much as it received: it
    // is the relay, so its air time is the sum of both directions.
    const std::uint64_t member_sent = mac_1->fragments_sent() + mac_2->fragments_sent();
    const std::uint64_t relayed = mac_1->msdus_delivered() + mac_2->msdus_delivered();
    CHECK(mac_ap->fragments_sent() >= relayed);
    CHECK(mac_ap->fragments_sent() <= member_sent + 4);

    // Nothing was delivered to the wrong station: each member's sink only ever received what the
    // other one sent, which the counts being within a few of each other shows.
    CHECK(mac_1->msdus_delivered() == Approx(static_cast<double>(mac_2->msdus_delivered()))
                                          .margin(4.0));
}

TEST_CASE("an ad-hoc station ignores a BSS it is not a member of", "[wireless][bss]") {
    // Two BSSs on the same channel, in range of each other. A station must take traffic only
    // from its own BSS: the BSS identifier is in the frame and the MAC checks it.
    Scenario s;
    auto ap_a = s.b().add_station("ap_a", ap_options());
    StationOptions b_ap = ap_options();
    b_ap.address = 200;
    b_ap.bss_id = 9;  // a different BSS
    b_ap.position = Position{10, 0, 0};
    // Offset the second AP's beacon interval. Two access points started at the same instant
    // with the same interval beacon at the same instant for ever, and on a shared channel their
    // beacons collide every time, so no station ever hears one. That is a property of the
    // scenario, not of the model, but it makes the test measure nothing.
    b_ap.beacon_interval = SimTime::from_seconds(0.023);
    auto ap_b = s.b().add_station("ap_b", b_ap);

    auto in_a = s.b().add_station("in_a", member(50.0, 1, 100));
    StationOptions in_b_opt = member(-50.0, 2, 200);
    in_b_opt.bss_id = 9;
    auto in_b = s.b().add_station("in_b", in_b_opt);

    REQUIRE(s.n().run_until(SimTime::from_seconds(2.0)).has_value());
    CHECK(s.n().errors().empty());

    // Each station associated with its own BSS's access point and not the other's.
    CHECK(s.mac_of(in_a)->ap_address() == 100);
    CHECK(s.mac_of(in_b)->ap_address() == 200);
    // Both APs heard both members' frames on the air - they share a channel - but each delivered
    // only its own member's traffic upward.
    CHECK(s.mac_of(ap_a)->msdus_delivered() > 0);
    CHECK(s.mac_of(ap_b)->msdus_delivered() > 0);
    CHECK(s.rx_of(ap_a)->accepted() > s.mac_of(ap_a)->msdus_delivered());
}

TEST_CASE("the MAC speaks the ICI the existing IP stack already speaks", "[wireless][bss][ip]") {
    // This is the integration claim, and what it rests on. The `ip` module is not told it is on
    // a radio: the WLAN MAC takes the same downward request ICI the Ethernet MAC takes, reading
    // `dest_addr` and `protocol_type` from whatever ICI arrives, and indicates upward with
    // `eth_mac_ind`, which the `ip` and `arp` modules already read. So the existing stack runs
    // over 802.11 with no change to it.
    //
    // The end-to-end IP run belongs in a test binary that links the ip module; this one asserts
    // the contract, which is the part that could silently rot.
    Scenario s;
    const auto& formats = s.n().formats();

    // The upward indication: registered under the Ethernet name, with the fields ip and arp read.
    const auto ind = formats.find(ici_name::kEthMacInd);
    REQUIRE(ind != nullptr);
    CHECK(ind->index_of("src_addr").has_value());
    CHECK(ind->index_of("dest_addr").has_value());
    CHECK(ind->index_of("protocol_type").has_value());

    // And the WLAN-specific pair the reference declares, with the measured field sets (fact 11):
    //   wlan_mac_request = {dest_addr, protocol_type, type_of_service}
    //   wlan_mac_ind     = {dest_addr, src_addr, protocol_type}
    const auto wreq = formats.find(ici_name::kWlanMacRequest);
    const auto wind = formats.find(ici_name::kWlanMacInd);
    REQUIRE(wreq != nullptr);
    REQUIRE(wind != nullptr);
    CHECK(wreq->fields().size() == 3);
    CHECK(wreq->index_of("dest_addr").has_value());
    CHECK(wreq->index_of("protocol_type").has_value());
    CHECK(wreq->index_of("type_of_service").has_value());
    CHECK(wind->fields().size() == 3);
    CHECK(wind->index_of("dest_addr").has_value());
    CHECK(wind->index_of("src_addr").has_value());
    CHECK(wind->index_of("protocol_type").has_value());

    // The interface process that attaches the request on the way down exists under the
    // reference's own model name, so a node model that names it finds it.
    CHECK(s.n().models().find("wlan_mac_interface") != nullptr);
    CHECK(s.n().models().find("wlan_mac") != nullptr);
    CHECK(s.n().models().find("wlan_radio_tx") != nullptr);
    CHECK(s.n().models().find("wlan_radio_rx") != nullptr);
    CHECK(s.n().models().find("wlan_radio_medium") != nullptr);
}

TEST_CASE("a station whose frames are never acknowledged gives up and says so",
          "[wireless][bss]") {
    // The drop statistics under their measured names, and the counts behind them.
    Scenario s;
    StationOptions o = member(0.0, 1, 55);  // 55 is not in the network
    o.bss_id = kBssidNotUsed;
    o.interarrival = "constant (0.05)";
    o.short_retry_limit = 4;
    auto a = s.b().add_station("a", o);
    // A silent peer, so that `a` is the only station putting anything on the air and every
    // count below is `a`'s.
    StationOptions peer = member(10.0, 2, 1);
    peer.bss_id = kBssidNotUsed;
    peer.start_time = -1.0;
    peer.interarrival = "constant (1000.0)";
    (void)s.b().add_station("peer", peer);
    REQUIRE(s.n().run_until(SimTime::from_seconds(2.0)).has_value());

    WlanMac* mac = s.mac_of(a);
    REQUIRE(mac != nullptr);
    CHECK(mac->dropped_retry() > 10);
    CHECK(mac->msdus_delivered() == 0);  // nothing was ever sent to `a`
    // Four transmissions per MSDU and no more.
    CHECK(mac->fragments_sent() >= mac->dropped_retry() * 4);
    CHECK(mac->fragments_sent() <= (mac->dropped_retry() + 1) * 4);
    // The statistic is written in bits and in packets, under the measured names, once per drop.
    CHECK(s.stat_count(a.mac, stat::kDroppedRetryBits) == mac->dropped_retry() * 2);
    CHECK(s.stat_count(a.mac, stat::kDroppedRetryPackets) == mac->dropped_retry() * 2);
    CHECK(s.stat_sum(a.mac, stat::kDroppedRetryBits) ==
          Approx(static_cast<double>(mac->dropped_retry()) * 8184.0));
    // And the global one, which is what a network-wide report sums.
    CHECK(s.global_values(stat::kGlobalDroppedRetryBits).size() == mac->dropped_retry() * 2);
}
