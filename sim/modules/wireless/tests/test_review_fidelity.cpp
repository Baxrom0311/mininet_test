// Defects this module shipped with, each pinned so it cannot come back. Every one of them was
// confirmed against the installed reference model files before it was fixed; section 9 of
// sim/docs/wireless.md names the fact each check rests on.
//
// 1. An erroneous reception did not reach the MAC, so the EIFS the model documents never
//    happened and a collision cost a DIFS (fact 32).
// 2. The higher layer's protocol number and the sender's address were thrown away, so the
//    indication the MAC hands up carried -1 and 0 and no ARP could have worked (fact 33).
// 3. A partial reassembly was never discarded, so after one incomplete MSDU every later
//    unfragmented frame from that source delivered the WRONG packet (fact 34).
// 4. A fragmentation threshold of 0 octets divided by zero.
// 5. The reception-power threshold the MAC reads was never given to the ecc stage, so a
//    builder-made scenario had none at all (fact 7).
// 6. The association bit was written into `Accept`, which belongs to the ecc stage (fact 32).
#include <cmath>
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
    o.interarrival = "constant (0.002)";
    o.start_time = 0.1;
    o.buffer_bits = 10'000'000;
    return o;
}

StationOptions silent(double x, std::int64_t address, std::int64_t dest) {
    StationOptions o = station(x, address, dest);
    o.start_time = -1.0;
    o.interarrival = "constant (1000.0)";
    return o;
}

}  // namespace

// ---- 1. the EIFS ------------------------------------------------------------------------------

TEST_CASE("an undecodable reception reaches the MAC and makes it wait an EIFS",
          "[wireless][review][eifs]") {
    // Two senders hidden from each other by a range limit, both in range of a listener. Their
    // frames collide at the listener, which cannot decode either. MEASURED (fact 32): the
    // reference's receiver hands an erroneous frame up with the `Accept` field cleared and its
    // MAC then defers for an EIFS, not a DIFS. Before the fix the receiver destroyed the frame,
    // `wait_eifs_` was never set by anything, and the EIFS path in `medium_idle_now` was
    // unreachable code - which also made open item 13's claim that a collision costs an EIFS
    // here false.
    Scenario s;
    PipelineDefaults d;
    d.max_range_m = 600.0;
    s.s().install_standard_pipeline(d);

    StationOptions left = station(-500.0, 1, 3);
    left.interarrival = "constant (0.2)";
    left.start_time = 1.0;
    (void)s.b().add_station("left", left);
    StationOptions right = station(500.0, 2, 3);
    right.interarrival = "constant (0.2)";
    right.start_time = 1.0;  // the same instant, so the frames always overlap
    (void)s.b().add_station("right", right);
    auto m = s.b().add_station("middle", silent(0.0, 3, kBroadcastAddr));

    REQUIRE(s.n().run_until(SimTime::from_seconds(2.0)).has_value());
    CHECK(s.n().errors().empty());
    WlanMac* mm = s.mac_of(m);
    REQUIRE(mm != nullptr);
    // The listener learned about the collisions rather than having them hidden from it.
    CHECK(mm->bad_frames() > 0);
    // And it learned about each rejected reception exactly once: every reception the receiver
    // locked on to and could not decode is one bad frame at the MAC above it.
    RadioReceiver* rxm = s.rx_of(m);
    REQUIRE(rxm != nullptr);
    CHECK(mm->bad_frames() <= rxm->rejected());
    // The EIFS is spent by the time the run ends (the flag is consumed when the deference is
    // scheduled), but its trace is in the NAV the bad frame pushed out.
    CHECK(mm->nav().ps() > 0);
}

TEST_CASE("an undecodable reception delays the next contention by an EIFS, not a DIFS",
          "[wireless][review][eifs]") {
    // The timing, read off the air. The listener has traffic of its own, so the interval between
    // the end of a reception and its next transmission is observable. An EIFS on 802.11b DSSS is
    // 364 us against a DIFS of 50 us, so the two cannot be confused.
    //
    // The two hidden senders address EACH OTHER, not the listener, so the listener never owes an
    // ACK or a CTS - every transmission it makes is a contention, never a response a SIFS after
    // something. Its own traffic goes to an address nobody has, so it never receives an ACK
    // either.
    Scenario s;
    PipelineDefaults d;
    d.max_range_m = 600.0;
    s.s().install_standard_pipeline(d);

    StationOptions left = station(-500.0, 1, 2);
    left.interarrival = "constant (0.05)";
    left.start_time = 1.0;
    (void)s.b().add_station("left", left);
    StationOptions right = station(500.0, 2, 1);
    right.interarrival = "constant (0.05)";
    right.start_time = 1.0;
    (void)s.b().add_station("right", right);
    StationOptions mid = station(0.0, 3, 99);  // address 99 does not exist
    mid.interarrival = "constant (0.05)";
    mid.start_time = 1.02;
    auto m = s.b().add_station("middle", mid);

    REQUIRE(s.n().run_until(SimTime::from_seconds(2.0)).has_value());
    WlanMac* mm = s.mac_of(m);
    REQUIRE(mm != nullptr);
    REQUIRE(mm->bad_frames() > 0);

    // Every transmission of the listener began at least one EIFS after the last bit of the
    // frame it could not decode, never merely one DIFS after it. The receiver's own power
    // statistic gives the reception boundaries and the transmitter's busy statistic the
    // transmission starts, so nothing here is read out of the model's internals.
    const auto* busy = s.n().local_stat(m.tx, stat::kRadioTxBusy);
    const auto* power = s.n().local_stat(m.rx, stat::kRadioRxPower);
    REQUIRE(busy != nullptr);
    REQUIRE(power != nullptr);
    std::vector<SimTime> starts;
    bool up = false;
    for (const auto& sm : *busy) {
        const bool now_up = sm.value > 0.5;
        if (now_up && !up) starts.push_back(sm.time);
        up = now_up;
    }
    std::vector<SimTime> idle_at;  // when the receiver's power fell back to zero
    for (const auto& sm : *power)
        if (sm.value == 0.0) idle_at.push_back(sm.time);
    REQUIRE(!starts.empty());
    REQUIRE(!idle_at.empty());

    const PhyParams ds = phy_params(PhyType::DsssLong, 11'000'000.0);
    REQUIRE(ds.difs().ps() == 50'000'000);
    REQUIRE(eifs(ds).ps() == 364'000'000);
    std::size_t checked = 0;
    for (const SimTime t : starts) {
        // The last moment the medium went idle before this transmission began.
        SimTime last_idle{};
        for (const SimTime i : idle_at)
            if (i <= t && i > last_idle) last_idle = i;
        if (last_idle.ps() == 0) continue;
        const std::int64_t gap = t.ps() - last_idle.ps();
        // This station never owes a response, so every transmission it makes is a contention
        // and must be at least an interframe space after the medium went idle.
        CHECK(gap >= ds.difs().ps());
        ++checked;
    }
    CHECK(checked > 0);
    // At least one of them waited the EIFS: this station's receiver only ever saw collisions
    // from the two hidden senders, so after the first one the next contention is an EIFS away.
    std::size_t eifs_gaps = 0;
    for (const SimTime t : starts) {
        SimTime last_idle{};
        for (const SimTime i : idle_at)
            if (i <= t && i > last_idle) last_idle = i;
        if (last_idle.ps() == 0) continue;
        if (t.ps() - last_idle.ps() >= eifs(ds).ps()) ++eifs_gaps;
    }
    CHECK(eifs_gaps > 0);
}

// ---- 2. the indication the higher layer gets --------------------------------------------------

TEST_CASE("the indication carries the sender's address and the higher layer's protocol",
          "[wireless][review][ici]") {
    // MEASURED (fact 33): `wlan_mac_ind` is {dest_addr, src_addr, protocol_type} and the
    // reference fills src_addr with the ORIGINATING station's address and protocol_type with the
    // number the sender's request ICI carried, which it keeps in its own per-MSDU queue entry.
    // This module read protocol_type and threw it away, and indicated src_addr as -1 and
    // protocol_type as 0 - so `arp`, which demultiplexes on protocol_type and learns a
    // neighbour's hardware address from src_addr, could not have run over it. Section 7 of the
    // document claimed it could.
    Scenario s;
    auto a = s.b().add_station("a", station(0.0, 11, 22));
    auto b = s.b().add_station("b", silent(50.0, 22, 11));
    // `wlan_mac_interface` attaches the request ICI; its Protocol Type attribute is what the
    // sending higher layer declares.
    s.n().set_attr(a.mac_if, "Protocol Type", process::AttrValue{std::int64_t{2054}});  // ARP

    REQUIRE(s.n().run_until(SimTime::from_seconds(0.5)).has_value());
    WlanMac* mb = s.mac_of(b);
    REQUIRE(mb != nullptr);
    REQUIRE(mb->msdus_delivered() > 0);
    CHECK(mb->last_indication().dest_addr == 22);
    CHECK(mb->last_indication().src_addr == 11);
    CHECK(mb->last_indication().protocol_type == 2054);
}

TEST_CASE("an access point relays the originating station's address and protocol",
          "[wireless][review][ici]") {
    // The same thing across the two hops of an infrastructure BSS: the station that finally
    // receives the MSDU must be told who first sent it, not that the access point did.
    Scenario s;
    StationOptions ap;
    ap.address = 100;
    ap.bss_id = 7;
    ap.access_point = true;
    ap.position = Position{0, 0, 0};
    ap.data_rate_bps = 11'000'000.0;
    ap.with_traffic_stack = false;
    ap.beacon_interval = SimTime::from_ps(20'000'000'000);
    (void)s.b().add_station("ap", ap);

    StationOptions one = station(30.0, 1, 2);
    one.bss_id = 7;
    one.interarrival = "constant (0.01)";
    auto s1 = s.b().add_station("one", one);
    s.n().set_attr(s1.mac_if, "Protocol Type", process::AttrValue{std::int64_t{2048}});  // IPv4

    StationOptions two = silent(-30.0, 2, 1);
    two.bss_id = 7;
    auto s2 = s.b().add_station("two", two);

    REQUIRE(s.n().run_until(SimTime::from_seconds(1.0)).has_value());
    WlanMac* m2 = s.mac_of(s2);
    REQUIRE(m2 != nullptr);
    REQUIRE(m2->msdus_delivered() > 0);
    CHECK(m2->last_indication().src_addr == 1);          // the station, not the access point
    CHECK(m2->last_indication().protocol_type == 2048);
}

// ---- 3. reassembly ---------------------------------------------------------------------------

TEST_CASE("a partial reassembly is never delivered as a whole MSDU",
          "[wireless][review][reassembly]") {
    // Two hidden senders fragmenting into a common receiver, with retry limits low enough that
    // an MSDU is sometimes abandoned part-way. The receiver then holds fragments that can never
    // be completed. MEASURED (fact 34): the reference throws such a buffer away - its
    // reassembly buffer is flushed on a timer derived from `Max Receive Lifetime`, and it
    // discards a defragmentation entry older than that attribute outright. This module read the
    // attribute and used it for nothing, and its continuation test was "the buffer is not
    // empty" with no regard for the fragment number, so the next unfragmented frame from that
    // source was appended to the stale buffer and the FIRST stale fragment was handed up as if
    // it were the whole MSDU.
    //
    // The probe is exact and needs no knowledge of which frames were lost: every delivered MSDU
    // is counted twice, once as the size its sender declared and once as the size of the body
    // actually handed up. They can only differ if a reassembly delivered the wrong packet.
    // A fragmenting sender and a jammer, hidden from each other by a range limit so neither
    // defers to the other, both heard by the receiver. The jammer's bursts land inside the
    // sender's fragment bursts; a sender that gives up after one failure then abandons the MSDU
    // part-way and the receiver is left holding fragments that can never be completed.
    Scenario s;
    PipelineDefaults d;
    d.max_range_m = 600.0;
    s.s().install_standard_pipeline(d);

    StationOptions sender = station(-500.0, 1, 3);
    sender.frag_threshold_octets = 256;   // 8184 bits -> four fragments
    sender.short_retry_limit = 1;         // one failure and the MSDU is abandoned
    sender.long_retry_limit = 1;
    sender.interarrival = "constant (0.011)";
    sender.start_time = 1.0;
    (void)s.b().add_station("sender", sender);

    StationOptions jammer = station(500.0, 2, kBroadcastAddr);
    jammer.packet_size = "constant (1024)";
    jammer.interarrival = "constant (0.0031)";  // not commensurate with the sender's burst
    jammer.start_time = 1.0007;
    (void)s.b().add_station("jammer", jammer);

    auto m = s.b().add_station("middle", silent(0.0, 3, 99));

    REQUIRE(s.n().run_until(SimTime::from_seconds(6.0)).has_value());
    CHECK(s.n().errors().empty());
    WlanMac* mm = s.mac_of(m);
    REQUIRE(mm != nullptr);
    // The scenario has to exercise the path at all, or the check below is vacuous.
    REQUIRE(mm->msdus_delivered() > 0);
    REQUIRE(mm->reassembly_discards() > 0);
    // The jammer's own broadcasts are delivered here too, so the total is a mix of 8184-bit and
    // 1024-bit MSDUs and its exact value is not the point. The point is that the two counters
    // agree: every body handed up was the size its sender said the MSDU was.
    CHECK(mm->body_bits_delivered() == mm->bits_delivered());
    CHECK(mm->bits_delivered() > 8184);
}

TEST_CASE("fragmentation and reassembly still round-trip exactly",
          "[wireless][review][reassembly]") {
    // The fix must not break the clean case: an undisturbed four-fragment MSDU still arrives
    // whole, and nothing is discarded.
    Scenario s;
    StationOptions a = station(0.0, 1, 2);
    a.frag_threshold_octets = 256;
    a.interarrival = "constant (0.01)";
    (void)s.b().add_station("a", a);
    auto b = s.b().add_station("b", silent(40.0, 2, 1));

    REQUIRE(s.n().run_until(SimTime::from_seconds(1.0)).has_value());
    WlanMac* mb = s.mac_of(b);
    REQUIRE(mb != nullptr);
    CHECK(mb->msdus_delivered() > 5);
    CHECK(mb->bits_delivered() == mb->msdus_delivered() * 8184);
    CHECK(mb->body_bits_delivered() == mb->bits_delivered());
    CHECK(mb->reassembly_discards() == 0);
}

// ---- 4. the thresholds -----------------------------------------------------------------------

TEST_CASE("a non-positive threshold that is not the sentinel is refused, not divided by",
          "[wireless][review][thresholds]") {
    // -1 is the measured sentinel for "None". 0 is not: it would make every MSDU exceed the
    // threshold, and the fragment count is `MSDU size / threshold`, so a zero fragmentation
    // threshold was an integer division by zero - a crash reachable from a scenario attribute.
    Scenario s;
    StationOptions a = station(0.0, 1, 2);
    a.frag_threshold_octets = 0;
    a.rts_threshold_octets = 0;
    auto an = s.b().add_station("a", a);
    auto b = s.b().add_station("b", silent(40.0, 2, 1));

    REQUIRE(s.n().run_until(SimTime::from_seconds(0.5)).has_value());
    // Both thresholds were refused out loud, once each, and treated as None.
    std::size_t complaints = 0;
    for (const auto& e : s.n().errors())
        if (e.message.find("must be positive or -1") != std::string::npos) ++complaints;
    CHECK(complaints == 2);
    // And the station still ran: unfragmented, unprotected frames got through.
    WlanMac* mb = s.mac_of(b);
    REQUIRE(mb != nullptr);
    CHECK(mb->msdus_delivered() > 0);
    CHECK(mb->body_bits_delivered() == mb->msdus_delivered() * 8184);
    WlanMac* ma = s.mac_of(an);
    REQUIRE(ma != nullptr);
    CHECK(ma->rts_sent() == 0);
    CHECK(ma->fragments_sent() == ma->frames_sent() - ma->acks_sent());
}

TEST_CASE("a zero-bit, a one-bit and a maximum-size MSDU each go out as one frame",
          "[wireless][review][thresholds]") {
    // The edges of the fragmentation arithmetic. A single-bit MSDU is under any threshold; the
    // 18432-bit maximum MSDU at a 2304-octet threshold is exactly the threshold, and `>` means
    // exactly the threshold is NOT fragmented.
    // "constant (0)" is in the list on purpose: a zero-bit MSDU is a legal thing for a traffic
    // source to produce, it must not fragment, and reassembly must not try to restore a size it
    // does not have.
    for (const char* size : {"constant (0)", "constant (1)", "constant (18432)"}) {
        Scenario s;
        StationOptions a = station(0.0, 1, 2);
        a.frag_threshold_octets = 2304;  // 18432 bits
        a.packet_size = size;
        a.interarrival = "constant (0.01)";
        auto an = s.b().add_station("a", a);
        StationOptions bo = silent(40.0, 2, 1);
        auto b = s.b().add_station("b", bo);

        REQUIRE(s.n().run_until(SimTime::from_seconds(0.5)).has_value());
        WlanMac* ma = s.mac_of(an);
        WlanMac* mb = s.mac_of(b);
        REQUIRE(ma != nullptr);
        REQUIRE(mb != nullptr);
        CHECK(ma->fragments_sent() > 0);
        // One fragment per MSDU: every data frame the station sent is a whole MSDU.
        CHECK(ma->frames_sent() == ma->fragments_sent() + ma->acks_sent());
        CHECK(mb->msdus_delivered() > 0);
        CHECK(mb->body_bits_delivered() == mb->bits_delivered());
        CHECK(s.n().errors().empty());
    }
}

// ---- 5. the reception-power threshold the ecc stage uses --------------------------------------

TEST_CASE("the ecc stage uses each receiver's own reception-power threshold",
          "[wireless][review][ecc]") {
    // MEASURED (fact 7): the reference copies each MAC's "Packet Reception-Power Threshold" into
    // its own receiver channel's state, so the ecc stage refuses a reception below it whatever
    // the bit errors say. `WlanBuilder` set the attribute the MAC reads for carrier sense and
    // left the pipeline's copy at 0 W, and `RadioRegistration::rx_power_threshold_w` was written
    // nowhere and read nowhere - so no scenario this builder makes had a reception threshold.
    //
    // The check does not need a distance sweep: two identical links differing only in the
    // receiver's declared threshold must behave differently, and a threshold above the transmit
    // power must stop everything.
    const auto delivered = [](double threshold_dbm) {
        Scenario s;
        StationOptions a = station(0.0, 1, 2);
        a.interarrival = "constant (0.01)";
        (void)s.b().add_station("a", a);
        StationOptions b = silent(50.0, 2, 1);
        b.rx_power_threshold_dbm = threshold_dbm;
        auto bn = s.b().add_station("b", b);
        REQUIRE(s.n().run_until(SimTime::from_seconds(0.5)).has_value());
        WlanMac* mb = s.mac_of(bn);
        REQUIRE(mb != nullptr);
        return mb->msdus_delivered();
    };
    // Friis at 5 mW, 50 m and a 2.412 GHz band centre: P = 0.005 * (lambda / 4 pi d)^2 with
    // lambda = c / f = 0.1242503... m, which is 1.9565...e-10 W, i.e. -67.08 dBm. So the shipped
    // -95 dBm threshold is well below it and the link works; a threshold above it must stop
    // every reception, whatever the bit errors say.
    const double lambda = netmodel::kSpeedOfLight / 2.412e9;
    const double at_50m = 0.005 * std::pow(lambda / (4.0 * 3.14159265358979323846 * 50.0), 2.0);
    CHECK(10.0 * std::log10(at_50m * 1000.0) == Approx(-67.085).margin(0.01));
    CHECK(delivered(-120.0) > 0);   // far below the received power: the link works
    CHECK(delivered(-95.0) > 0);    // the measured default, also below it
    CHECK(delivered(-60.0) == 0);   // above the received power: nothing is ever decoded
    CHECK(delivered(0.0) == 0);     // a 1 mW threshold, likewise
}

// ---- 6. the Accept field belongs to the ecc stage --------------------------------------------

TEST_CASE("Accept is the ecc stage's field and the association bit has its own",
          "[wireless][review][frames]") {
    // MEASURED (fact 32): the reference declares `Accept` in both WLAN formats and documents it
    // as the field the pipeline stage sets when a received frame is erroneous. Writing the
    // association bit into it, as this module did, means an association frame claims to be
    // undecodable and an erroneous frame claims to be an association.
    packet::FormatRegistry reg;
    register_formats(reg);
    const auto mac = reg.find(fmt_name::kWlanMac);
    const auto ctl = reg.find(fmt_name::kWlanControl);
    REQUIRE(mac != nullptr);
    REQUIRE(ctl != nullptr);
    CHECK(mac->index_of(fd::kAccept).has_value());
    CHECK(mac->index_of(fd::kAssociation).has_value());
    CHECK(mac->index_of(fd::kProtocolType).has_value());
    CHECK(ctl->index_of(cfd::kAccept).has_value());
    CHECK(fd::kAccept != fd::kAssociation);
    // All three are 0-bit simulation-only fields, as the reference's own `Tx Data Rate` and
    // `PHY Info` fields are, so none of them changes what a frame is charged.
    for (const auto& f : mac->fields())
        if (f.name == fd::kAccept || f.name == fd::kAssociation || f.name == fd::kProtocolType)
            CHECK(f.bits == 0);
}

// ---- the charged size is not reduced by the body ---------------------------------------------

TEST_CASE("a data frame is charged its whole air time, body included",
          "[wireless][review][frames]") {
    // `charge_air_time` used to take a `payload_bits` argument and subtract it from the charged
    // total, on the belief that the nested `Frame Body` was still counted on top. It is not: an
    // abstract size replaces this layer's WHOLE record size, and a Packet-kind field's
    // contribution to that record size is the nested packet. Every caller passed 0, so nothing
    // was wrong in practice - but the first caller to pass the body's size would have
    // undercharged every data frame by the size of its MSDU, and the comment told it to.
    packet::FormatRegistry reg;
    register_formats(reg);
    packet::PacketIdGenerator ids;
    const PhyParams ds = phy_params(PhyType::DsssLong, 11'000'000.0);

    packet::Packet body = packet::Packet::abstract(ids, SimTime{}, 8184);
    packet::Packet pk = packet::Packet::create(ids, SimTime{}, reg.find(fmt_name::kWlanMac));
    REQUIRE(pk.set_packet(fd::kFrameBody, body).has_value());
    // Without an abstract size the record's own fields plus the nested body are what counts, so
    // the body really is inside this layer's size already.
    CHECK(pk.size_bits() > 8184);

    charge_air_time(pk, ds, kDataHeaderBits + 8184, 11'000'000.0, 11'000'000.0, false);
    // 192 us preamble + 8408 bits at 11 Mbit/s = 956 363 636 ps, which at 11 Mbit/s is 10520
    // bits, and the frame's whole size must be exactly that.
    CHECK(air_time(ds, kDataHeaderBits + 8184, 11'000'000.0, false).ps() == 956'363'636);
    CHECK(pk.size_bits() == bits_for_air_time(SimTime::from_ps(956'363'636), 11'000'000.0));
    CHECK(pk.get_uint(fd::kAirBits).value() == pk.size_bits());
    // And the transmission delay the txdel stage will compute from it is the air time back
    // again, to the picosecond.
    CHECK(netmodel::stages::transmission_delay(pk.size_bits(), 11'000'000.0).ps() == 956'363'636);
}

// ---- the backoff statistic's semantics -------------------------------------------------------

TEST_CASE("the backoff statistic records every arming, not only a fresh draw",
          "[wireless][review][backoff]") {
    // MEASURED (fact 14, corrected): in the reference the statistic write sits outside the
    // branch that draws a new value, beside the timer, so a RESUMED backoff reports the slots
    // that are left. This module wrote it only on a fresh draw, which quietly turned the
    // statistic into a sample of the uniform distribution it is not.
    // Both stations saturated but neither answering the other: the first addresses nobody and
    // the second broadcasts, so no ACK is ever owed or awaited. That matters, because a station
    // that transmits a response throws its pending backoff away (see open item 16), and a
    // discarded backoff is never resumed.
    Scenario s;
    StationOptions a = station(0.0, 1, 99);  // address 99 does not exist
    a.interarrival = "constant (0.0005)";
    auto an = s.b().add_station("a", a);
    StationOptions b = station(40.0, 2, kBroadcastAddr);
    b.interarrival = "constant (0.0005)";
    (void)s.b().add_station("b", b);

    REQUIRE(s.n().run_until(SimTime::from_seconds(2.0)).has_value());
    WlanMac* ma = s.mac_of(an);
    REQUIRE(ma != nullptr);
    const auto samples = s.stat_values(an.mac, stat::kBackoffSlots);
    REQUIRE(ma->backoff_freezes() > 0);  // the scenario does freeze backoffs
    CHECK(ma->backoff_arms() > ma->drawn_backoffs().size());
    CHECK(samples.size() == ma->backoff_arms());
    for (const double v : samples) {
        CHECK(v == std::floor(v));
        CHECK(v >= 0.0);
        CHECK(v <= 1023.0);
    }
}

// ---- an orientation nobody validated ---------------------------------------------------------

TEST_CASE("an absurd antenna boresight does not hang the gain lookup",
          "[wireless][review][antenna]") {
    // `wrap_azimuth` folded an angle with a subtract-in-a-loop. Nothing validates an
    // `AntennaOrientation`, so a boresight of 1e300 would have run that loop about 1e298 times
    // and a NaN for ever. This is the cheapest possible proof that it terminates.
    AntennaOrientation o;
    o.boresight_azimuth_deg = 1e300;
    const AntennaPattern p = AntennaPattern::sector(6.0, 60.0, -20.0);
    const double g = antenna_gain_db(p, o, Position{0, 0, 0}, Position{10, 0, 0});
    CHECK(std::isfinite(g));
    o.boresight_azimuth_deg = std::nan("");
    CHECK(std::isfinite(antenna_gain_db(p, o, Position{0, 0, 0}, Position{10, 0, 0})));
}

// ---- a run of zero duration and a station with nothing to do ---------------------------------

TEST_CASE("a zero-length run and a lone station leave every statistic consistent",
          "[wireless][review][edges]") {
    SECTION("a run that ends before it starts") {
        Scenario s;
        auto a = s.b().add_station("a", station(0.0, 1, 2));
        REQUIRE(s.n().run_until(SimTime{}).has_value());
        CHECK(s.n().errors().empty());
        WlanMac* ma = s.mac_of(a);
        // Nothing ran, so there is no MAC process state to read and nothing was sent.
        if (ma != nullptr) {
            CHECK(ma->frames_sent() == 0);
            CHECK(ma->msdus_delivered() == 0);
        }
        CHECK(s.s().transmissions() == 0);
    }
    SECTION("a statistic nothing ever wrote") {
        Scenario s;
        // A station with no traffic at all: it registers every statistic it declares and writes
        // none of them. Reading one must give an empty series, not a crash and not a zero that
        // a validation run would mistake for a measurement.
        auto a = s.b().add_station("a", silent(0.0, 1, 2));
        REQUIRE(s.n().run_until(SimTime::from_seconds(0.5)).has_value());
        CHECK(s.n().errors().empty());
        CHECK(s.stat_count(a.mac, stat::kMediaAccessDelay) == 0);
        CHECK(s.stat_values(a.mac, stat::kMediaAccessDelay).empty());
        CHECK(s.stat_count(a.mac, stat::kRetransmissionAttempts) == 0);
        CHECK(s.stat_count(a.mac, "a statistic by no name at all") == 0);
        CHECK(s.stat_values(a.mac, "a statistic by no name at all").empty());
    }
    SECTION("a single station with nobody to hear it") {
        Scenario s;
        auto a = s.b().add_station("a", station(0.0, 1, 2));
        REQUIRE(s.n().run_until(SimTime::from_seconds(0.5)).has_value());
        CHECK(s.n().errors().empty());
        WlanMac* ma = s.mac_of(a);
        REQUIRE(ma != nullptr);
        // It transmits, it is heard by its own receiver (the measured receiver-group default
        // considers same-node receivers), that reception is Noise so it is destroyed rather than
        // handed up, no ACK ever comes, and the MSDU is dropped after the short retry limit.
        CHECK(ma->frames_sent() > 0);
        CHECK(ma->msdus_delivered() == 0);
        CHECK(ma->dropped_retry() > 0);
        CHECK(ma->bad_frames() == 0);  // a self-reception is Noise, not an erroneous frame
        CHECK(s.s().receptions_begun() > 0);
    }
}
