// The arithmetic of the `ospf-convergence` case: the auto-cost formula, the converged cost to
// every prefix from every router before and after the link failure, and that no two paths tie
// anywhere - because the shortest-path package's tie order is not established
// (sim/docs/ospf.md item 1) and a tie would make the comparison depend on it.
//
// Then, at the end of the file, the REFERENCE simulator's own measured side of the same table:
// the addresses it gave every interface and the costs its exported routing tables carry, keyed by
// prefix. That half exists because the case's literals were once a different address map from the
// reference's while the notes claimed they were the same - the costs still agreed, because they
// were in fact matched by link, and only a comparison keyed by prefix catches it.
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

// ---- the reference side's own addresses and costs, read off its exported routing tables --------
//
// The case claims that a prefix NAMES THE SAME NETWORK on both sides, and that the eight
// OSPF-learned costs in the reference's exported tables agree with this case's Dijkstra. Both
// claims are about the address map, and the map is not derivable: the reference auto-addresses,
// and it does NOT number the subnets in link order. So the map below is quoted from the
// measurement (the `Direct` rows of the reference's exported tables, keyed by outgoing interface,
// identical in all ten runs) and this test is what keeps our own literals equal to it. Written out
// by hand on purpose: a test that read the same table the runner reads would prove nothing.
//
// Provenance of every number here: sim/validation/cases/ospf-convergence.md, sections "Addresses"
// and "The converged routing tables, read off the reference side".
namespace {

struct RefDirect {
    int router;           // 0..3
    int iface;            // our interface index on that router; the export calls it IF(4 + i)
    const char* network;  // the /24 the reference gave the link
    const char* address;  // the address the reference gave this interface
};

constexpr std::array<RefDirect, 10> kRefDirect = {{
    {0, 0, "192.0.0.0", "192.0.0.1"},
    {0, 1, "192.0.1.0", "192.0.1.1"},
    {0, 2, "192.0.2.0", "192.0.2.1"},
    {1, 0, "192.0.0.0", "192.0.0.2"},
    {1, 1, "192.0.3.0", "192.0.3.1"},
    {2, 0, "192.0.3.0", "192.0.3.2"},
    {2, 1, "192.0.4.0", "192.0.4.1"},
    {2, 2, "192.0.2.0", "192.0.2.2"},
    {3, 0, "192.0.4.0", "192.0.4.2"},
    {3, 1, "192.0.1.0", "192.0.1.2"},
}};

// The eight OSPF-learned rows of the reference's tables after the failure, keyed BY PREFIX -
// which is how a reader would re-do the comparison, and the keying that caught our own literals
// naming different links from the reference's.
struct RefOspfRoute {
    int router;
    const char* network;
    int metric;
};
constexpr std::array<RefOspfRoute, 8> kRefOspfRoutes = {{
    {0, "192.0.4.0", 60},
    {1, "192.0.1.0", 60},
    {1, "192.0.2.0", 50},
    {1, "192.0.4.0", 70},
    {2, "192.0.0.0", 50},
    {2, "192.0.1.0", 70},
    {3, "192.0.0.0", 60},
    {3, "192.0.2.0", 60},
}};

// The prefix of the failed link, absent from every router's table in every run.
constexpr const char* kWithdrawnNetwork = "192.0.3.0";

}  // namespace

TEST_CASE("ospf-convergence: our interface addresses are the reference's own, interface by interface",
          "[validate][ospf]") {
    const auto links = ospf_conv_links();
    for (const RefDirect& d : kRefDirect) {
        INFO("r" << d.router + 1 << " IF" << d.iface << " should be " << d.address << " on " << d.network);
        const OspfConvLink* found = nullptr;
        const char* ours = nullptr;
        for (const OspfConvLink& l : links) {
            if (l.a == d.router && l.a_if == d.iface) {
                found = &l;
                ours = l.a_address;
            }
            if (l.b == d.router && l.b_if == d.iface) {
                found = &l;
                ours = l.b_address;
            }
        }
        REQUIRE(found != nullptr);
        CHECK(std::string(found->network) == d.network);
        CHECK(std::string(ours) == d.address);
    }
    // ... and no interface of ours is left over: those ten rows are the whole network.
    CHECK(2 * links.size() == kRefDirect.size());
}

TEST_CASE("ospf-convergence: the reference's eight OSPF costs, matched by prefix", "[validate][ospf]") {
    const auto links = ospf_conv_links();
    const std::array<std::size_t, 1> removed = {kOspfConvFailedLink};
    const auto network_index = [&](const char* net) {
        for (std::size_t l = 0; l < links.size(); ++l)
            if (std::string(links[l].network) == net) return l;
        return links.size();
    };
    // The failed link really is the one whose prefix the reference withdrew.
    REQUIRE(network_index(kWithdrawnNetwork) == kOspfConvFailedLink);
    for (const RefOspfRoute& r : kRefOspfRoutes) {
        const std::size_t l = network_index(r.network);
        INFO("r" << r.router + 1 << " -> " << r.network << " ("
                 << (l < links.size() ? links[l].name : "no such prefix") << ") should cost " << r.metric);
        REQUIRE(l < links.size());
        const std::vector<int> costs = ospf_conv_costs(r.router, kRefBw, removed);
        REQUIRE(costs.size() == kOspfConvLinks);
        CHECK(costs[l] == r.metric);
    }
    // Every router: exactly the remote prefixes the reference lists and no others. A prefix the
    // reference reaches and we do not (or the other way round) would otherwise hide behind the
    // eight rows that do agree.
    for (int from = 0; from < static_cast<int>(kOspfConvRouters); ++from) {
        const std::vector<int> costs = ospf_conv_costs(from, kRefBw, removed);
        for (std::size_t l = 0; l < links.size(); ++l) {
            const bool ours_has = costs[l] >= 0 && links[l].a != from && links[l].b != from;
            bool ref_has = false;
            for (const RefOspfRoute& r : kRefOspfRoutes)
                if (r.router == from && std::string(r.network) == links[l].network) ref_has = true;
            INFO("r" << from + 1 << " prefix " << links[l].network << " (" << links[l].name << ")");
            CHECK(ours_has == ref_has);
        }
    }
}

// The same table before the failure. MEASURED by one extra reference run at -duration 100.005 s,
// which is the only way to see the fifth subnet at all: the link fails at 120 s and its prefix is
// withdrawn from every table the 240 s runs export, so those ten tables cannot say what the
// reference called it or what it cost. Ten OSPF-learned rows, a second exact comparison in a
// second topology state.
namespace {

constexpr std::array<RefOspfRoute, 10> kRefOspfRoutesIntact = {{
    {0, "192.0.3.0", 26},
    {0, "192.0.4.0", 46},
    {1, "192.0.1.0", 60},
    {1, "192.0.2.0", 50},
    {1, "192.0.4.0", 36},
    {2, "192.0.0.0", 26},
    {2, "192.0.1.0", 70},
    {3, "192.0.0.0", 46},
    {3, "192.0.2.0", 60},
    {3, "192.0.3.0", 36},
}};

}  // namespace

TEST_CASE("ospf-convergence: the reference's ten intact OSPF costs, matched by prefix",
          "[validate][ospf]") {
    const auto links = ospf_conv_links();
    const auto network_index = [&](const char* net) {
        for (std::size_t l = 0; l < links.size(); ++l)
            if (std::string(links[l].network) == net) return l;
        return links.size();
    };
    for (const RefOspfRoute& r : kRefOspfRoutesIntact) {
        const std::size_t l = network_index(r.network);
        INFO("intact: r" << r.router + 1 << " -> " << r.network << " ("
                         << (l < links.size() ? links[l].name : "no such prefix") << ") should cost "
                         << r.metric);
        REQUIRE(l < links.size());
        const std::vector<int> costs = ospf_conv_costs(r.router, kRefBw, {});
        CHECK(costs[l] == r.metric);
    }
    // Intact, every router learns the three prefixes it is not attached to, and the reference
    // lists exactly those: 4 x 3 = 12 rows, less the two of r1's and ... no: each router has
    // either three or two interfaces, so it learns two or three prefixes. The ten rows above are
    // the whole set, which this checks rather than assumes.
    std::size_t expected = 0;
    for (int from = 0; from < static_cast<int>(kOspfConvRouters); ++from)
        for (std::size_t l = 0; l < links.size(); ++l)
            if (links[l].a != from && links[l].b != from) ++expected;
    CHECK(expected == kRefOspfRoutesIntact.size());
}
