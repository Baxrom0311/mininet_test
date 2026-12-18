#pragma once
// The shared routing-convergence package: the reference's `utilities/oms/oms_routing_convergence`.
//
// Every routing protocol of the reference registers with ONE package and signals "convergence
// activity" events into it; the package turns that stream of events into two series per router:
//
//   `<PROTO>.Router Convergence Duration`  one sample per convergence cycle, the cycle's length
//   `<PROTO>.Router Convergence Activity`  1 at the start of a cycle, 0 at its end
//
// A cycle opens on the first activity event after a quiet period and closes when no activity has
// been signalled for `tau` seconds -- the "Routing Activity Idle Timer", a simulation attribute
// whose fall-back value is 5 s (`oms_routing_convergence.ex.c:86`).
//
// **The trigger writes no sample at all.** `oms_routing_convergence_event_trigger` (:391-504)
// opens a cycle and arms a call interrupt at `now + tau`, re-arming on each later trigger but
// never earlier than the pending one. All three `op_stat_write_t` calls in the file are inside
// `_timer_expiry` (:506-592). Mistaking the trigger for a write site is what finding R1 was.
//
// `activity_time` is the time the CLIENT associates with the event, and the clients differ:
// OSPF passes the routing table's next scheduled SPF time, so a cycle's end is the SPF run that
// settles the disturbance rather than the last LSA that arrived -- which is what makes its
// duration mean "from the first installation to the run that settles it". RIP and EIGRP have no
// SPF and pass `op_sim_time()` (`rip_v3.pr.c:881`, `:1048`, `:1860`, `:5179`;
// `eigrp_as.pr.c:2047`, `:2132`).
//
// Behaviour reproduced here (our own implementation; the package's source is not copied):
//
//   trigger(t):
//     idle      -> cancel any stale timer; arm at (t + tau) if that is still in the future,
//                  otherwise at (now + tau); remember `now` as the start of the cycle
//     in a cycle-> if a timer is pending and is due before (t + tau), cancel it and re-arm at
//                  (t + tau); if it is due at or after (t + tau), leave it alone (a later timer
//                  is never replaced by an earlier one)
//   expiry at `now`:
//     duration = now - tau - start, written at (now - tau); the activity series gets 1 at
//     `start` and 0 at (now - tau); the object goes idle again.
//
// Two deliberate differences from the reference:
//   * the per-router object is always created, where the reference creates it only when one of
//     the two statistics is actually collected. Ours costs one timer per disturbance and makes
//     the numbers available to a test. (That gate is `op_stat_valid`, which we do not have --
//     finding K5/U1.)
//   * the reference's mid-cycle branch arms the timer at (t + tau) without checking that this is
//     in the future, which is reachable because `t` can be a *scheduled* time that a later
//     reschedule moves backwards. Our kernel refuses an event in the past, so we arm at `now`
//     instead, which is the closest legal instant.
//
// The NETWORK-level pair is not implemented. The reference forwards every trigger to a parent
// object keyed on subnet 0 that runs the same machinery network-wide, i.e. mutable state touched
// from every partition, which sim/CONTRACT.md's determinism rule does not allow us to copy
// directly -- the same reason the OSPF LSA sequence counter is per router here. Recorded as an
// open item in each protocol's document.
//
// Moved here from `netlab::ospf` on 2026-12-18 while closing R1: rip.md and eigrp.md each claimed
// the package "has no equivalent", when it had one in this tree, with a test, in another module.
#include <cstdint>
#include <string_view>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/process/kp.hpp"

namespace netlab::ip {

struct Convergence {
    // "no cycle in progress". The reference uses -1 for the same purpose.
    static constexpr double kIdle = -1.0;

    double tau = 5.0;             // the Routing Activity Idle Timer
    double start_time = kIdle;    // when the open cycle began, or kIdle
    // The same instant exactly. The reference computes the duration as
    // `current_time - OmsI_Convergence_Timer - start_convg_time` in doubles
    // (`oms_routing_convergence.ex.c:536-537`) and does not clamp it, so an isolated disturbance
    // comes out at a few ulps either side of zero -- we measured -8.9e-16 on EIGRP's discovery
    // cycle. Our clock is exact int64 picoseconds, so doing the subtraction in SimTime gives the
    // number the reference MEANS with no rounding at all. That also keeps the sign of a duration
    // from depending on float rounding, which sim/CONTRACT.md's determinism rule makes a real
    // concern rather than a cosmetic one. `start_time` is kept as the idle sentinel.
    SimTime start{};
    process::Evhandle pending{};  // the idle timer
    process::Stathandle duration{};
    process::Stathandle activity{};
    bool registered = false;

    // Diagnostics the tests read; never used for a decision.
    std::vector<double> durations;
    std::vector<double> starts;
    std::uint64_t cycles = 0;

    bool idle() const { return start_time == kIdle; }
};

// `tau`, read the way the package itself reads it: `oms_routing_convergence.ex.c:188-199` takes
// the "Routing Activity Idle Timer" simulation attribute if it exists and otherwise keeps the
// static fall-back of 5.0 (:86). The reference reads it once into a file-static; we read it on
// each registration instead, which is once per module and avoids a mutable global that every
// partition would touch. A protocol with its own configured copy (OSPF reads the same attribute
// into its setup) passes that to `convergence_register` directly.
inline constexpr double kConvergenceTauDefault = 5.0;
double convergence_tau();

// Registers the two module-local statistics under the caller's own names and takes `tau` from the
// caller's setup. Safe to call more than once.
void convergence_register(Convergence& c, double tau, std::string_view duration_stat,
                          std::string_view activity_stat);

// One convergence-activity event, at the time the client associates with it.
void convergence_trigger(Convergence& c, SimTime activity_time);

// The idle timer fired: closes the cycle and writes both series. Exposed for the tests.
void convergence_close(Convergence& c);

}  // namespace netlab::ip
