// Per-VC queueing: the service order between categories, round-robin inside one, the discard
// thresholds and EFCI marking - all on the queue set alone, with no kernel in the way.
#include <string>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "atmfix.hpp"
#include "netlab/atm/queueing.hpp"

using namespace netlab;
using namespace netlab::atm;
using netlab::atm::test::Fixture;
using Catch::Matchers::WithinRel;

namespace {

struct QFix : Fixture {
    packet::Packet cell(std::uint32_t vpi, std::uint32_t vci, std::uint32_t pt = kPtUserData,
                        Clp clp = Clp::High) {
        CellHeader h;
        h.vpi = vpi;
        h.vci = vci;
        h.pt = pt;
        h.clp = clp;
        return make_cell(ids, now, cell_fmt(), h, {});
    }
};

}  // namespace

TEST_CASE("a cell is charged 53 octets in the queue's occupancy") {
    QFix f;
    PortQueueConfig cfg;
    cfg.capacity_cells = 10;
    PortQueues q(cfg);
    q.add_vc(1, ServiceCategory::Ubr);
    CHECK(q.enqueue(1, f.cell(0, 32), SimTime{}).outcome == EnqueueOutcome::Queued);
    CHECK(q.used_cells() == 1);
    CHECK(q.used_bits() == kCellBits);
    CHECK(q.used_bits() == 424);
}

TEST_CASE("CBR is served before UBR whatever the UBR backlog") {
    QFix f;
    PortQueueConfig cfg;
    cfg.capacity_cells = 1000;
    cfg.thresholds.efci = 1.0;  // marking off, so the test sees only the service order
    PortQueues q(cfg);
    q.add_vc(10, ServiceCategory::Ubr);
    q.add_vc(20, ServiceCategory::Cbr);

    // 100 UBR cells queue up first, then one CBR cell arrives.
    for (int i = 0; i < 100; ++i) REQUIRE(q.enqueue(10, f.cell(0, 32), SimTime{}).outcome == EnqueueOutcome::Queued);
    REQUIRE(q.enqueue(20, f.cell(0, 33), SimTime{}).outcome == EnqueueOutcome::Queued);

    // The very next cell out is the CBR one: it did not wait behind a single UBR cell.
    auto first = q.dequeue(SimTime{});
    REQUIRE(first.has_value());
    auto h = read_cell(*first);
    REQUIRE(h.has_value());
    CHECK(h->vci == 33);
    // And everything after it is UBR.
    for (int i = 0; i < 100; ++i) {
        auto pk = q.dequeue(SimTime{});
        REQUIRE(pk.has_value());
        CHECK(read_cell(*pk)->vci == 32);
    }
    CHECK_FALSE(q.dequeue(SimTime{}).has_value());
}

TEST_CASE("a CBR cell's queueing delay is bounded by its own category, not by the UBR backlog") {
    QFix f;
    PortQueueConfig cfg;
    cfg.capacity_cells = 10000;
    cfg.thresholds.efci = 1.0;
    PortQueues q(cfg);
    q.add_vc(10, ServiceCategory::Ubr);
    q.add_vc(20, ServiceCategory::Cbr);

    // A fat UBR backlog that never drains, and one CBR cell every 10 slots. The server takes one
    // cell per slot; the CBR cell must leave in the slot right after it arrives, every time.
    const SimTime slot = SimTime::from_us(1);
    std::uint64_t cbr_waits_over_one_slot = 0;
    double worst_cbr_wait = 0;
    SimTime t{};
    for (int step = 0; step < 300; ++step) {
        // The UBR source is greedy: two cells per slot, so the backlog only grows.
        (void)q.enqueue(10, f.cell(0, 32), t);
        (void)q.enqueue(10, f.cell(0, 32), t);
        const bool cbr_due = step % 10 == 0;
        SimTime cbr_in{};
        if (cbr_due) {
            cbr_in = t;
            REQUIRE(q.enqueue(20, f.cell(0, 33), t).outcome == EnqueueOutcome::Queued);
        }
        t = t + slot;
        auto pk = q.dequeue(t);
        REQUIRE(pk.has_value());
        if (cbr_due) {
            // The cell that came out is the CBR one.
            CHECK(read_cell(*pk)->vci == 33);
            const double wait = (t - cbr_in).seconds();
            worst_cbr_wait = std::max(worst_cbr_wait, wait);
            if (wait > slot.seconds() * 1.5) ++cbr_waits_over_one_slot;
        }
    }
    // Every CBR cell waited exactly one slot - one cell in service - however long the UBR queue
    // became. That is the protection the strict category order buys.
    CHECK(cbr_waits_over_one_slot == 0);
    CHECK_THAT(worst_cbr_wait, WithinRel(slot.seconds(), 1e-9));
    // And UBR really did absorb the slack: its queue is enormous.
    CHECK(q.used_cells() > 300);
}

TEST_CASE("round robin inside one category serves the VCs in registration order") {
    QFix f;
    PortQueueConfig cfg;
    cfg.capacity_cells = 100;
    cfg.thresholds.efci = 1.0;
    PortQueues q(cfg);
    q.add_vc(1, ServiceCategory::Ubr);
    q.add_vc(2, ServiceCategory::Ubr);
    q.add_vc(3, ServiceCategory::Ubr);
    for (int i = 0; i < 4; ++i) {
        (void)q.enqueue(1, f.cell(0, 41), SimTime{});
        (void)q.enqueue(2, f.cell(0, 42), SimTime{});
        (void)q.enqueue(3, f.cell(0, 43), SimTime{});
    }
    std::string order;
    while (auto pk = q.dequeue(SimTime{})) order += static_cast<char>('0' + (read_cell(*pk)->vci - 40));
    CHECK(order == "123123123123");
}

TEST_CASE("weighted round robin serves each VC its weight before moving on") {
    QFix f;
    PortQueueConfig cfg;
    cfg.capacity_cells = 100;
    cfg.scheme = ServiceScheme::WeightedRoundRobin;
    cfg.thresholds.efci = 1.0;
    PortQueues q(cfg);
    q.add_vc(1, ServiceCategory::Ubr, 3);
    q.add_vc(2, ServiceCategory::Ubr, 1);
    for (int i = 0; i < 6; ++i) {
        (void)q.enqueue(1, f.cell(0, 41), SimTime{});
        (void)q.enqueue(2, f.cell(0, 42), SimTime{});
    }
    std::string order;
    while (auto pk = q.dequeue(SimTime{})) order += static_cast<char>('0' + (read_cell(*pk)->vci - 40));
    // Three cells of VC 1 for every one of VC 2, until VC 1 runs out of cells after six of them;
    // from then on VC 2 has the port to itself.
    CHECK(order == "111211122222");
}

TEST_CASE("an empty VC is skipped without losing the turn of the next one") {
    QFix f;
    PortQueueConfig cfg;
    cfg.thresholds.efci = 1.0;
    PortQueues q(cfg);
    q.add_vc(1, ServiceCategory::Ubr);
    q.add_vc(2, ServiceCategory::Ubr);
    (void)q.enqueue(2, f.cell(0, 42), SimTime{});
    (void)q.enqueue(2, f.cell(0, 42), SimTime{});
    std::string order;
    while (auto pk = q.dequeue(SimTime{})) order += static_cast<char>('0' + (read_cell(*pk)->vci - 40));
    CHECK(order == "22");
}

TEST_CASE("a full buffer drops the cell and the rest of its PDU") {
    QFix f;
    PortQueueConfig cfg;
    cfg.capacity_cells = 3;
    cfg.thresholds.clp0_epd = 1.1;  // thresholds out of the way: only a genuinely full buffer
    cfg.thresholds.clp1_epd = 1.1;
    cfg.thresholds.clp0_ppd = 1.1;
    cfg.thresholds.clp1_ppd = 1.1;
    cfg.thresholds.efci = 1.0;
    PortQueues q(cfg);
    q.add_vc(1, ServiceCategory::Ubr);

    // A five-cell PDU into a three-cell buffer.
    CHECK(q.enqueue(1, f.cell(0, 32), SimTime{}).outcome == EnqueueOutcome::Queued);
    CHECK(q.enqueue(1, f.cell(0, 32), SimTime{}).outcome == EnqueueOutcome::Queued);
    CHECK(q.enqueue(1, f.cell(0, 32), SimTime{}).outcome == EnqueueOutcome::Queued);
    CHECK(q.enqueue(1, f.cell(0, 32), SimTime{}).outcome == EnqueueOutcome::DroppedFull);
    // The PDU is already broken, so the next cell goes as partial discard even though a slot
    // would now be free.
    auto out = q.dequeue(SimTime{});
    REQUIRE(out.has_value());
    CHECK(q.enqueue(1, f.cell(0, 32), SimTime{}).outcome == EnqueueOutcome::DroppedPpd);
    // The cell carrying the AUU bit is kept, so the receiver still sees where the PDU ended.
    CHECK(q.enqueue(1, f.cell(0, 32, kPtUserDataLast), SimTime{}).outcome == EnqueueOutcome::Queued);
    CHECK(q.used_cells() == 3);
    // Make room, and the next PDU starts clean: both discard flags cleared with the AUU cell.
    REQUIRE(q.dequeue(SimTime{}).has_value());
    CHECK(q.enqueue(1, f.cell(0, 32), SimTime{}).outcome == EnqueueOutcome::Queued);
    CHECK(q.dropped_full() == 1);
    CHECK(q.dropped_ppd() == 1);
}

TEST_CASE("early packet discard gives up a whole PDU at its first cell") {
    QFix f;
    PortQueueConfig cfg;
    cfg.capacity_cells = 10;
    cfg.thresholds.clp0_epd = 0.5;  // give up on a new PDU once the buffer is half full
    cfg.thresholds.clp1_epd = 0.4;
    cfg.thresholds.clp0_ppd = 1.0;
    cfg.thresholds.clp1_ppd = 1.0;
    cfg.thresholds.efci = 1.0;
    PortQueues q(cfg);
    q.add_vc(1, ServiceCategory::Ubr);

    // Fill to just under half with a PDU that is allowed in.
    for (int i = 0; i < 4; ++i) REQUIRE(q.enqueue(1, f.cell(0, 32), SimTime{}).outcome == EnqueueOutcome::Queued);
    REQUIRE(q.enqueue(1, f.cell(0, 32, kPtUserDataLast), SimTime{}).outcome == EnqueueOutcome::Queued);
    REQUIRE(q.used_cells() == 5);

    // A new PDU starts with the buffer at 50 %: every cell of it goes, the AUU cell included.
    CHECK(q.enqueue(1, f.cell(0, 32), SimTime{}).outcome == EnqueueOutcome::DroppedEpd);
    CHECK(q.enqueue(1, f.cell(0, 32), SimTime{}).outcome == EnqueueOutcome::DroppedEpd);
    CHECK(q.enqueue(1, f.cell(0, 32, kPtUserDataLast), SimTime{}).outcome == EnqueueOutcome::DroppedEpd);
    CHECK(q.dropped_epd() == 3);
    CHECK(q.used_cells() == 5);

    // Drain below the threshold and the next PDU is admitted again.
    for (int i = 0; i < 3; ++i) (void)q.dequeue(SimTime{});
    CHECK(q.enqueue(1, f.cell(0, 32), SimTime{}).outcome == EnqueueOutcome::Queued);
}

TEST_CASE("a CLP=1 cell is given up sooner than a CLP=0 cell") {
    QFix f;
    PortQueueConfig cfg;
    cfg.capacity_cells = 10;
    cfg.thresholds.clp0_epd = 0.8;
    cfg.thresholds.clp1_epd = 0.4;
    cfg.thresholds.clp0_ppd = 1.0;
    cfg.thresholds.clp1_ppd = 1.0;
    cfg.thresholds.efci = 1.0;
    PortQueues q(cfg);
    q.add_vc(1, ServiceCategory::Ubr);
    q.add_vc(2, ServiceCategory::Ubr);
    q.add_vc(3, ServiceCategory::Ubr);

    for (int i = 0; i < 5; ++i) REQUIRE(q.enqueue(1, f.cell(0, 32, kPtUserDataLast), SimTime{}).outcome ==
                                        EnqueueOutcome::Queued);
    REQUIRE(q.used_cells() == 5);  // 50 %
    // Above the CLP=1 threshold but below the CLP=0 one: the tagged PDU is the one that goes.
    // Both PDUs are MULTI-cell, because the reference never EPD-tests a single-cell one -- it
    // marks a cell that is both SOP and EOP as EOP and gates the test on SOP (finding A4). Each
    // starts on its own VC, so the dropped PDU's mid-PDU state cannot reach the other.
    CHECK(q.enqueue(2, f.cell(0, 33, kPtUserData, Clp::Low), SimTime{}).outcome ==
          EnqueueOutcome::DroppedEpd);
    CHECK(q.enqueue(3, f.cell(0, 34, kPtUserData, Clp::High), SimTime{}).outcome ==
          EnqueueOutcome::Queued);
}

TEST_CASE("a single-cell PDU is enqueued above the EPD threshold, where a multi-cell one is not") {
    QFix f;
    PortQueueConfig cfg;
    cfg.capacity_cells = 10;
    cfg.thresholds.clp0_epd = 0.5;
    cfg.thresholds.clp1_epd = 0.4;
    cfg.thresholds.clp0_ppd = 1.0;
    cfg.thresholds.clp1_ppd = 1.0;
    cfg.thresholds.efci = 1.0;
    PortQueues q(cfg);
    q.add_vc(1, ServiceCategory::Ubr);
    q.add_vc(2, ServiceCategory::Ubr);

    for (int i = 0; i < 5; ++i) REQUIRE(q.enqueue(1, f.cell(0, 32, kPtUserDataLast), SimTime{}).outcome ==
                                        EnqueueOutcome::Queued);
    REQUIRE(q.used_cells() == 5);  // 50 %, i.e. at the CLP=0 EPD threshold

    // A PDU of one cell is marked EOP, not SOP, so the reference's EPD test never sees it and its
    // LAST_CELL arm enqueues unconditionally (ams_atm_sw_v3.pr.c:2425). This is every bare TCP
    // acknowledgement over IP-over-ATM. Finding A4.
    CHECK(q.enqueue(2, f.cell(0, 33, kPtUserDataLast), SimTime{}).outcome == EnqueueOutcome::Queued);
    CHECK(q.dropped_epd() == 0);
    CHECK(q.used_cells() == 6);

    // And the narrowing is a narrowing, not a removal: a MULTI-cell PDU starting at the same
    // occupancy is still given up at its first cell.
    CHECK(q.enqueue(2, f.cell(0, 33, kPtUserData), SimTime{}).outcome == EnqueueOutcome::DroppedEpd);
    CHECK(q.dropped_epd() == 1);
}

TEST_CASE("EFCI is set on the way in once the queue passes its threshold") {
    QFix f;
    PortQueueConfig cfg;
    cfg.capacity_cells = 10;
    cfg.thresholds.efci = 0.5;
    cfg.thresholds.clp0_epd = 1.1;
    cfg.thresholds.clp1_epd = 1.1;
    cfg.thresholds.clp0_ppd = 1.1;
    cfg.thresholds.clp1_ppd = 1.1;
    PortQueues q(cfg);
    q.add_vc(1, ServiceCategory::Abr);

    for (int i = 0; i < 5; ++i) {
        const EnqueueResult r = q.enqueue(1, f.cell(0, 32), SimTime{});
        REQUIRE(r.outcome == EnqueueOutcome::Queued);
        CHECK_FALSE(r.efci_marked);
    }
    // The buffer is at 50 %: from here on every user cell is marked.
    const EnqueueResult marked = q.enqueue(1, f.cell(0, 32), SimTime{});
    REQUIRE(marked.outcome == EnqueueOutcome::Queued);
    CHECK(marked.efci_marked);
    CHECK(q.efci_marks() == 1);

    // The marks are on the cells themselves: the first five come out clean, the sixth congested.
    for (int i = 0; i < 5; ++i) {
        auto pk = q.dequeue(SimTime{});
        REQUIRE(pk.has_value());
        CHECK_FALSE(pt_is_congested(read_cell(*pk)->pt));
    }
    auto pk = q.dequeue(SimTime{});
    REQUIRE(pk.has_value());
    CHECK(pt_is_congested(read_cell(*pk)->pt));
}

TEST_CASE("an OAM cell is never marked and never fed to the discard rules") {
    QFix f;
    PortQueueConfig cfg;
    cfg.capacity_cells = 10;
    cfg.thresholds.efci = 0.0;     // would mark everything
    cfg.thresholds.clp0_epd = 0.0; // would discard every new PDU
    PortQueues q(cfg);
    q.add_vc(1, ServiceCategory::Cbr);
    const EnqueueResult r = q.enqueue(1, f.cell(0, 32, kPtOamEndToEnd), SimTime{});
    CHECK(r.outcome == EnqueueOutcome::Queued);
    CHECK_FALSE(r.efci_marked);
    auto pk = q.dequeue(SimTime{});
    REQUIRE(pk.has_value());
    CHECK(read_cell(*pk)->pt == kPtOamEndToEnd);
}

TEST_CASE("queueing delay statistics are the waits the cells really had") {
    QFix f;
    PortQueues q(PortQueueConfig{});
    q.add_vc(1, ServiceCategory::Ubr);
    (void)q.enqueue(1, f.cell(0, 32), SimTime{});
    (void)q.enqueue(1, f.cell(0, 32), SimTime::from_ms(1));
    (void)q.dequeue(SimTime::from_ms(2));  // waited 2 ms
    (void)q.dequeue(SimTime::from_ms(5));  // waited 4 ms
    CHECK(q.delay_samples() == 2);
    CHECK_THAT(q.delay_mean(), WithinRel(0.003, 1e-9));
    // Population standard deviation of {2 ms, 4 ms} is 1 ms.
    CHECK_THAT(q.delay_deviation(), WithinRel(0.001, 1e-9));
}

TEST_CASE("a cell for an unknown VC is refused rather than silently queued") {
    QFix f;
    PortQueues q(PortQueueConfig{});
    q.add_vc(1, ServiceCategory::Ubr);
    CHECK(q.enqueue(99, f.cell(0, 32), SimTime{}).outcome == EnqueueOutcome::NoSuchVc);
    CHECK(q.used_cells() == 0);
}
