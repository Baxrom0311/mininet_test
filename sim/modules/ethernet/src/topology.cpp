#include "netlab/ethernet/topology.hpp"

namespace netlab::ethernet {

using namespace process::kp;

std::vector<StreamRef> out_streams_of(ObjId module) {
    std::vector<StreamRef> out;
    auto m = op_kp_module_of(module);
    if (!m) return out;
    const auto& streams = (*m)->out_streams();
    for (std::size_t i = 0; i < streams.size(); ++i) {
        if (streams[i].dest_module == process::kInvalidObjId) continue;
        out.push_back(StreamRef{static_cast<int>(i), streams[i].dest_module});
    }
    return out;
}

std::vector<StreamRef> in_streams_of(ObjId module) {
    std::vector<StreamRef> out;
    auto m = op_kp_module_of(module);
    if (!m) return out;
    const auto& streams = (*m)->in_streams();
    for (std::size_t i = 0; i < streams.size(); ++i) {
        if (streams[i].src_module == process::kInvalidObjId) continue;
        out.push_back(StreamRef{static_cast<int>(i), streams[i].src_module});
    }
    return out;
}

std::string transceiver_kind(ObjId module) {
    std::string v;
    if (auto r = op_ima_obj_attr_get(module, "transceiver", v); !r) return {};
    return v;
}

bool is_transceiver(ObjId module) { return !transceiver_kind(module).empty(); }

std::optional<StreamRef> out_stream_to_transceiver(ObjId module) {
    for (const StreamRef& s : out_streams_of(module))
        if (is_transceiver(s.module)) return s;
    return std::nullopt;
}

std::optional<StreamRef> in_stream_from_transceiver(ObjId module) {
    for (const StreamRef& s : in_streams_of(module))
        if (is_transceiver(s.module)) return s;
    return std::nullopt;
}

std::optional<StreamRef> out_stream_to_peer(ObjId module) {
    for (const StreamRef& s : out_streams_of(module))
        if (!is_transceiver(s.module)) return s;
    return std::nullopt;
}

std::optional<StreamRef> in_stream_from_peer(ObjId module) {
    for (const StreamRef& s : in_streams_of(module))
        if (!is_transceiver(s.module)) return s;
    return std::nullopt;
}

ObjId node_of(ObjId module) {
    auto p = op_id_parent(module);
    return p ? *p : process::kInvalidObjId;
}

bool node_has_protocol(ObjId node, std::string_view protocol) {
    auto* net = op_kp_network();
    if (!net || node == process::kInvalidObjId) return false;
    auto found = net->registry().discover(node, "", {{"protocol", process::AttrValue{std::string(protocol)}}});
    return !found.empty();
}

ObjId peer_receiver_of(ObjId transmitter) {
    std::int64_t v = -1;
    if (auto r = op_ima_obj_attr_get(transmitter, "peer rx", v); !r) return process::kInvalidObjId;
    if (v < 0) return process::kInvalidObjId;
    return static_cast<ObjId>(v);
}

ObjId module_behind_receiver(ObjId receiver) {
    if (receiver == process::kInvalidObjId) return process::kInvalidObjId;
    auto s = out_stream_to_peer(receiver);
    return s ? s->module : process::kInvalidObjId;
}

}  // namespace netlab::ethernet
