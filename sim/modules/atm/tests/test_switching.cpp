// Switching: VPI/VCI translation along a multi-hop PVC, VP- versus VC-level switching, what
// happens to a cell whose VC the switch does not know, and policing at the switch.
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "atmfix.hpp"
#include "netlab/atm/switch.hpp"

using namespace netlab;
using namespace netlab::atm;
using netlab::atm::test::Fixture;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace {

struct SwFix : Fixture {
    packet::Packet cell(std::uint32_t vpi, std::uint32_t vci, std::uint32_t pt = kPtUserData,
                        Clp clp = Clp::High) {
        CellHeader h;
        h.vpi = vpi;
        h.vci = vci;
        h.pt = pt;
        h.clp = clp;
        return make_cell(ids, now, cell_fmt(), h, {});
    }

    // A three-port switch with roomy buffers and no discard thresholds in the way.
    static SwitchPortConfig port(const std::string& name) {
        SwitchPortConfig c;
        c.name = name;
        c.rate_bps = kCellBits * 1000.0;  // exactly 1000 cells/s, so the arithmetic is readable
        c.queues.capacity_cells = 1000;
        c.queues.thresholds.clp0_epd = 1.1;
        c.queues.thresholds.clp1_epd = 1.1;
        c.queues.thresholds.clp0_ppd = 1.1;
        c.queues.thresholds.clp1_ppd = 1.1;
        c.queues.thresholds.efci = 1.0;
        return c;
    }
};

ConnEntry vc_entry(std::int32_t ref, PortId in_p, std::uint32_t in_vpi, std::uint32_t in_vci, PortId out_p,
                   std::uint32_t out_vpi, std::uint32_t out_vci, ServiceCategory cat = ServiceCategory::Ubr) {
    ConnEntry e;
    e.conn_ref = ref;
    e.in_port = in_p;
    e.in_vpi = in_vpi;
    e.in_vci = in_vci;
    e.out_port = out_p;
    e.out_vpi = out_vpi;
    e.out_vci = out_vci;
    e.category = cat;
    e.policy = UpcPolicy::for_category(cat);
    return e;
}

}  // namespace

TEST_CASE("VC-level switching rewrites both VPI and VCI and records where the cell came from") {
    SwFix f;
    AtmSwitch sw;
    const PortId p0 = sw.add_port(SwFix::port("P0"));
    const PortId p1 = sw.add_port(SwFix::port("P1"));
    REQUIRE(sw.add_connection(vc_entry(1, p0, 2, 100, p1, 7, 200), SimTime{}));

    auto r = sw.arrive(p0, f.cell(2, 100), SimTime{});
    REQUIRE(r.action == CellAction::Queued);
    CHECK(r.out_port == p1);
    auto pk = sw.dequeue(p1, SimTime{});
    REQUIRE(pk.has_value());
    auto h = read_cell(*pk);
    REQUIRE(h.has_value());
    CHECK(h->vpi == 7);
    CHECK(h->vci == 200);
    CHECK(h->input_port == p0);
    CHECK(h->input_vpi == 2);
    CHECK(h->input_vci == 100);
    CHECK(h->port == p1);
}

TEST_CASE("VP-level switching rewrites only the VPI and passes every VCI inside the path") {
    SwFix f;
    AtmSwitch sw;
    const PortId p0 = sw.add_port(SwFix::port("P0"));
    const PortId p1 = sw.add_port(SwFix::port("P1"));
    ConnEntry e = vc_entry(1, p0, 3, 0, p1, 9, 0);
    e.vp_switched = true;
    REQUIRE(sw.add_connection(e, SimTime{}));

    for (std::uint32_t vci : {32u, 77u, 1000u, 65535u}) {
        auto r = sw.arrive(p0, f.cell(3, vci), SimTime{});
        REQUIRE(r.action == CellAction::Queued);
        auto pk = sw.dequeue(p1, SimTime{});
        REQUIRE(pk.has_value());
        auto h = read_cell(*pk);
        CHECK(h->vpi == 9);
        CHECK(h->vci == vci);  // untouched
    }
}

TEST_CASE("a VC entry wins over the VP entry on the same port and VPI") {
    SwFix f;
    AtmSwitch sw;
    const PortId p0 = sw.add_port(SwFix::port("P0"));
    const PortId p1 = sw.add_port(SwFix::port("P1"));
    const PortId p2 = sw.add_port(SwFix::port("P2"));
    ConnEntry vp = vc_entry(1, p0, 4, 0, p1, 11, 0);
    vp.vp_switched = true;
    REQUIRE(sw.add_connection(vp, SimTime{}));
    // One channel of that path is pulled out and sent elsewhere.
    REQUIRE(sw.add_connection(vc_entry(2, p0, 4, 50, p2, 12, 60), SimTime{}));

    CHECK(sw.arrive(p0, f.cell(4, 50), SimTime{}).out_port == p2);
    CHECK(sw.arrive(p0, f.cell(4, 51), SimTime{}).out_port == p1);
}

TEST_CASE("a multi-hop PVC carries a cell through three switches, translating at every hop") {
    SwFix f;
    // Three switches in a line. The PVC is 1/100 on the first hop, 5/500 on the second,
    // 9/900 on the third, and it terminates on the last switch's port 1.
    AtmSwitch a, b, c;
    const PortId a0 = a.add_port(SwFix::port("A0")), a1 = a.add_port(SwFix::port("A1"));
    const PortId b0 = b.add_port(SwFix::port("B0")), b1 = b.add_port(SwFix::port("B1"));
    const PortId c0 = c.add_port(SwFix::port("C0")), c1 = c.add_port(SwFix::port("C1"));
    REQUIRE(a.add_connection(vc_entry(1, a0, 1, 100, a1, 5, 500), SimTime{}));
    REQUIRE(b.add_connection(vc_entry(1, b0, 5, 500, b1, 9, 900), SimTime{}));
    REQUIRE(c.add_connection(vc_entry(1, c0, 9, 900, c1, 3, 300), SimTime{}));

    packet::Packet cell = f.cell(1, 100);
    const packet::PacketId id = cell.id();

    REQUIRE(a.arrive(a0, std::move(cell), SimTime{}).action == CellAction::Queued);
    auto h1 = a.dequeue(a1, SimTime{});
    REQUIRE(h1.has_value());
    CHECK(read_cell(*h1)->vpi == 5);
    CHECK(read_cell(*h1)->vci == 500);

    REQUIRE(b.arrive(b0, std::move(*h1), SimTime{}).action == CellAction::Queued);
    auto h2 = b.dequeue(b1, SimTime{});
    REQUIRE(h2.has_value());
    CHECK(read_cell(*h2)->vpi == 9);
    CHECK(read_cell(*h2)->vci == 900);

    REQUIRE(c.arrive(c0, std::move(*h2), SimTime{}).action == CellAction::Queued);
    auto h3 = c.dequeue(c1, SimTime{});
    REQUIRE(h3.has_value());
    CHECK(read_cell(*h3)->vpi == 3);
    CHECK(read_cell(*h3)->vci == 300);
    // It is the same cell all the way: switching never re-creates it.
    CHECK(h3->id() == id);
    CHECK(h3->size_bits() == kCellBits);

    // Every hop counted one cell in and one out.
    for (const AtmSwitch* s : {&a, &b, &c}) {
        CHECK(s->counters(0).cells_rcvd == 1);
        CHECK(s->counters(0).bits_rcvd == kCellBits);
        CHECK(s->counters(1).cells_sent == 1);
        CHECK(s->counters(1).bits_sent == kCellBits);
        CHECK(s->counters(0).cells_dropped == 0);
    }
}

TEST_CASE("a cell on a VC the switch does not know is destroyed and charged to no class") {
    SwFix f;
    AtmSwitch sw;
    const PortId p0 = sw.add_port(SwFix::port("P0"));
    const PortId p1 = sw.add_port(SwFix::port("P1"));
    REQUIRE(sw.add_connection(vc_entry(1, p0, 2, 100, p1, 7, 200, ServiceCategory::Cbr), SimTime{}));

    auto r = sw.arrive(p0, f.cell(2, 101), SimTime{});  // right VPI, wrong VCI
    CHECK(r.action == CellAction::DroppedUnknownVc);
    CHECK(r.conn_ref == -1);
    CHECK(sw.counters(p0).unknown_vc == 1);
    CHECK(sw.counters(p0).cells_dropped == 1);
    // This is the behaviour that is easy to get wrong: the loss is NOT attributed to any
    // service class, because the switch cannot know which class the cell would have belonged to.
    for (std::size_t i = 0; i < kServiceCategoryCount; ++i) {
        CHECK(sw.clr().discarded_count(static_cast<ServiceCategory>(i)) == 0);
        CHECK(sw.clr().offered_count(static_cast<ServiceCategory>(i)) == 0);
    }
    CHECK_FALSE(sw.dequeue(p1, SimTime{}).has_value());
}

TEST_CASE("a cell on a connection that has been released is dropped, and told apart from an unknown one") {
    SwFix f;
    AtmSwitch sw;
    const PortId p0 = sw.add_port(SwFix::port("P0"));
    const PortId p1 = sw.add_port(SwFix::port("P1"));
    REQUIRE(sw.add_connection(vc_entry(1, p0, 2, 100, p1, 7, 200), SimTime{}));
    CHECK(sw.arrive(p0, f.cell(2, 100), SimTime{}).action == CellAction::Queued);
    (void)sw.dequeue(p1, SimTime{});

    sw.connections().set_status(1, ConnStatus::Released);
    auto r = sw.arrive(p0, f.cell(2, 100), SimTime{});
    CHECK(r.action == CellAction::DroppedReleased);
    CHECK(sw.counters(p0).released_vc == 1);
    CHECK(sw.counters(p0).unknown_vc == 0);
}

TEST_CASE("the connection table refuses the entries it should") {
    ConnTable t;
    // A reserved VCI is refused unless the caller asks for it explicitly.
    CHECK_FALSE(t.add(vc_entry(1, 0, 0, 5, 1, 0, 32)));
    CHECK(t.add(vc_entry(1, 0, 0, 5, 1, 0, 32), true));
    // A duplicate ingress key.
    CHECK_FALSE(t.add(vc_entry(2, 0, 0, 5, 1, 0, 33), true));
    // VPI and VCI out of range.
    CHECK_FALSE(t.add(vc_entry(3, 0, 256, 100, 1, 0, 100)));
    CHECK_FALSE(t.add(vc_entry(4, 0, 1, 70000, 1, 0, 100)));
    // A negative input port.
    CHECK_FALSE(t.add(vc_entry(5, -1, 1, 100, 1, 0, 100)));
}

TEST_CASE("a non-conforming source is tagged at the switch, and the exact cell is identified") {
    SwFix f;
    AtmSwitch sw;
    const PortId p0 = sw.add_port(SwFix::port("P0"));
    const PortId p1 = sw.add_port(SwFix::port("P1"));
    ConnEntry e = vc_entry(1, p0, 2, 100, p1, 7, 200, ServiceCategory::NrtVbr);
    e.contract.pcr = 1000.0;
    e.contract.pcr0 = 1000.0;
    e.contract.scr = 100.0;
    e.contract.scr0 = 100.0;
    e.contract.mbs = 5;
    e.contract.mbs0 = 5;
    e.contract.cdvt = 0.05;  // the peak bucket plays no part; the burst tests the SCR bucket
    e.policy.scheme = UpcScheme::Vbr1;
    e.policy.config = UpcConfig::AllOn;
    e.policy.bucket1 = UpcAction::Discard;
    e.policy.bucket2 = UpcAction::Tag;
    REQUIRE(sw.add_connection(e, SimTime{}));

    // Ten cells at one instant. The burst tolerance is 36 ms and the SCR bucket gains 10 ms a
    // cell, so cells 0..3 conform and the fifth cell is the first the contract does not cover.
    std::string fate;
    const SimTime t = SimTime::from_ms(1);
    for (int i = 0; i < 10; ++i) {
        auto r = sw.arrive(p0, f.cell(2, 100), t);
        fate += r.tagged ? 'T' : (r.action == CellAction::Queued ? 'A' : 'D');
    }
    CHECK(fate == "AAAATTTTTT");
    CHECK(sw.counters(p0).upc_tags == 6);
    CHECK(sw.counters(p0).upc_discards == 0);
    // A tagged cell is forwarded, not dropped - with CLP set to 1 so that a congested queue
    // downstream gives up on it first.
    int clp1 = 0, total = 0;
    while (auto pk = sw.dequeue(p1, t)) {
        ++total;
        if (read_cell(*pk)->clp == Clp::Low) ++clp1;
    }
    CHECK(total == 10);
    CHECK(clp1 == 6);
    // Nothing was lost, so the class's cell loss ratio is zero even though the contract was
    // broken six times: tagging is not loss.
    CHECK(sw.clr().offered_count(ServiceCategory::NrtVbr) == 10);
    CHECK(sw.clr().discarded_count(ServiceCategory::NrtVbr) == 0);
    CHECK(sw.clr().ratio(ServiceCategory::NrtVbr) == 0.0);
}

TEST_CASE("a non-conforming CBR source is dropped at the switch, and the loss is charged to CBR") {
    SwFix f;
    AtmSwitch sw;
    const PortId p0 = sw.add_port(SwFix::port("P0"));
    const PortId p1 = sw.add_port(SwFix::port("P1"));
    ConnEntry e = vc_entry(1, p0, 2, 100, p1, 7, 200, ServiceCategory::Cbr);
    e.contract.pcr = 1000.0;
    e.contract.pcr0 = 1000.0;
    e.contract.cdvt = 0.001;
    REQUIRE(sw.add_connection(e, SimTime{}));
    CHECK(e.policy.scheme == UpcScheme::Cbr);

    // The source runs at twice the contract rate from t = 0.5 ms.
    std::string fate;
    for (int i = 1; i <= 12; ++i) {
        auto r = sw.arrive(p0, f.cell(2, 100), SimTime::from_us(500 * i));
        fate += r.action == CellAction::Queued ? 'A' : 'D';
    }
    CHECK(fate == "AADADADADADA");
    CHECK(sw.counters(p0).upc_discards == 5);
    CHECK(sw.clr().offered_count(ServiceCategory::Cbr) == 12);
    CHECK(sw.clr().discarded_count(ServiceCategory::Cbr) == 5);
    CHECK_THAT(sw.clr().ratio(ServiceCategory::Cbr), WithinRel(5.0 / 12.0, 1e-12));
}

TEST_CASE("the lookup delay charged depends on whether the hop is VP- or VC-switched") {
    SwFix f;
    AtmSwitch sw;
    const PortId p0 = sw.add_port(SwFix::port("P0"));
    const PortId p1 = sw.add_port(SwFix::port("P1"));
    SwitchDelays d;
    d.vc_lookup = SimTime::from_us(6);
    d.vp_lookup = SimTime::from_us(2);
    sw.set_delays(d);
    REQUIRE(sw.add_connection(vc_entry(1, p0, 1, 100, p1, 2, 200), SimTime{}));
    ConnEntry vp = vc_entry(2, p0, 4, 0, p1, 5, 0);
    vp.vp_switched = true;
    REQUIRE(sw.add_connection(vp, SimTime{}));

    CHECK(sw.lookup_delay(p0, 1, 100) == SimTime::from_us(6));
    CHECK(sw.lookup_delay(p0, 4, 77) == SimTime::from_us(2));
    // A lookup that fails cost the VC lookup, because that is the lookup that was done.
    CHECK(sw.lookup_delay(p0, 9, 9) == SimTime::from_us(6));
}

TEST_CASE("the cell transmission time comes from the port rate and the 53-octet cell") {
    AtmSwitch sw;
    SwitchPortConfig oc3;
    oc3.rate_bps = 155.52e6;
    const PortId p = sw.add_port(oc3);
    // 424 bits at 155.52 Mbit/s is about 2.726 us. SimTime is picoseconds, so the value is the
    // exact quotient rounded to the nearest picosecond and nothing finer.
    CHECK_THAT(sw.cell_transmit_time(p).seconds(), WithinAbs(424.0 / 155.52e6, 1e-12));
    CHECK(sw.cell_transmit_time(p).ps() == 2726337);
    SwitchPortConfig slow;
    slow.rate_bps = kCellBits * 1000.0;
    const PortId q = sw.add_port(slow);
    CHECK_THAT(sw.cell_transmit_time(q).seconds(), WithinRel(0.001, 1e-12));
}

TEST_CASE("a connection that terminates on the switch hands the cell up instead of out") {
    SwFix f;
    AtmSwitch sw;
    const PortId p0 = sw.add_port(SwFix::port("P0"));
    ConnEntry e = vc_entry(1, p0, 0, 32, kNoPort, 0, 0);
    e.out_port = kNoPort;
    REQUIRE(sw.add_connection(e, SimTime{}));
    auto r = sw.arrive(p0, f.cell(0, 32), SimTime{});
    CHECK(r.action == CellAction::DeliveredUp);
    REQUIRE(r.cell.has_value());
    auto h = read_cell(*r.cell);
    // The header is not translated, but the ingress key is recorded.
    CHECK(h->vpi == 0);
    CHECK(h->vci == 32);
    CHECK(h->input_port == p0);
}
