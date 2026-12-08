#include <catch2/catch_test_macros.hpp>
#include <array>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "netlab/kernel/function.hpp"
#include "netlab/kernel/scheduler.hpp"
#include "netlab/kernel/simulation.hpp"

using namespace netlab;
using namespace netlab::kernel;

namespace {
struct Counted {
    static inline int alive = 0;
    int v;
    explicit Counted(int x) : v(x) { ++alive; }
    Counted(Counted&& o) noexcept : v(o.v) { ++alive; }
    Counted(const Counted&) = delete;
    ~Counted() { --alive; }
};
}  // namespace

TEST_CASE("Function: move-only captures, inline and boxed storage, exactly one destruction") {
    Counted::alive = 0;
    {
        auto up = std::make_unique<Counted>(7);
        Function<int()> f = [u = std::move(up)] { return u->v; };
        REQUIRE(f);
        CHECK(f() == 7);
        Function<int()> g = std::move(f);
        CHECK(!f);  // NOLINT(bugprone-use-after-move): moved-from is empty by contract
        CHECK(g() == 7);
        CHECK(Counted::alive == 1);
        g = nullptr;
        CHECK(!g);
        CHECK(Counted::alive == 0);
    }
    {
        // Larger than the inline buffer -> heap boxed; moves transfer ownership of the box.
        std::array<std::uint64_t, 32> big{};
        big[31] = 42;
        Function<std::uint64_t()> f = [big, c = Counted(1)] { return big[31] + static_cast<std::uint64_t>(c.v); };
        CHECK(Counted::alive == 1);
        Function<std::uint64_t()> g;
        g = std::move(f);
        CHECK(Counted::alive == 1);
        CHECK(g() == 43);
        Function<std::uint64_t()> h = [] { return 0ull; };
        swap(g, h);
        CHECK(h() == 43);
        CHECK(g() == 0);
    }
    CHECK(Counted::alive == 0);
}

TEST_CASE("Function: source compatibility with std::function and plain callables") {
    std::function<int(int)> sf = [](int x) { return x * 2; };
    Function<int(int)> f = sf;  // copies the std::function in
    CHECK(f(4) == 8);
    f = [](int x) { return x + 1; };
    CHECK(f(4) == 5);
    int calls = 0;
    struct Fn {
        int* c;
        void operator()(int) { ++*c; }
    };
    Function<void(int)> g = Fn{&calls};
    g(1);
    g(2);
    CHECK(calls == 2);
    Function<void(int)> empty;
    CHECK(!empty);
    CHECK(empty == nullptr);
    std::function<void(int)> sempty;
    Function<void(int)> wraps_empty = sempty;  // stored as a target, like move_only_function
    CHECK(static_cast<bool>(wraps_empty));
    // reference arguments are forwarded as references
    Function<void(std::string&)> app = [](std::string& s) { s += "x"; };
    std::string s;
    app(s);
    app(s);
    CHECK(s == "xx");
}

TEST_CASE("Scheduler and Simulation accept move-only callables and handlers") {
    Scheduler sched;
    auto p = std::make_unique<int>(5);
    int got = 0;
    REQUIRE(sched.schedule(SimTime::from_us(1), 0, 1, [q = std::move(p), &got] { got = *q; }));
    sched.run_until(SimTime::from_us(2));
    CHECK(got == 5);

    Simulation sim({1, 1});
    auto state = std::make_unique<std::vector<int>>();
    auto* raw = state.get();
    auto m = sim.add_module(0, [st = std::move(state)](Context& ctx, const Message& msg) {
        st->push_back(static_cast<int>(msg.a));
        if (msg.a < 3) (void)ctx.schedule_self(SimTime::from_us(1), Message{0, 0, msg.a + 1, 0, nullptr});
    });
    REQUIRE(m);
    REQUIRE(sim.post(*m, SimTime{}, Message{0, 0, 0, 0, nullptr}));
    REQUIRE(sim.run_until(SimTime::from_ms(1)));
    CHECK(*raw == std::vector<int>{0, 1, 2, 3});
    // a std::function handler still works (copied into the kernel's Function)
    std::function<void(Context&, const Message&)> sf = [](Context&, const Message&) {};
    CHECK(sim.add_module(0, sf));
    CHECK(sim.add_module(0, std::move(sf)));
}
