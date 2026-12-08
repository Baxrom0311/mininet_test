#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <set>
#include <tuple>
#include <vector>

#include "netlab/kernel/scheduler.hpp"
#include "workload.hpp"

using namespace netlab;
using namespace netlab::kernel;

namespace {
SimTime us(std::int64_t v) { return SimTime::from_us(v); }
}  // namespace

TEST_CASE("events run in time order") {
    Scheduler s;
    std::vector<int> out;
    REQUIRE(s.schedule(us(30), 0, 1, [&] { out.push_back(3); }));
    REQUIRE(s.schedule(us(10), 0, 1, [&] { out.push_back(1); }));
    REQUIRE(s.schedule(us(20), 0, 1, [&] { out.push_back(2); }));
    REQUIRE(s.run_until(us(100)) == 3);
    CHECK(out == std::vector<int>{1, 2, 3});
    CHECK(s.now() == us(100));
}

TEST_CASE("tie-break: priority, then source, then sequence") {
    Scheduler s;
    std::vector<std::string> out;
    // same time; scheduled in scrambled order
    REQUIRE(s.schedule(us(5), 0, 7, [&] { out.push_back("p0 s7 #0"); }));
    REQUIRE(s.schedule(us(5), 0, 7, [&] { out.push_back("p0 s7 #1"); }));
    REQUIRE(s.schedule(us(5), 0, 2, [&] { out.push_back("p0 s2 #0"); }));
    REQUIRE(s.schedule(us(5), 1, 1, [&] { out.push_back("p1 s1 #0"); }));
    REQUIRE(s.schedule(us(5), -3, 9, [&] { out.push_back("p-3 s9 #0"); }));
    REQUIRE(s.schedule(us(5), 0, 2, [&] { out.push_back("p0 s2 #1"); }));
    s.run_until(us(5));
    CHECK(out == std::vector<std::string>{"p-3 s9 #0", "p0 s2 #0", "p0 s2 #1", "p0 s7 #0", "p0 s7 #1", "p1 s1 #0"});
}

TEST_CASE("sequence numbers are per source and stable") {
    Scheduler s;
    auto k1 = s.make_key(us(1), 0, 3);
    auto k2 = s.make_key(us(1), 0, 3);
    auto k3 = s.make_key(us(1), 0, 4);
    CHECK(k1.seq == 0);
    CHECK(k2.seq == 1);
    CHECK(k3.seq == 0);
    CHECK(k1 < k2);
    CHECK(k2 < k3);  // source breaks the tie before seq
    auto kx = s.make_key(us(1), 0, kExternalSource);
    CHECK(kx.seq == 0);
}

TEST_CASE("events scheduled from handlers, including at the same instant") {
    Scheduler s;
    std::vector<int> out;
    // Nested REQUIRE inside the lambda would shadow Catch2's handler under GCC -Wshadow,
    // so the inner results are recorded and checked afterwards.
    bool inner_ok = false;
    REQUIRE(s.schedule(us(1), 0, 1, [&] {
        out.push_back(1);
        auto a = s.schedule(s.now(), 0, 1, [&] { out.push_back(2); });
        auto b = s.schedule(s.now() + us(1), 0, 1, [&] { out.push_back(3); });
        inner_ok = a.has_value() && b.has_value();
    }));
    s.run_until(us(10));
    CHECK(inner_ok);
    CHECK(out == std::vector<int>{1, 2, 3});
}

TEST_CASE("scheduling into the past is rejected") {
    Scheduler s;
    s.run_until(us(10));
    auto r = s.schedule(us(5), 0, 1, [] {});
    REQUIRE(!r);
    CHECK(r.error() == Error::PastTime);
    CHECK(s.schedule(us(10), 0, 1, [] {}));  // exactly now is fine
}

TEST_CASE("run_until is inclusive and run_before exclusive") {
    Scheduler s;
    int n = 0;
    REQUIRE(s.schedule(us(10), 0, 1, [&] { ++n; }));
    CHECK(s.run_before(us(10)) == 0);
    CHECK(n == 0);
    CHECK(s.run_until(us(10)) == 1);
    CHECK(n == 1);
}

TEST_CASE("cancellation") {
    Scheduler s;
    std::vector<int> out;
    auto a = s.schedule(us(1), 0, 1, [&] { out.push_back(1); });
    auto b = s.schedule(us(2), 0, 1, [&] { out.push_back(2); });
    auto c = s.schedule(us(3), 0, 1, [&] { out.push_back(3); });
    REQUIRE((a && b && c));
    CHECK(s.size() == 3);
    CHECK(s.pending(*b));
    CHECK(s.cancel(*b));
    CHECK_FALSE(s.cancel(*b));  // double cancel
    CHECK_FALSE(s.pending(*b));
    CHECK(s.size() == 2);
    s.run_until(us(10));
    CHECK(out == std::vector<int>{1, 3});
    CHECK_FALSE(s.cancel(*a));  // already ran -> stale
    CHECK_FALSE(s.cancel(EventHandle{}));
    CHECK(s.size() == 0);
}

TEST_CASE("stale handles never cancel a recycled slot") {
    Scheduler s;
    int ran = 0;
    auto a = s.schedule(us(1), 0, 1, [&] { ++ran; });
    REQUIRE(a);
    s.run_until(us(1));
    auto b = s.schedule(us(2), 0, 1, [&] { ran += 10; });  // reuses a's slot
    REQUIRE(b);
    CHECK(b->slot == a->slot);
    CHECK_FALSE(s.cancel(*a));
    s.run_until(us(5));
    CHECK(ran == 11);
}

TEST_CASE("an event may cancel a later event, and cannot cancel itself") {
    Scheduler s;
    EventHandle later, self;
    int fired = 0;
    auto l = s.schedule(us(2), 0, 1, [&] { ++fired; });
    later = *l;
    auto h = s.schedule(us(1), 0, 1, [&] {
        CHECK_FALSE(s.cancel(self));
        CHECK(s.cancel(later));
    });
    self = *h;
    s.run_until(us(10));
    CHECK(fired == 0);
}

TEST_CASE("next_time skips cancelled events") {
    Scheduler s;
    auto a = s.schedule(us(1), 0, 1, [] {});
    REQUIRE(s.schedule(us(5), 0, 1, [] {}));
    REQUIRE(s.cancel(*a));
    REQUIRE(s.next_time());
    CHECK(*s.next_time() == us(5));
    CHECK(s.run_until(us(100)) == 1);
    CHECK_FALSE(s.next_time());
}

TEST_CASE("scheduler matches a sorted reference under random schedule/cancel") {
    testing::SplitMix rng{42};
    Scheduler s;
    using Rec = std::tuple<std::int64_t, int, std::uint32_t, std::uint64_t>;
    std::set<Rec> expected;           // reference: ordered set of live keys
    std::vector<Rec> executed;
    std::vector<std::pair<EventHandle, Rec>> handles;
    for (int i = 0; i < 20000; ++i) {
        const auto r = rng.next();
        if (r % 4 != 0 || handles.empty()) {
            const auto t = static_cast<std::int64_t>(r >> 8) % 500;
            const int prio = static_cast<int>((r >> 20) % 3) - 1;
            const auto src = static_cast<std::uint32_t>((r >> 30) % 8);
            auto key = s.make_key(SimTime::from_ps(t), prio, src);
            Rec rec{t, prio, src, key.seq};
            auto h = s.insert(key, [&executed, rec] { executed.push_back(rec); });
            REQUIRE(h);
            handles.emplace_back(*h, rec);
            expected.insert(rec);
        } else {
            auto idx = static_cast<std::size_t>((r >> 8) % handles.size());
            const bool was = expected.erase(handles[idx].second) == 1;
            CHECK(s.cancel(handles[idx].first) == was);
        }
    }
    s.run_until(SimTime::from_ps(1000));
    CHECK(executed == std::vector<Rec>(expected.begin(), expected.end()));
    CHECK(s.size() == 0);
}
