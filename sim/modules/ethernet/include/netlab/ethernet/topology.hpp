#pragma once
// Small topology helpers the Ethernet processes share: which module sits behind a stream, is a
// module a transceiver, what did a process publish in the registry. They are the equivalent of
// the `op_topo_*` walks the studied models do at initialisation.
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/process/kp.hpp"
#include "netlab/process/module.hpp"

namespace netlab::ethernet {

using process::ObjId;

struct StreamRef {
    int index = -1;
    ObjId module = process::kInvalidObjId;
};

// Streams of `module` (by stream index); empty when the module is unknown.
std::vector<StreamRef> out_streams_of(ObjId module);
std::vector<StreamRef> in_streams_of(ObjId module);

// Value of the module attribute "transceiver" ("tx", "rx", "bus tx", "bus rx") or "".
std::string transceiver_kind(ObjId module);
bool is_transceiver(ObjId module);

// First out/in stream whose peer module is (not) a transceiver.
std::optional<StreamRef> out_stream_to_transceiver(ObjId module);
std::optional<StreamRef> in_stream_from_transceiver(ObjId module);
std::optional<StreamRef> out_stream_to_peer(ObjId module);   // first non-transceiver peer
std::optional<StreamRef> in_stream_from_peer(ObjId module);

// Node of a module.
ObjId node_of(ObjId module);
// Does `node` host a process that published `protocol = <protocol>`?
bool node_has_protocol(ObjId node, std::string_view protocol);
// The far-end receiver of a transmitter ("peer rx"), or kInvalidObjId.
ObjId peer_receiver_of(ObjId transmitter);
// The module a receiver delivers to (its output stream 0 peer).
ObjId module_behind_receiver(ObjId receiver);

}  // namespace netlab::ethernet
