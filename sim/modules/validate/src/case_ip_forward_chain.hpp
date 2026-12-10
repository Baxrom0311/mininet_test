#pragma once
// Case `ip-forward-chain`: multi-hop IP forwarding over a chain of statically routed routers.
//
// The case definition and its runner live together in `case_ip_forward_chain.cpp` because they are
// one statement: the runner builds exactly the topology the case's parameter table describes, and
// a parameter that moved in one without the other would silently compare two different scenarios.
// `cases.cpp` only names the case (one call in `builtin_cases()`) and `runner.cpp` only names the
// runner (one call in `builtin_runners()`), so several agents can extend those two files at once.
//
// Everything about the case - every parameter, every statistic, why each number is what it is, and
// where the two simulators cannot be made to correspond - is in
// `sim/validation/cases/ip-forward-chain.md`.
#include "netlab/validate/case.hpp"
#include "netlab/validate/runner.hpp"

namespace netlab::validate {

// The case. Same name the pending placeholder in `cases.cpp` had, so enabling it changes no line
// of `builtin_cases()`.
ValidationCase ip_forward_chain();

// Its runner, registered as "ip-forward-chain" in `builtin_runners()`.
Result<RunOutcome> run_ip_forward_chain(const RunRequest& rq);

// The closed-form values the case is checked against, recomputed from the parameters alone. The
// reference file carries the same numbers and `tests/test_cases.cpp` re-derives them here, so a
// hand-edited `analytic.ref` cannot drift away from the derivation.
struct IpChainClosedForm {
    double routers = 0;            // transit nodes between the two hosts
    double links = 0;              // routers + 1
    double dgram_bits = 0;         // payload + IP header, i.e. the datagram IP hands down
    double frame_bits = 0;         // dgram_bits + the 56-bit PPP header: what goes on the wire
    double transmission_s = 0;     // frame_bits / link_rate, per link
    double per_link_s = 0;         // propagation + transmission, per link
    double router_service_s = 0;   // 1 / forwarding_rate, per router
    double end_to_end_s = 0;       // links * per_link + routers * router_service
    double packet_rate = 0;        // 1 / interval
    double sink_bits_per_s = 0;    // payload_bits / interval (the payload, header stripped)
    double hops = 0;               // kHopStatBase - ttl at delivery = routers + 1
    double link_utilisation = 0;   // dgram_bits / interval / link_rate
};

IpChainClosedForm ip_forward_chain_closed_form(const Params& p);

}  // namespace netlab::validate
