// Usage parameter control: the GCRA's conformance decisions and the schemes built on it, with
// the cell that first breaks the contract named explicitly.
//
// Every expected sequence below was worked out by hand from the algorithm in gcra.hpp and then
// confirmed against an independent double-precision trace of the same recurrence, because the
// decisions near the limit depend on exactly how the arithmetic rounds.
#include <algorithm>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "netlab/atm/gcra.hpp"

using namespace netlab;
using namespace netlab::atm;
using Catch::Matchers::WithinRel;

namespace {

TrafficDescriptor cbr(double pcr, double cdvt) {
    TrafficDescriptor t;
    t.pcr = pcr;
    t.pcr0 = pcr;
    t.cdvt = cdvt;
    return t;
}

UpcPolicy discard_on_peak() {
    UpcPolicy p;
    p.scheme = UpcScheme::Cbr;
    p.config = UpcConfig::AllOn;
    p.bucket1 = UpcAction::Discard;
    return p;
}

UpcPolicy vbr1_discard_then_tag() {
    UpcPolicy p;
    p.scheme = UpcScheme::Vbr1;
    p.config = UpcConfig::AllOn;
    p.bucket1 = UpcAction::Discard;
    p.bucket2 = UpcAction::Tag;
    return p;
}

char code(UpcStatus s) {
    switch (s) {
        case UpcStatus::Accepted: return 'A';
        case UpcStatus::Tagged: return 'T';
        case UpcStatus::Discarded: return 'D';
    }
    return '?';
}

}  // namespace

TEST_CASE("a paced source inside its contract is never touched") {
    // PCR 1000 cells/s with a tolerance of one whole emission interval, so a source clocking a
    // cell every millisecond has a whole interval of slack and sails through.
    Policer pol(cbr(1000.0, 0.001), discard_on_peak(), SimTime{});
    REQUIRE(pol.enabled());
    CHECK(pol.pcr_bucket().increment() == 1.0 / 1000.0);
    CHECK(pol.pcr_bucket().limit() == 0.001);
    for (int i = 1; i <= 200; ++i) {
        CHECK(pol.assess(SimTime::from_ms(i), Clp::High) == UpcStatus::Accepted);
    }
}

TEST_CASE("a burst eats exactly as much tolerance as the tolerance allows") {
    // CDVT = 2.5 emission intervals. A burst arriving at one instant fills the bucket by one
    // interval per cell: 0, 1 ms, 2 ms of backlog are all inside 2.5 ms, 3 ms is not.
    Policer pol(cbr(1000.0, 0.0025), discard_on_peak(), SimTime{});
    const SimTime t = SimTime::from_ms(1);
    CHECK(pol.assess(t, Clp::High) == UpcStatus::Accepted);   // X_1 = -1 ms  -> X = 1 ms
    CHECK(pol.assess(t, Clp::High) == UpcStatus::Accepted);   // X_1 =  1 ms  -> X = 2 ms
    CHECK(pol.assess(t, Clp::High) == UpcStatus::Accepted);   // X_1 =  2 ms  -> X = 3 ms
    CHECK(pol.assess(t, Clp::High) == UpcStatus::Discarded);  // X_1 =  3 ms  > 2.5 ms
    CHECK(pol.assess(t, Clp::High) == UpcStatus::Discarded);
    // A rejected cell leaves the bucket where it was, which is why the rejection repeats.
    CHECK_THAT(pol.pcr_bucket().x(), WithinRel(0.003, 1e-9));
}

TEST_CASE("a source over its peak rate loses cells, and the first loss is identified") {
    // PCR 1000 cells/s, one interval of tolerance, source at 2000 cells/s from t = 0.5 ms.
    Policer pol(cbr(1000.0, 0.001), discard_on_peak(), SimTime{});
    std::string trace;
    for (int i = 1; i <= 12; ++i) trace += code(pol.assess(SimTime::from_us(500 * i), Clp::High));
    // The bucket has one interval of slack, so the first two cells get through and from then on
    // a cell is accepted only every other arrival: the long-run accepted rate is the contract
    // rate, which is the whole point of the algorithm.
    CHECK(trace == "AADADADADADA");
    // 7 of 12 cells survived; the offered rate was twice the contract.
    CHECK(std::count(trace.begin(), trace.end(), 'A') == 7);
}

TEST_CASE("burst tolerance follows the ATM Forum formula and the reference's choice of limit") {
    TrafficDescriptor t;
    t.pcr = 1000.0;
    t.pcr0 = 1000.0;
    t.scr = 100.0;
    t.scr0 = 100.0;
    t.mbs = 10;
    t.mbs0 = 10;
    t.cdvt = 0.001;

    SECTION("the reference's SCR limit is the burst tolerance alone") {
        Policer pol(t, vbr1_discard_then_tag(), SimTime{});
        // BT = (10 - 1) * (1/100 - 1/1000) = 9 * 0.009 = 0.081 s
        CHECK_THAT(pol.burst_tolerance(), WithinRel(0.081, 1e-9));
        CHECK_THAT(pol.scr_bucket().limit(), WithinRel(0.081, 1e-9));
        CHECK_THAT(pol.scr_bucket().increment(), WithinRel(0.01, 1e-12));
    }
    SECTION("TM 4.0's SCR limit adds the CDV tolerance") {
        Policer pol(t, vbr1_discard_then_tag(), SimTime{}, true);
        CHECK_THAT(pol.scr_bucket().limit(), WithinRel(0.082, 1e-9));
    }
    SECTION("a contract with SCR above PCR cannot have a negative tolerance") {
        TrafficDescriptor bad = t;
        bad.scr = 2000.0;
        bad.scr0 = 2000.0;
        Policer pol(bad, vbr1_discard_then_tag(), SimTime{});
        CHECK(pol.burst_tolerance() == 0.0);
    }
}

TEST_CASE("VBR1 tags the cell that breaks the sustainable rate") {
    TrafficDescriptor t;
    t.pcr = 1000.0;
    t.pcr0 = 1000.0;
    t.scr = 100.0;
    t.scr0 = 100.0;
    t.mbs = 5;
    t.mbs0 = 5;
    t.cdvt = 0.05;  // generous, so the peak bucket plays no part in this burst
    Policer pol(t, vbr1_discard_then_tag(), SimTime{});
    // BT = 4 * (0.01 - 0.001) = 0.036 s; the SCR bucket gains 10 ms per cell of an instant
    // burst, so the backlog runs 0, 10, 20, 30, 40 ms and the fifth cell is the first over.
    CHECK_THAT(pol.scr_bucket().limit(), WithinRel(0.036, 1e-9));

    std::string trace;
    const SimTime t0 = SimTime::from_ms(1);
    for (int i = 0; i < 10; ++i) trace += code(pol.assess(t0, Clp::High));
    CHECK(trace == "AAAATTTTTT");
}

TEST_CASE("VBR1 discards the cell that breaks the peak rate instead of tagging it") {
    TrafficDescriptor t;
    t.pcr = 1000.0;
    t.pcr0 = 1000.0;
    t.scr = 100.0;
    t.scr0 = 100.0;
    t.mbs = 5;
    t.mbs0 = 5;
    t.cdvt = 0.0005;  // half an emission interval
    Policer pol(t, vbr1_discard_then_tag(), SimTime{});
    CHECK(pol.assess(SimTime::from_ms(1), Clp::High) == UpcStatus::Accepted);
    // 100 us later, far inside the 1 ms peak interval: the peak bucket decides, and its action
    // is Discard, so the second bucket is never consulted.
    CHECK(pol.assess(SimTime::from_us(1100), Clp::High) == UpcStatus::Discarded);
    // Well clear of the peak interval again: accepted, and only the SCR bucket has moved on.
    CHECK(pol.assess(SimTime::from_ms(3), Clp::High) == UpcStatus::Accepted);
}

TEST_CASE("the strict comparison against the limit is the reference's, not the standard's") {
    // A source paced at exactly the peak rate with ZERO tolerance puts X_1 exactly on the limit
    // at every cell. The reference's strict test rejects those cells; TM 4.0's non-strict test
    // accepts them. Both behaviours are available and this is the test that pins the difference.
    SECTION("the reference's strict form rejects every second cell") {
        Policer pol(cbr(1000.0, 0.0), discard_on_peak(), SimTime{});
        std::string trace;
        for (int i = 1; i <= 8; ++i) trace += code(pol.assess(SimTime::from_ms(i), Clp::High));
        CHECK(trace == "ADADADAD");
    }
    SECTION("the standard's form accepts them all") {
        Policer pol(cbr(1000.0, 0.0), discard_on_peak(), SimTime{}, false, true);
        std::string trace;
        for (int i = 1; i <= 8; ++i) trace += code(pol.assess(SimTime::from_ms(i), Clp::High));
        CHECK(trace == "AAAAAAAA");
    }
    SECTION("a cell arriving at the very instant the bucket was armed is rejected with no tolerance") {
        // X starts at 0 and the last conformance time at the arming instant, so a cell at that
        // instant has X_1 = 0, which the strict test rejects. Every later cell is fine.
        Policer pol(cbr(1000.0, 0.0), discard_on_peak(), SimTime{});
        CHECK(pol.assess(SimTime{}, Clp::High) == UpcStatus::Discarded);
        CHECK(pol.assess(SimTime::from_ms(5), Clp::High) == UpcStatus::Accepted);
    }
}

TEST_CASE("a tagged cell counts against the aggregate contract but not against the CLP=0 one") {
    // VBR2: the peak bucket sees every cell, the sustainable bucket only CLP=0 cells.
    TrafficDescriptor t;
    t.pcr = 1000.0;
    t.pcr0 = 1000.0;
    t.scr = 100.0;
    t.scr0 = 100.0;
    t.mbs = 2;
    t.mbs0 = 2;
    t.cdvt = 0.001;
    UpcPolicy p = vbr1_discard_then_tag();
    p.scheme = UpcScheme::Vbr2;
    Policer pol(t, p, SimTime{});

    // Ten CLP=1 cells at the peak rate: only the peak bucket applies to them.
    for (int i = 1; i <= 10; ++i) CHECK(pol.assess(SimTime::from_ms(i), Clp::Low) == UpcStatus::Accepted);
    // The CLP=0 bucket never moved, so a CLP=0 cell still conforms to the sustainable rate.
    CHECK(pol.assess(SimTime::from_ms(11), Clp::High) == UpcStatus::Accepted);
    CHECK(pol.scr0_bucket().x() > 0.0);
}

TEST_CASE("a CLP=0 cell drives the aggregate bucket from its own auxiliary variable") {
    // How the reference advances the two buckets of a CLP=0 cell is not "test each, commit each":
    // it takes the conformance decision from the CLP=0 bucket alone and then writes
    // `max(X_1, 0) + Increment` and `LCT = t` into BOTH buckets with that one X_1. So an
    // aggregate bucket that would itself have called the cell non-conforming is still advanced,
    // and its last-conformance time still moves.
    //
    // CBR0 makes the difference observable, because its second bucket is the PCR bucket and a
    // CLP=1 cell is tested against the aggregate side of it. PCR0 is ten times the PCR here, so
    // the two buckets fill at different speeds and cannot stay in step by accident.
    TrafficDescriptor t;
    t.pcr = 100.0;    // aggregate increment 10 ms
    t.pcr0 = 1000.0;  // CLP=0 increment 1 ms
    t.cdvt = 0.0051;  // the limit of both PCR buckets
    UpcPolicy p;
    p.scheme = UpcScheme::Cbr0;
    p.config = UpcConfig::AllOn;
    p.bucket1 = UpcAction::None;  // no SCR in this contract, so bucket 1 never fires
    p.bucket2 = UpcAction::Discard;
    Policer pol(t, p, SimTime{});

    // Five CLP=0 cells one millisecond apart. Each one conforms on the CLP=0 bucket (X_1 = 0,
    // which is under the 5.1 ms limit) and so pushes the aggregate bucket to 10 ms with its
    // last-conformance time at the cell.
    for (int i = 1; i <= 5; ++i) {
        INFO("CLP=0 cell " << i);
        CHECK(pol.assess(SimTime::from_ms(i), Clp::High) == UpcStatus::Accepted);
    }
    CHECK_THAT(pol.pcr_bucket().x(), WithinRel(0.01, 1e-12));

    // The aggregate bucket was last advanced at 5 ms, so one millisecond later it still holds
    // 9 ms, which is over the limit: this cell is not conforming. Advancing the aggregate only
    // when it conforms on its own would have left its clock at 1 ms, the bucket at 5 ms, and
    // this cell accepted.
    CHECK(pol.assess(SimTime::from_ms(6), Clp::Low) == UpcStatus::Discarded);
}

TEST_CASE("UBR is not policed and the policy is switched off entirely") {
    const UpcPolicy ubr = UpcPolicy::for_category(ServiceCategory::Ubr);
    CHECK(ubr.scheme == UpcScheme::Ubr2);
    TrafficDescriptor t;
    t.pcr = 1.0;  // an absurdly small contract: it must still never fire
    Policer pol(t, ubr, SimTime{});
    CHECK_FALSE(pol.enabled());
    for (int i = 0; i < 100; ++i) CHECK(pol.assess(SimTime::from_us(i), Clp::High) == UpcStatus::Accepted);
}

TEST_CASE("the policing configuration switch turns the policer off") {
    UpcPolicy p = discard_on_peak();

    p.config = UpcConfig::AllOff;
    CHECK_FALSE(Policer(cbr(1000.0, 0.0), p, SimTime{}).enabled());
    // Signalled connections only: this module has none, so it never fires.
    p.config = UpcConfig::SvcOn;
    CHECK_FALSE(Policer(cbr(1000.0, 0.0), p, SimTime{}).enabled());
    // Every PVC, which is every connection here.
    p.config = UpcConfig::SvcOff;
    CHECK(Policer(cbr(1000.0, 0.0), p, SimTime{}).enabled());
    p.config = UpcConfig::AllOn;
    CHECK(Policer(cbr(1000.0, 0.0), p, SimTime{}).enabled());
    p.config = UpcConfig::Default;
    CHECK(Policer(cbr(1000.0, 0.0), p, SimTime{}).enabled());
}

TEST_CASE("a contract with no rate for a bucket leaves that bucket out") {
    TrafficDescriptor t;  // every rate zero
    Policer pol(t, discard_on_peak(), SimTime{});
    CHECK_FALSE(pol.pcr_bucket().active());
    // An inactive bucket conforms unconditionally: there is no rate in the contract to break.
    for (int i = 0; i < 20; ++i) CHECK(pol.assess(SimTime{}, Clp::High) == UpcStatus::Accepted);
}

TEST_CASE("the per-category default policies are the ones the categories imply") {
    CHECK(UpcPolicy::for_category(ServiceCategory::Cbr).scheme == UpcScheme::Cbr);
    CHECK(UpcPolicy::for_category(ServiceCategory::Cbr).bucket1 == UpcAction::Discard);
    // Both VBRs share one policy, which is what the reference's four UPC parameter sets force:
    // it keeps one set for CBR, one for VBR, one for ABR and one for UBR.
    CHECK(UpcPolicy::for_category(ServiceCategory::RtVbr).scheme == UpcScheme::Vbr1);
    CHECK(UpcPolicy::for_category(ServiceCategory::NrtVbr).scheme == UpcScheme::Vbr1);
    CHECK(UpcPolicy::for_category(ServiceCategory::RtVbr).bucket2 == UpcAction::Tag);
    CHECK(UpcPolicy::for_category(ServiceCategory::Abr).scheme == UpcScheme::Abr);
    CHECK(UpcPolicy::for_category(ServiceCategory::Abr).bucket1 == UpcAction::None);
}
