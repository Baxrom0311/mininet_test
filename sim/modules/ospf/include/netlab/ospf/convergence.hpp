#pragma once
// The routing-convergence statistics of spec-ospf.md section 14.5.
//
// The reference model does not compute these itself: it registers with a shared routing-
// convergence package that every one of its routing protocols uses, and then signals one
// "convergence activity" event per LSA installation. The package turns that stream of events
// into two series per router:
//
//   `OSPF.Router Convergence Duration`  one sample per convergence cycle, the length of the cycle
//   `OSPF.Router Convergence Activity`  1 at the start of a cycle, 0 at its end
//
// A cycle opens on the first activity event after a quiet period and closes when no activity has
// been signalled for `tau` seconds -- the "Routing Activity Idle Timer", a simulation attribute
// whose fall-back value is 5 s. The subtlety that makes the number mean something is that the
// event does not carry "now": OSPF signals the time of the *next scheduled SPF calculation*, so a
// cycle's end is the last SPF run the activity caused and not the last LSA that arrived. The
// duration is therefore "from the first LSA installation of this disturbance to the SPF run that
// settles it", which is why the reference's own OSPF example annotation can say that a link
// failure costs about one SPF delay.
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
// Two deliberate differences from the reference, both recorded in sim/docs/ospf.md:
//   * the per-router object is always created, where the reference creates it only when one of
//     the two statistics is actually collected. Ours costs one timer per disturbance and makes
//     the numbers available to a test;
//   * the reference's mid-cycle branch arms the timer at (t + tau) without checking that this is
//     in the future, which is reachable because `t` is a *scheduled* SPF time that a later
//     reschedule can move backwards. Our kernel refuses an event in the past, so we arm at `now`
//     instead, which is the closest legal instant.
//
// The network-level pair (`OSPF.Network Convergence Duration (sec)`, `... Activity`) is NOT
// implemented: it is one object shared by every router in the network, i.e. mutable state touched
// from every partition, which sim/CONTRACT.md's determinism rule does not allow us to copy
// directly (the same reason the LSA sequence counter is per router here). sim/docs/ospf.md
// records it as an open item.
#include <cstdint>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/process/kp.hpp"

namespace netlab::ospf {

struct OspfModuleData;

struct Convergence {
    // "no cycle in progress". The reference uses -1 for the same purpose.
    static constexpr double kIdle = -1.0;

    double tau = 5.0;             // the Routing Activity Idle Timer
    double start_time = kIdle;    // when the open cycle began, or kIdle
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

// Registers the two module-local statistics of spec 14.5 and reads `tau` out of the setup. Safe
// to call more than once.
void convergence_register(OspfModuleData& md);

// One convergence-activity event. `activity_time` is the time the client associates with the
// event; OSPF passes the routing table's next scheduled calculation time.
void convergence_trigger(OspfModuleData& md, SimTime activity_time);

// The idle timer fired: closes the cycle and writes both series. Exposed for the tests.
void convergence_close(OspfModuleData& md);

}  // namespace netlab::ospf
