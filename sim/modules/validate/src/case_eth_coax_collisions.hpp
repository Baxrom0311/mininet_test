#pragma once
// The `eth-coax-collisions` validation case: a LOADED shared coaxial Ethernet segment, which is
// the operating point where CSMA/CD actually works (deference, collisions, the truncated binary
// exponential backoff, the jam and the retransmission limit).
//
// It lives in its own translation unit on purpose. `cases.cpp` is edited by several people at
// once, so this case contributes exactly one line to `builtin_cases()` and one line to
// `builtin_runners()`; everything else about it - the model, the operating-point arithmetic and
// the statistics - is here, where it can be reviewed and tested on its own.
#include "netlab/validate/case.hpp"
#include "netlab/validate/runner.hpp"

namespace netlab::validate {

// One of the two operating points of the case, derived from the case parameters. Everything here
// is arithmetic on the declared parameters, with no reference to a measurement, so
// `tests/test_cases.cpp` can recompute the case's own claims from it.
struct CoaxLoadPoint {
    double interval_s = 0;           // mean interarrival of ONE station's Poisson stream
    double frame_bits = 0;           // payload + the 208-bit MAC header (preamble included)
    double frame_time_s = 0;         // frame_bits / rate
    double ifs_s = 0;                // 96 bit times
    double offered_frame_util = 0;   // stations * frame_time / interval       (frames only)
    double offered_channel_util = 0; // stations * (frame_time + ifs) / interval (with the gap)
    double offered_payload_bps = 0;  // payload / interval, ONE station
    double min_delay_s = 0;          // frame_time + one tap spacing: the delay of a frame that
                                     // finds the medium free and never collides
};

// `segment` is 0 for the lightly loaded segment ("a") and 1 for the loaded one ("b").
Result<CoaxLoadPoint> coax_load_point(const Params& p, int segment);

// The node name of station `index` on `segment` ("a0" ... "b5"), which is also the statistic owner
// prefix in the results run directory and the node name in the reference scenario.
std::string coax_station_name(int segment, int index);

// Builds and runs the two-segment model. Registered as the runner "eth-coax-collisions".
Result<RunOutcome> run_eth_coax_collisions(const RunRequest& rq);

// The case definition.
ValidationCase eth_coax_collisions_case();

}  // namespace netlab::validate
