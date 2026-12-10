// FEC names, traffic trunks and the EXP/PHB maps (spec-mpls.md sections 5 and 21.2).
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "netlab/mpls/exp_phb.hpp"
#include "netlab/mpls/fec.hpp"

using namespace netlab;
using namespace netlab::mpls;

namespace {
AddressRange range(std::uint8_t a, std::uint8_t b, std::uint8_t c, std::uint8_t d) {
    return AddressRange{netaddr::Ipv4Address{a, b, c, d}, 32};
}
}  // namespace

// Acceptance test 4.
TEST_CASE("acceptance 4: the FEC name is the seven-tuple with the addresses as unsigned decimals") {
    const std::string name = fec_compute(-1, 6, range(10, 0, 0, 1), range(10, 0, 1, 1), -1, 80, 2);
    CHECK(name == "-1#6#167772161#167772417#-1#80#2");
}

// Acceptance test 5.
TEST_CASE("acceptance 5: a null address range formats as the literal 0") {
    const std::string name = fec_compute(-1, 6, std::nullopt, std::nullopt, -1, 80, 2);
    CHECK(name == "-1#6#0#0#-1#80#2");
}

TEST_CASE("fec_info_create derives the name once and stores it as the key") {
    const FecInfo f = fec_info_create(0, 17, range(192, 168, 1, 1), range(192, 168, 2, 1), 1234, 53, 0);
    CHECK(f.fec_name == "0#17#3232235777#3232236033#1234#53#0");
    CHECK(fec_compute(f) == f.fec_name);
}

TEST_CASE("only the base address of a configured range reaches the name") {
    AddressRange wide{netaddr::Ipv4Address{10, 1, 0, 0}, 16};
    AddressRange exact{netaddr::Ipv4Address{10, 1, 0, 0}, 32};
    CHECK(fec_compute(-1, -1, wide, std::nullopt, -1, -1, -1) ==
          fec_compute(-1, -1, exact, std::nullopt, -1, -1, -1));
}

TEST_CASE("topology LDP names a FEC after the route destination") {
    CHECK(fec_from_ip_dest(netaddr::Ipv4Address{10, 0, 5, 0}) == "10.0.5.0");
    // The two producers live in one FTN, so their key spaces must not collide.
    CHECK(fec_from_ip_dest(netaddr::Ipv4Address{10, 0, 5, 0}) !=
          fec_compute(-1, -1, std::nullopt, std::nullopt, -1, -1, -1));
}

TEST_CASE("the traffic-trunk defaults are the model's") {
    CHECK(MplsC_Default_Traffic_Class == 184);
    CHECK(MplsC_Default_MBR == 32000.0);
    CHECK(MplsC_Default_ABR == 32000.0);
    CHECK(MplsC_Default_MBS == 32000.0);
    const TrafficTrunk t;
    CHECK(t.traffic_class == 184);
    CHECK(t.profile.avg_bit_rate == 32000.0);
    CHECK(t.policy.action == TcAction::MplsC_TC_Action_Transmit);
    CHECK(t.policy.remark_value == MplsC_Default_Remark_Value);
}

TEST_CASE("the dual token bucket needs room in both buckets") {
    // Committed 1000 bit/s with a 2000-bit burst, peak 10000 bit/s with a 3000-bit burst.
    TrafficTrunk t = traffic_trunk_info_create("t", 46, 10000.0, 1000.0, 2000.0,
                                               TcAction::MplsC_TC_Action_Discard);
    t.profile.peak_burst_size = 3000.0;
    TrunkInstance inst = traffic_trunk_activate(t, SimTime{});
    CHECK(inst.bucket_size == 2000.0);
    CHECK(inst.peak_bucket_size == 3000.0);

    // 1500 bits fit in both.
    CHECK(traffic_conformance_check(inst, 1500, SimTime{}) == TcAction::MplsC_TC_Action_Transmit);
    CHECK(inst.bucket_size == 500.0);
    CHECK(inst.peak_bucket_size == 1500.0);

    // The next 1500 bits fit the peak bucket but not the committed one: the verdict is the
    // conjunction, so the packet is non-conforming and consumes nothing from either bucket.
    CHECK(traffic_conformance_check(inst, 1500, SimTime{}) == TcAction::MplsC_TC_Action_Discard);
    CHECK(inst.bucket_size == 500.0);
    CHECK(inst.peak_bucket_size == 1500.0);
}

TEST_CASE("last_update_time advances on every packet, last_packet_time only on a conforming one") {
    TrafficTrunk t = traffic_trunk_info_create("t", 46, 10000.0, 1000.0, 2000.0,
                                               TcAction::MplsC_TC_Action_Discard);
    t.profile.peak_burst_size = 3000.0;
    TrunkInstance inst = traffic_trunk_activate(t, SimTime{});
    REQUIRE(traffic_conformance_check(inst, 2000, SimTime::from_seconds(1.0)) ==
            TcAction::MplsC_TC_Action_Transmit);
    CHECK(inst.last_packet_time == SimTime::from_seconds(1.0));
    CHECK(inst.last_update_time == SimTime::from_seconds(1.0));
    REQUIRE(traffic_conformance_check(inst, 2000, SimTime::from_seconds(1.5)) ==
            TcAction::MplsC_TC_Action_Discard);
    CHECK(inst.last_update_time == SimTime::from_seconds(1.5));
    CHECK(inst.last_packet_time == SimTime::from_seconds(1.0));  // unchanged
}

TEST_CASE("the committed bucket fills at the average rate and is capped by the burst size") {
    TrafficTrunk t = traffic_trunk_info_create("t", 46, 10000.0, 1000.0, 2000.0,
                                               TcAction::MplsC_TC_Action_Transmit);
    t.profile.peak_burst_size = 100000.0;
    TrunkInstance inst = traffic_trunk_activate(t, SimTime{});
    REQUIRE(traffic_conformance_check(inst, 2000, SimTime{}) == TcAction::MplsC_TC_Action_Transmit);
    CHECK(inst.bucket_size == 0.0);
    // After one second the committed bucket holds 1000 bits.
    REQUIRE(traffic_conformance_check(inst, 1000, SimTime::from_seconds(1.0)) ==
            TcAction::MplsC_TC_Action_Transmit);
    CHECK(inst.bucket_size == 0.0);
    // After ten seconds it is capped at the burst size, not 10000 bits.
    REQUIRE(traffic_conformance_check(inst, 1, SimTime::from_seconds(11.0)) ==
            TcAction::MplsC_TC_Action_Transmit);
    CHECK(inst.bucket_size == 1999.0);
}

TEST_CASE("a remark only applies to Transmit_Remarked with a non-sentinel value") {
    TrafficTrunk t = traffic_trunk_info_create("t", 46, 10.0, 10.0, 10.0,
                                               TcAction::MplsC_TC_Action_Transmit_Remarked, 7);
    TrunkInstance inst = traffic_trunk_activate(t, SimTime{});
    CHECK(traffic_conformance_check(inst, 1000, SimTime{}) == TcAction::MplsC_TC_Action_Transmit_Remarked);
    CHECK(inst.pkt_traffic_class == 7);

    TrafficTrunk d = traffic_trunk_info_create("d", 46, 10.0, 10.0, 10.0,
                                               TcAction::MplsC_TC_Action_Transmit_Remarked,
                                               MplsC_Default_Remark_Value);
    TrunkInstance di = traffic_trunk_activate(d, SimTime{});
    CHECK(traffic_conformance_check(di, 1000, SimTime{}) == TcAction::MplsC_TC_Action_Transmit_Remarked);
    CHECK(di.pkt_traffic_class == 46);  // the trunk's own class, and the action is still returned

    TrafficTrunk s = traffic_trunk_info_create("s", 46, 10.0, 10.0, 10.0, TcAction::MplsC_TC_Action_Shape, 7);
    TrunkInstance si = traffic_trunk_activate(s, SimTime{});
    CHECK(traffic_conformance_check(si, 1000, SimTime{}) == TcAction::MplsC_TC_Action_Shape);
    CHECK(si.pkt_traffic_class == 46);  // the remark value is ignored for every other action
}

TEST_CASE("the standard EXP/PHB map is a scheduling class with drop precedence 0") {
    for (std::int32_t exp = 0; exp < 8; ++exp) {
        const std::int32_t phb = std_phb_from_exp_table_get(exp);
        CHECK(phb_to_psc_convert(phb) == exp);
        CHECK(phb_to_drop_precedence_convert(phb) == 0);
        CHECK(std_exp_from_phb_get(phb) == exp);
    }
}

TEST_CASE("an empty configured map falls back on the standard tables") {
    const ExpPhbMap m;
    CHECK(m.standard());
    CHECK(m.phb_from_exp(5) == std_phb_from_exp_table_get(5));
    CHECK(m.exp_from_phb(std_phb_from_exp_table_get(5)) == 5);
}

TEST_CASE("a configured map wins over the standard table for the rows it holds") {
    const ExpPhbMap m{{{phb_from_psc_and_drop_class(4, 1), 6}, {phb_from_psc_and_drop_class(2, 0), 1}}};
    CHECK_FALSE(m.standard());
    CHECK(m.exp_from_phb(phb_from_psc_and_drop_class(4, 1)) == 6);
    CHECK(m.phb_from_exp(6) == phb_from_psc_and_drop_class(4, 1));
    CHECK(m.exp_from_phb(phb_from_psc_and_drop_class(2, 0)) == 1);
    // A PHB a CONFIGURED map does not hold answers EXP 0: the map is the whole of the node's
    // promise, so no value is derived from the standard projection behind its back, or the next
    // hop would recover a class the map never promised (spec 21.2).
    CHECK(m.exp_from_phb(phb_from_psc_and_drop_class(7, 0)) == 0);
    // Likewise an EXP value the map does not hold.
    CHECK(m.phb_from_exp(3) == 0);
    // Anything outside the three-bit EXP range is AF11, decided before the map is consulted.
    CHECK(m.phb_from_exp(8) == kPhbAf11);
    CHECK(ExpPhbMap{}.phb_from_exp(8) == kPhbAf11);
    // An empty map IS "standard mappings", so it still answers from the standard tables.
    CHECK(ExpPhbMap{}.exp_from_phb(phb_from_psc_and_drop_class(7, 0)) == 7);
}
