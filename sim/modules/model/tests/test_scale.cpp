#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <iostream>

#include "test_helpers.hpp"

using namespace netlab::model;

TEST_CASE("5000-node generated topology loads in well under 100 ms", "[model][scale]") {
    const Model m = nlmtest::make_big_model(5000, 50);
    REQUIRE(m.nodes.size() == 5000);
    REQUIRE(m.links.size() == 10000);

    auto t0 = std::chrono::steady_clock::now();
    auto bytes = write(m);
    const double write_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    REQUIRE(bytes.has_value());

    double best = 1e9, worst = 0;
    for (int i = 0; i < 7; ++i) {
        auto s = std::chrono::steady_clock::now();
        auto r = load(*bytes);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - s).count();
        REQUIRE(r.has_value());
        REQUIRE(r->nodes.size() == 5000);
        best = std::min(best, ms);
        worst = std::max(worst, ms);
    }
    std::cerr << "[model.scale] 5000 nodes / 10000 links: file " << bytes->size() << " bytes, write " << write_ms
              << " ms, load best " << best << " ms worst " << worst << " ms\n";
    // Requirement: well under 100 ms. Plain/optimised builds are checked against that directly; under
    // a sanitizer every memory access is instrumented, so only a loose bound applies. ASan is ~20x
    // slower here; TSAN instruments every load and store too and was measured at 87..114 ms on an
    // otherwise busy 32-core server, i.e. right at the uninstrumented limit, so it needs the same
    // loose bound or this check fails whenever the machine is loaded.
#if defined(NETLAB_SCALE_SANITIZED)
#error "NETLAB_SCALE_SANITIZED must not be defined externally"
#endif
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define NETLAB_SCALE_SANITIZED 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define NETLAB_SCALE_SANITIZED 1
#endif
#endif
#if defined(NETLAB_SCALE_SANITIZED)
    constexpr double kLimitMs = 300.0;
#else
    constexpr double kLimitMs = 100.0;
#endif
    CHECK(best < kLimitMs);
}
