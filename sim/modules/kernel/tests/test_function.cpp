// (b) move-only callables: unique_ptr captures in Callable and Handler, source compatibility.
#include <catch2/catch_test_macros.hpp>
#include <memory>
#include <string>
#include <vector>

#include "netlab/kernel/function.hpp"
#include "netlab/kernel/simulation.hpp"

using namespace netlab;
using namespace netlab::kernel;

TEST_CASE("MoveOnlyFunction: construct, call, move, nullptr, bool") {
    MoveOnlyFunction<int(int)> f;
    CHECK(!f);
    CHECK(f == nullptr);
    f = [](int x) { return x * 2; };
    REQUIRE(f);
    CHECK(f(21) == 42);
    MoveOnlyFunction<int(int)> g = std::move(f);
    REQUIRE(g);
    CHECK(g(2) == 4);
    g = nullptr;
    CHECK(!g);
    // function pointer and reference-argument signature
    MoveOnlyFunction<void(std::vector<int>&)> push = [](std::vector<int>& v) { v.push_back(7); };
    std::vector<int> v;
    push(v);
    CHECK(v == std::vector<int>{7});
}

TEST_CASE("MoveOnlyFunction owns move-only captures") {
    auto p = std::make_unique<std::string>("payload");
    const std::string* raw = p.get();
    MoveOnlyFunction<const std::string*()> f = [p = std::move(p)] { return p.get(); };
    CHECK(f() == raw);
    MoveOnlyFunction<const std::string*()> g(std::move(f));
    CHECK(g() == raw);  // ownership moved, not copied
    static_assert(!std::is_copy_constructible_v<MoveOnlyFunction<void()>>);
    static_assert(std::is_nothrow_move_constructible_v<MoveOnlyFunction<void()>>);
}

TEST_CASE("Scheduler callables may hold unique_ptr state") {
    Scheduler s;
    int seen = 0;
    auto data = std::make_unique<int>(5);
    REQUIRE(s.schedule(SimTime::from_us(1), 0, 0, [d = std::move(data), &seen] { seen = *d; }));
    // cancelled events release their captured state immediately
    struct Probe {
        bool* flag;
        ~Probe() { *flag = true; }
    };
    bool destroyed = false;
    std::unique_ptr<Probe> probe(new Probe{&destroyed});
    auto h = *s.schedule(SimTime::from_us(2), 0, 0, [pr = std::move(probe)] {});
    CHECK(!destroyed);
    REQUIRE(s.cancel(h));
    CHECK(destroyed);
    s.run_until(SimTime::from_us(10));
    CHECK(seen == 5);
}

TEST_CASE("Handlers may own move-only state; copyable handlers still work") {
    Simulation sim({1, 1});
    int total = 0;
    auto counter = std::make_unique<int>(0);
    int* cp = counter.get();
    auto m = *sim.add_module(0, [c = std::move(counter), &total](Context&, const Message& msg) {
        *c += static_cast<int>(msg.a);
        total = *c;
    });
    auto copyable = [](Context&, const Message&) {};
    auto n = *sim.add_module(0, copyable);  // lvalue lambda (copied)
    CHECK(n == 1);
    REQUIRE(sim.post(m, SimTime::from_us(1), Message{0, 0, 3, 0, nullptr}));
    REQUIRE(sim.post(m, SimTime::from_us(2), Message{0, 0, 4, 0, nullptr}));
    REQUIRE(sim.run_until(SimTime::from_us(5)));
    CHECK(total == 7);
    CHECK(*cp == 7);
}
