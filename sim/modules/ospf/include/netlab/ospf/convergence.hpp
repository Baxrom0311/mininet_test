#pragma once
// The routing-convergence statistics of spec-ospf.md section 14.5.
//
// The machinery moved to `netlab::ip` on 2026-12-18 (finding R1): the reference's package is one
// shared thing every routing protocol registers with, and rip.md and eigrp.md each claimed it
// "has no equivalent" while this module had one. See `netlab/ip/convergence.hpp` for the
// semantics, the two deliberate differences and why the network-level pair is not implemented.
//
// What stays here is OSPF's own part: which statistics the object is registered under, where
// `tau` comes from, and the fact that OSPF signals the routing table's NEXT SCHEDULED SPF TIME
// rather than `now` -- which is what makes its duration mean "from the first LSA installation of
// this disturbance to the SPF run that settles it", and is why the reference's own annotation can
// say a link failure costs about one SPF delay. RIP and EIGRP, having no SPF, pass `now`.
#include "netlab/core/time.hpp"
#include "netlab/ip/convergence.hpp"

namespace netlab::ospf {

struct OspfModuleData;

using Convergence = netlab::ip::Convergence;

// Registers the two module-local statistics of spec 14.5 and reads `tau` out of the setup. Safe
// to call more than once.
void convergence_register(OspfModuleData& md);

// One convergence-activity event. `activity_time` is the time the client associates with the
// event; OSPF passes the routing table's next scheduled calculation time.
void convergence_trigger(OspfModuleData& md, SimTime activity_time);

// The idle timer fired: closes the cycle and writes both series. Exposed for the tests.
void convergence_close(OspfModuleData& md);

}  // namespace netlab::ospf
