#pragma once
// Case `udp-app-throughput`: one application's traffic carried end to end by UDP over IP across
// a router. Kept in its own translation unit - `cases.cpp` and `runner.cpp` gain one line each -
// because the scenario is the largest of the catalogue (five module layers on each host) and
// several agents edit those two files at once.
#include "netlab/apps/config.hpp"
#include "netlab/validate/case.hpp"
#include "netlab/validate/runner.hpp"

namespace netlab::validate {

// The case definition (data only).
ValidationCase udp_app_throughput();

// The runner registered as "udp-app-throughput" in builtin_runners().
Result<RunOutcome> run_udp_app_throughput(const RunRequest& rq);

// ---- the case's own arithmetic, so the tests and the analytic reference share one source ------
//
// Every number below is derived from the case parameters alone; nothing here is measured. The
// derivation is argued in sim/validation/cases/udp-app-throughput.md.
struct UdpAppExpect {
    double frame_bytes = 0;     // the application frame the video source produces
    double frame_interval_s = 0;
    double app_bytes_per_s = 0;  // frame_bytes / interval
    double app_packets_per_s = 0;
    double udp_bytes_per_s = 0;  // (frame_bytes + 8) / interval, the UDP header included
    double udp_packets_per_s = 0;
    double wire_bits = 0;        // the frame the reference's Ethernet MAC puts on the link
    double hop_latency_s = 0;    // wire_bits / link rate + propagation
    double e2e_delay_s = 0;      // 2 hops + the router's forwarding time
};

// `params` are the case's `model.params`; a missing key takes the shipped default.
UdpAppExpect udp_app_expectations(const Params& params);

// Longer than any run, in seconds. The reverse stream's interarrival (so the called party sends
// one frame at session establishment and never again) and both `Duration` fields of the profile
// take this value, which is what the reference generator writes for all three.
constexpr double kUdpAppLongerThanAnyRunS = 1e6;
constexpr double kUdpAppReverseInterarrivalS = kUdpAppLongerThanAnyRunS;

// ---- the one application definition the scenario configures ------------------------------------
//
// Factored out of the runner so that the tests can assert on the four distribution strings that
// have to correspond to the reference scenario's own, and on the one rule the reference's
// configuration parser applies to them (MEASURED: a frame size written as the exact text of a
// zero constant makes the whole application undefined on that side - see the case notes).
// `e` is `udp_app_expectations(case.model.params)`.
apps::AppDefinition udp_app_video_definition(const UdpAppExpect& e);

}  // namespace netlab::validate
