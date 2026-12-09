#pragma once
// Stream bookkeeping helpers used by both the udp and the tpal process models.
#include "netlab/process/kp.hpp"
#include "netlab/process/types.hpp"

namespace netlab::udp::detail {

using process::ObjId;

struct NeighbourStreams {
    int in_index = -1;   // input stream index at `self` fed by `peer`
    int out_index = -1;  // output stream index of `self` towards `peer`
    ObjId out_stream = process::kInvalidObjId;
    ObjId in_stream = process::kInvalidObjId;
    bool found() const { return in_index >= 0 || out_index >= 0; }
};

// The pair of packet streams between two modules of one node, by the stream objects' own
// `src stream` / `dest stream` attributes.
NeighbourStreams neighbour_streams(ObjId self, ObjId peer);

// The output stream index of `self` that reaches `peer`, or -1.
int out_stream_to(ObjId self, ObjId peer);

}  // namespace netlab::udp::detail
