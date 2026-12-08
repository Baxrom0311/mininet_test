#include <catch2/catch_test_macros.hpp>
#include "netlab/core/time.hpp"

using netlab::SimTime;

TEST_CASE("SimTime integral arithmetic is exact") {
    auto a = SimTime::from_us(3) + SimTime::from_ns(500);
    REQUIRE(a.ps() == 3'500'000);
    REQUIRE(SimTime::from_seconds(1.0).ps() == 1'000'000'000'000);
    REQUIRE(SimTime::from_ms(1) > SimTime::from_us(999));
}
