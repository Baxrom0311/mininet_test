// Subqueue disciplines, capacities and statistics.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "netlab/packet/packet.hpp"
#include "netlab/process/subqueue.hpp"

using namespace netlab;
using namespace netlab::process;
using Catch::Approx;

namespace {
packet::PacketIdGenerator ids;
packet::Packet mk(std::uint64_t bits, SimTime t = {}) { return packet::Packet::abstract(ids, t, bits); }
constexpr auto HEAD = static_cast<std::int32_t>(QPos::Head);
constexpr auto TAIL = static_cast<std::int32_t>(QPos::Tail);
constexpr auto PRIO = static_cast<std::int32_t>(QPos::Prio);
SimTime s(double v) { return SimTime::from_seconds(v); }
}  // namespace

TEST_CASE("tail insertion is FIFO, head insertion is LIFO, explicit indices") {
    Subqueue q;
    auto a = mk(8), b = mk(16), c = mk(24), d = mk(32);
    const auto ia = a.id(), ib = b.id(), ic = c.id(), id = d.id();
    CHECK(q.insert(std::move(a), TAIL, 0, {}) == QIns::Ok);
    CHECK(q.insert(std::move(b), TAIL, 0, {}) == QIns::Ok);
    CHECK(q.insert(std::move(c), HEAD, 0, {}) == QIns::Ok);  // c a b
    CHECK(q.insert(std::move(d), 1, 0, {}) == QIns::Ok);     // c d a b
    REQUIRE(q.size() == 4);
    CHECK(q.bits() == 80);
    CHECK((*q.access(0))->id() == ic);
    CHECK((*q.access(1))->id() == id);
    CHECK((*q.access(HEAD))->id() == ic);
    CHECK((*q.access(TAIL))->id() == ib);
    CHECK(q.remove(HEAD, {})->id() == ic);
    CHECK(q.remove(TAIL, {})->id() == ib);
    CHECK(q.remove(1, {})->id() == ia);
    CHECK(q.remove(HEAD, {})->id() == id);
    CHECK(q.empty());
    auto under = q.remove(HEAD, {});
    REQUIRE(!under);
    CHECK(under.error() == KpError::EmptyStream);
    CHECK(q.stat(QStat::Underflows, {}) == 1.0);
    // bad positions
    CHECK(q.insert(mk(1), 5, 0, {}) == QIns::Fail);
    CHECK(q.insert(mk(1), TAIL, 0, {}) == QIns::Ok);
    CHECK(!q.access(3));
    CHECK(!q.access(PRIO));  // Prio is an insertion position only
    CHECK(!q.insert_time(7));
}

TEST_CASE("priority insertion goes before the first strictly lower priority: FIFO among equals") {
    Subqueue q;
    std::vector<packet::PacketId> order;
    auto push = [&](double prio) {
        auto p = mk(1);
        order.push_back(p.id());
        REQUIRE(q.insert(std::move(p), PRIO, prio, {}) == QIns::Ok);
    };
    push(1);  // [1a]
    push(3);  // [3b 1a]
    push(1);  // [3b 1a 1c]
    push(2);  // [3b 2d 1a 1c]
    push(3);  // [3b 3e 2d 1a 1c]
    REQUIRE(q.size() == 5);
    CHECK((*q.access(0))->id() == order[1]);
    CHECK((*q.access(1))->id() == order[4]);
    CHECK((*q.access(2))->id() == order[3]);
    CHECK((*q.access(3))->id() == order[0]);
    CHECK((*q.access(4))->id() == order[2]);
}

TEST_CASE("packet and bit capacities: failed insertions count as overflows") {
    Subqueue q(2, Subqueue::kInfinite);
    CHECK(q.insert(mk(10), TAIL, 0, {}) == QIns::Ok);
    CHECK(q.insert(mk(10), TAIL, 0, {}) == QIns::Ok);
    CHECK(q.insert(mk(10), TAIL, 0, {}) == QIns::Fail);
    CHECK(q.stat(QStat::Overflows, {}) == 1.0);
    CHECK(q.stat(QStat::FreePkSize, {}) == 0.0);
    CHECK(q.stat(QStat::PkSizeMax, {}) == 2.0);

    Subqueue b(Subqueue::kInfinite, 100);
    CHECK(b.insert(mk(60), TAIL, 0, {}) == QIns::Ok);
    CHECK(b.insert(mk(50), TAIL, 0, {}) == QIns::Fail);  // 110 > 100
    CHECK(b.insert(mk(40), TAIL, 0, {}) == QIns::Ok);    // exactly full
    CHECK(b.stat(QStat::FreeBitSize, {}) == 0.0);
    CHECK(b.stat(QStat::Overflows, {}) == 1.0);
    CHECK(b.stat(QStat::BitSizeMax, {}) == 100.0);
    CHECK(b.stat(QStat::Util, s(1)) == Approx(1.0));
    CHECK(q.stat(QStat::Util, s(1)) == 0.0);  // infinite bit capacity: no utilisation
}

TEST_CASE("time-average occupancy, delays and counters") {
    Subqueue q(Subqueue::kInfinite, Subqueue::kInfinite, s(0));
    REQUIRE(q.insert(mk(100), TAIL, 0, s(0)) == QIns::Ok);   // 1 packet during [0,2)
    REQUIRE(q.insert(mk(300), TAIL, 0, s(2)) == QIns::Ok);   // 2 packets during [2,3)
    CHECK(q.remove(HEAD, s(3))->size_bits() == 100);         // delay 3 ; 1 packet during [3,5)
    CHECK(q.remove(HEAD, s(5))->size_bits() == 300);         // delay 3 ; 0 during [5,8]
    CHECK(q.stat(QStat::PkSizeAvg, s(8)) == Approx((1 * 2 + 2 * 1 + 1 * 2 + 0 * 3) / 8.0));
    CHECK(q.stat(QStat::BitSizeAvg, s(8)) == Approx((100 * 2 + 400 * 1 + 300 * 2 + 0 * 3) / 8.0));
    CHECK(q.stat(QStat::Delay, s(8)) == Approx(3.0));
    CHECK(q.stat(QStat::DelayMax, s(8)) == Approx(3.0));
    CHECK(q.stat(QStat::PkInserted, s(8)) == 2.0);
    CHECK(q.stat(QStat::PkRemoved, s(8)) == 2.0);
    CHECK(q.stat(QStat::BitsInserted, s(8)) == 400.0);
    CHECK(q.stat(QStat::BitsRemoved, s(8)) == 400.0);
    CHECK(q.stat(QStat::PkSize, s(8)) == 0.0);
    CHECK(q.stat(QStat::BitSize, s(8)) == 0.0);
    CHECK(q.stat(QStat::PkSizeMax, s(8)) == 2.0);
    CHECK(q.stat(QStat::BitSizeMax, s(8)) == 400.0);
    CHECK(q.stat(QStat::FreePkSize, s(8)) == kInfiniteDouble);  // OPNET spells "unlimited" 1e100
    // insert_time and flush
    REQUIRE(q.insert(mk(1), TAIL, 0, s(9)) == QIns::Ok);
    CHECK(*q.insert_time(HEAD) == s(9));
    q.flush(s(10));
    CHECK(q.empty());
    CHECK(q.stat(QStat::PkRemoved, s(10)) == 3.0);
    CHECK(q.stat(QStat::Delay, s(10)) == Approx(3.0));  // flushed packets are not delay samples
    // average before any time elapsed falls back to the current occupancy
    Subqueue fresh;
    CHECK(fresh.stat(QStat::PkSizeAvg, {}) == 0.0);
    CHECK(fresh.insert(mk(1), TAIL, 0, {}) == QIns::Ok);
    CHECK(fresh.stat(QStat::PkSizeAvg, {}) == 1.0);
}

TEST_CASE("an invalid packet handle is refused") {
    Subqueue q;
    CHECK(q.insert(packet::Packet{}, TAIL, 0, {}) == QIns::Fail);
    CHECK(q.empty());
}

TEST_CASE("flushed packets are removals but not delay samples") {
    Subqueue q(Subqueue::kInfinite, Subqueue::kInfinite, s(0));
    for (int i = 0; i < 3; ++i) REQUIRE(q.insert(mk(80), TAIL, 0, s(0)) == QIns::Ok);
    REQUIRE(q.remove(HEAD, s(2)));
    q.flush(s(3));
    CHECK(q.stat(QStat::PkRemoved, s(3)) == 3.0);
    CHECK(q.delay_samples() == 1);
    CHECK(q.stat(QStat::Delay, s(3)) == 2.0);  // only the removed packet is a delay sample
}
