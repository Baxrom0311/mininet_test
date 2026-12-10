#pragma once
// The `rip-convergence` validation case and its runner, in their own translation unit.
//
// Several branches add cases at the same time, so this case keeps its definition out of
// `cases.cpp` (which gains exactly one line) and out of `runner.cpp` (which gains exactly one
// registration line). Everything else about the case - the topology, the addressing, the
// statistics, the derived routing-table numbers - lives here.
//
// What the case is, in one paragraph: five pure serial routers in a line, RIP on every connected
// interface with the reference model's own defaults, one link broken mid-run, and the converged
// routing tables plus the steady-state RIP traffic compared against the same scenario in the
// reference simulator. See `sim/validation/cases/rip-convergence.md`.
#include <string>
#include <string_view>

#include "netlab/validate/case.hpp"
#include "netlab/validate/runner.hpp"

namespace netlab::validate {

// The case definition (added to builtin_cases()).
ValidationCase rip_convergence_case();

// The runner (registered in builtin_runners() under the name "rip-convergence").
Result<RunOutcome> run_rip_convergence(const RunRequest& rq);

// ---- the arithmetic the case and its tests share -----------------------------------------------
// Kept out of the case body so that `tests/test_cases.cpp` can recompute every declared number
// from the parameters instead of trusting the reference file (the rule section 4 of
// sim/docs/validation.md states for every analytic reference).

// Which of the three tables a derived routing-table number is read out of. The tag is also the
// reference staging file's `#@snapshot`, so the two sides name the same instant.
enum class RipSnapshot {
    PreBreak,   // "pre-break": converged, before the link fails
    Poisoned,   // "poisoned":  after the triggered updates have landed, before the flush timers
    PostBreak,  // "post-break": the final table at the end of the run
};
std::string_view rip_snapshot_tag(RipSnapshot s);

// The statistic key of a derived routing-table number: the FIB metric router `r` holds for the
// prefix of link `link` (1-based, as the addressing names it), in one of the three snapshots.
// Absent routes are reported as kRipAbsentMetric.
std::string rip_fib_metric_key(std::size_t router, std::size_t link, RipSnapshot snap);
// The dotted prefix of link `link` (1-based): 192.0.<link-1>.0/24. The reference numbers its
// links from zero; see dotted() in case_rip_convergence.cpp.
std::string rip_link_prefix(std::size_t link);

// The one statistic of this case that is NOT exact: the instant a router's table reached the
// converged state, i.e. the latest install time over the routes RIP owns in it. It is random on
// both sides and the two simulators share no random stream, so it is compared as a distribution
// over the seeds and not seed by seed. The name is shared with the reference-side mapping
// (RtableTimeMapping in netlab/validate/opnet_rtable.hpp), which reads the same reduction out of
// the reference's own `InsertTime` column; the snapshot tag in it is what ties the two together.
inline constexpr std::string_view kRipConvergenceTimeStat = "Harness.RIP convergence time (pre-break)";
// The same reduction read at the `poisoned` snapshot. There it is a different quantity: the
// routes RIP owns in that table are the POISONED ones, installed at metric 16 when the triggered
// update carrying the break arrived, so the latest install time is the instant the router heard
// about the break. That is the re-convergence time, and it is the same reduction of the same
// column on both sides - see sim/validation/cases/rip-convergence.md.
inline constexpr std::string_view kRipPoisonTimeStat = "Harness.RIP convergence time (poisoned)";
// Their statistic keys for router `router`.
std::string rip_convergence_time_key(std::size_t router);
std::string rip_poison_time_key(std::size_t router);

// What a missing route reads as. It has to be a number, because the harness compares numbers, and
// it has to be outside the metric range 0..15 so that "no route" can never be confused with a
// real metric. -1 is what the reference's own `Metric` column can never hold.
inline constexpr double kRipAbsentMetric = -1.0;

// What a poisoned route reads as: RIP's infinity, which is a real value of the reference's own
// `RouteMetric` column and must NOT be confused with kRipAbsentMetric. The difference between
// the two is the whole content of the `poisoned` snapshot: 16 is "the table still holds this
// prefix and knows it is unreachable", -1 is "the table does not hold this prefix at all".
inline constexpr double kRipPoisonMetric = 16.0;

// Closed form for the metric of the link-`link` prefix at router `router` in a line of `routers`
// routers, before the break: 0 on the two routers the link joins, otherwise the hop distance.
// Returns kRipAbsentMetric when the prefix is unreachable (which cannot happen pre-break).
double rip_metric_pre_break(std::size_t routers, std::size_t router, std::size_t link);
// The same after link `broken` (1-based) has failed, i.e. in the partitioned line. A prefix on
// the far side of the break, and the broken link's own prefix, are kRipAbsentMetric: the
// connected route of a failed interface leaves the forwarding table, and a poisoned learned route
// is flushed.
double rip_metric_post_break(std::size_t routers, std::size_t router, std::size_t link,
                             std::size_t broken);
// The same in the `poisoned` snapshot, which is the state the break propagates INTO before the
// flush timers clear it. MEASURED 2026-12-10 on the reference side and a closed form:
//  * a connected prefix is 0, except the failed link's own, whose connected route leaves the
//    table the moment the interface goes down (so it is absent at BOTH of its routers);
//  * a prefix on the router's own side of the partition keeps its pre-break hop count;
//  * a prefix the router can no longer reach is kRipPoisonMetric (16) at every router that
//    LEARNED about the break from a triggered update, and absent at the two routers that
//    DETECTED the failure themselves - those delete the routes learned on the dead interface
//    instead of poisoning their own table.
double rip_metric_poisoned(std::size_t routers, std::size_t router, std::size_t link,
                           std::size_t broken);
// Number of RIP route-table entries router `router` holds in the post-break steady state. Under
// split horizon with poison reverse every entry is advertised (poisoned or not), so this is also
// the number of route entries in each message the router sends, and the message is
// 32 + 160 * entries bits (spec-rip.md 6.1).
std::size_t rip_table_entries_post_break(std::size_t routers, std::size_t router, std::size_t broken);
// Number of interfaces router `router` sources an update on. A failed interface is NOT excluded:
// `rip_link_fail` poisons the routes learned on the interface and leaves its operational mode
// Active, so the router keeps broadcasting on a dead link (spec-rip.md 13.3).
std::size_t rip_active_interfaces(std::size_t routers, std::size_t router);
// Whether router `router` LEARNS of the break from a triggered update rather than detecting it
// itself. The two routers that own an end of the broken link are the detectors; everyone else
// hears about it, installs metric 16 and therefore has a re-convergence instant to publish.
bool rip_hears_poison(std::size_t routers, std::size_t router, std::size_t broken);
// Number of interfaces router `router` can still RECEIVE an update on after the break.
std::size_t rip_live_interfaces(std::size_t routers, std::size_t router, std::size_t broken);
// Bits one update round puts on the wire across the whole network, and bits one round delivers.
double rip_round_bits_sent(std::size_t routers, std::size_t broken);
double rip_round_bits_received(std::size_t routers, std::size_t broken);

}  // namespace netlab::validate
