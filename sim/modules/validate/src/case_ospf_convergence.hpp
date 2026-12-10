#pragma once
// The `ospf-convergence` validation case and the runner that drives it.
//
// Kept in its own translation unit on purpose: the case definition, the topology table it and the
// reference-side EMA program share, the runner that builds that topology on our own engine, and
// the closed-form costs the tests recompute all belong together, and `cases.cpp` only gains the
// one line that registers the case.
//
// Full justification of every parameter against the reference scenario:
// sim/validation/cases/ospf-convergence.md.
#include <cstddef>
#include <span>
#include <vector>

#include "netlab/validate/case.hpp"
#include "netlab/validate/runner.hpp"

namespace netlab::validate {

// ---- the topology both sides build -------------------------------------------------------------
// Four routers in a square with one diagonal: five point-to-point links, five /24 prefixes, every
// link rate chosen so that the OSPF auto cost floor(1e8 / rate) is an exact small integer and no
// two paths to any prefix tie (an equal-cost tie would make the comparison depend on the
// shortest-path package's tie order, which sim/docs/ospf.md item 1 says is not established).
struct OspfConvLink {
    const char* name;       // the link object's name on the reference side, and ours
    int a;                  // router index 0..3 ("r1".."r4")
    int b;
    int a_if;               // our interface index on router a
    int b_if;               // ... and on router b
    double rate_bps;        // the link's `data rate`
    const char* network;    // the /24 the two interfaces share
    const char* a_address;  // router a's address on it
    const char* b_address;  // router b's address on it
};

inline constexpr std::size_t kOspfConvRouters = 4;
inline constexpr std::size_t kOspfConvLinks = 5;
// The link whose failure is the re-convergence event, by index into ospf_conv_links().
inline constexpr std::size_t kOspfConvFailedLink = 1;  // "l23", r2 <-> r3

std::span<const OspfConvLink> ospf_conv_links();

// floor(reference / rate), clamped into [1, 65535] - the reference model's auto-cost formula
// (spec-ospf.md 9.10). Duplicated here deliberately: a test that recomputed the case's costs by
// calling the ospf module's own function would prove nothing about the formula.
int ospf_conv_auto_cost(double reference_bw_bps, double rate_bps);

// Dijkstra over the topology, with `removed_links` taken out: the shortest-path cost from router
// `from` to every router, in router-index order. An unreachable router gets -1.
std::vector<int> ospf_conv_router_distances(int from, double reference_bw_bps,
                                           std::span<const std::size_t> removed_links);

// The converged OSPF cost from router `from` to every link prefix, in ospf_conv_links() order. A
// prefix that is unreachable gets -1. This is the closed form the case's route statistics are
// compared against and the table the case notes print.
std::vector<int> ospf_conv_costs(int from, double reference_bw_bps,
                                 std::span<const std::size_t> removed_links);

// ---- the case and its runner -------------------------------------------------------------------
ValidationCase ospf_convergence_case();
Result<RunOutcome> run_ospf_convergence(const RunRequest& rq);

}  // namespace netlab::validate
