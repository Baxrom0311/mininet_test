// The arithmetic of the `ospf-convergence` case: the auto-cost formula, the converged cost to
// every prefix from every router before and after the link failure, and that no two paths tie
// anywhere - because the shortest-path package's tie order is not established
// (sim/docs/ospf.md item 1) and a tie would make the comparison depend on it.
//
// The table below is written out by hand, independently of ospf_conv_costs(), so the case's own
// Dijkstra and the derivation in sim/validation/cases/ospf-convergence.md check each other.
#include <algorithm>
#include <array>
#include <span>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "case_ospf_convergence.hpp"

using namespace netlab;
using namespace netlab::validate;

namespace {

constexpr double kRefBw = 1e8;

// Costs by hand. Link order is l12, l23, l34, l41, l13; -1 means "no route".
//
// Link costs: l12 = 10, l23 = 16, l34 = 20, l41 = 50, l13 = 40.
//
// Intact, router distances: from r1 r2=10 r3=26 r4=46; from r2 r1=10 r3=16 r4=36;
// from r3 r1=26 r2=16 r4=20; from r4 r1=46 r2=36 r3=20.
constexpr std::array<std::array<int, 5>, 4> kIntact = {{
    /* r1 */ {{10, 26, 46, 50, 40}},
    /* r2 */ {{10, 16, 36, 60, 50}},
    /* r3 */ {{26, 16, 20, 70, 40}},
    /* r4 */ {{46, 36, 20, 50, 60}},
}};

// After l23 fails, router distances: from r1 r2=10 r3=40 r4=50; from r2 r1=10 r3=50 r4=60;
// from r3 r1=40 r2=50 r4=20; from r4 r1=50 r2=60 r3=20.
//
// (r3's cost to the l41 prefix is 70 and not 90: the prefix hangs off BOTH r4 and r1, and r4 is
// 20 away where r1 is 40, so the cheaper attachment wins. Writing 90 here first is what this
// hand-written table is for - it disagreed with the case's own Dijkstra and the Dijkstra was
// right.)
constexpr std::array<std::array<int, 5>, 4> kBroken = {{
    /* r1 */ {{10, -1, 60, 50, 40}},
    /* r2 */ {{10, -1, 70, 60, 50}},
    /* r3 */ {{50, -1, 20, 70, 40}},
    /* r4 */ {{60, -1, 20, 50, 60}},
}};

}  // namespace

TEST_CASE("ospf-convergence: the auto cost of every link rate is an exact small integer",
          "[validate][ospf]") {
    const auto links = ospf_conv_links();
    REQUIRE(links.size() == kOspfConvLinks);
    const std::array<int, kOspfConvLinks> expect = {10, 16, 20, 50, 40};
    for (std::size_t i = 0; i < links.size(); ++i) {
        INFO(links[i].name << " at " << links[i].rate_bps << " bit/s");
        // The cost really is a division without a remainder, which is what makes the comparison
        // with the reference exact instead of "within a rounding".
        CHECK(kRefBw / links[i].rate_bps == static_cast<double>(expect[i]));
        CHECK(ospf_conv_auto_cost(kRefBw, links[i].rate_bps) == expect[i]);
    }
    // The formula's two clamps, which this case never reaches but the reference model applies.
    CHECK(ospf_conv_auto_cost(kRefBw, 1e9) == 1);       // floor would be 0
    CHECK(ospf_conv_auto_cost(kRefBw, 1.0) == 65535);   // floor would be 1e8
    CHECK(ospf_conv_auto_cost(kRefBw, 0.0) == 1);       // an unknown bandwidth
}

TEST_CASE("ospf-convergence: the converged cost table matches the hand-written one",
          "[validate][ospf]") {
    for (int from = 0; from < static_cast<int>(kOspfConvRouters); ++from) {
        INFO("from r" << from + 1);
        const std::vector<int> intact = ospf_conv_costs(from, kRefBw, {});
        REQUIRE(intact.size() == kOspfConvLinks);
        for (std::size_t l = 0; l < kOspfConvLinks; ++l) {
            INFO("intact, prefix of " << ospf_conv_links()[l].name);
            CHECK(intact[l] == kIntact[static_cast<std::size_t>(from)][l]);
        }
        const std::array<std::size_t, 1> removed = {kOspfConvFailedLink};
        const std::vector<int> broken = ospf_conv_costs(from, kRefBw, removed);
        REQUIRE(broken.size() == kOspfConvLinks);
        for (std::size_t l = 0; l < kOspfConvLinks; ++l) {
            INFO("after the failure, prefix of " << ospf_conv_links()[l].name);
            CHECK(broken[l] == kBroken[static_cast<std::size_t>(from)][l]);
        }
    }
}

TEST_CASE("ospf-convergence: the failed link's prefix is the only one withdrawn",
          "[validate][ospf]") {
    const std::array<std::size_t, 1> removed = {kOspfConvFailedLink};
    for (int from = 0; from < static_cast<int>(kOspfConvRouters); ++from) {
        const std::vector<int> broken = ospf_conv_costs(from, kRefBw, removed);
        std::size_t reachable = 0;
        for (std::size_t l = 0; l < broken.size(); ++l) {
            if (broken[l] >= 0) ++reachable;
            CHECK((broken[l] < 0) == (l == kOspfConvFailedLink));
        }
        CHECK(reachable == kOspfConvLinks - 1);
    }
}

TEST_CASE("ospf-convergence: nothing in this topology ties", "[validate][ospf]") {
    // Two kinds of tie would make a compared number depend on the tie order of the shortest-path
    // package, which sim/docs/ospf.md item 1 records as a choice of ours and not a measured fact:
    //
    //   * two routes into one router of equal cost - the shortest-path tree itself is ambiguous;
    //   * a prefix whose two attachment routers are equally far away - the installed next hop is.
    //
    // Neither exists here, intact or after the failure, and that is a property of the chosen link
    // rates rather than luck, so it is asserted rather than described.
    const auto links = ospf_conv_links();
    const std::vector<std::vector<std::size_t>> cases = {{}, {kOspfConvFailedLink}};
    for (const std::vector<std::size_t>& skip : cases) {
        INFO(std::string(skip.empty() ? "intact" : "after the failure"));
        for (int from = 0; from < static_cast<int>(kOspfConvRouters); ++from) {
            INFO("from r" << from + 1);
            const std::vector<int> d = ospf_conv_router_distances(from, kRefBw, skip);
            REQUIRE(d.size() == kOspfConvRouters);
            // No ambiguous shortest-path tree: for every destination, at most one incident link
            // achieves the minimum.
            for (std::size_t v = 0; v < kOspfConvRouters; ++v) {
                if (d[v] < 0 || static_cast<int>(v) == from) continue;
                std::size_t winners = 0;
                for (std::size_t l = 0; l < links.size(); ++l) {
                    if (std::find(skip.begin(), skip.end(), l) != skip.end()) continue;
                    const auto a = static_cast<std::size_t>(links[l].a);
                    const auto b = static_cast<std::size_t>(links[l].b);
                    const std::size_t other = a == v ? b : (b == v ? a : kOspfConvRouters);
                    if (other == kOspfConvRouters || d[other] < 0) continue;
                    if (d[other] + ospf_conv_auto_cost(kRefBw, links[l].rate_bps) == d[v]) ++winners;
                }
                INFO("destination r" << v + 1 << " at cost " << d[v]);
                CHECK(winners == 1);
            }
            // No prefix with two equally distant attachment routers.
            for (std::size_t l = 0; l < links.size(); ++l) {
                if (std::find(skip.begin(), skip.end(), l) != skip.end()) continue;
                const int da = d[static_cast<std::size_t>(links[l].a)];
                const int db = d[static_cast<std::size_t>(links[l].b)];
                INFO("prefix of " << links[l].name << ": " << da << " vs " << db);
                CHECK(da != db);
            }
        }
    }
}
