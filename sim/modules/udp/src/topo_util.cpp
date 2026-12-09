#include "topo_util.hpp"

namespace netlab::udp::detail {

using namespace process::kp;
using process::ObjType;
using process::TopoAssoc;

namespace {
int stream_attr(ObjId stream, std::string_view name) {
    auto v = op_ima_obj_attr_get(stream, name);
    if (!v) return -1;
    if (const auto* i = std::get_if<std::int64_t>(&*v)) return static_cast<int>(*i);
    return -1;
}
}  // namespace

NeighbourStreams neighbour_streams(ObjId self, ObjId peer) {
    NeighbourStreams r;
    const int outs = op_topo_assoc_count(self, TopoAssoc::Out, ObjType::Stream).value_or(0);
    for (int i = 0; i < outs; ++i) {
        auto s = op_topo_assoc(self, TopoAssoc::Out, ObjType::Stream, i);
        if (!s) continue;
        if (op_topo_connect(*s, self).value_or(process::kInvalidObjId) != peer) continue;
        r.out_stream = *s;
        r.out_index = stream_attr(*s, "src stream");
        break;
    }
    const int ins = op_topo_assoc_count(self, TopoAssoc::In, ObjType::Stream).value_or(0);
    for (int i = 0; i < ins; ++i) {
        auto s = op_topo_assoc(self, TopoAssoc::In, ObjType::Stream, i);
        if (!s) continue;
        if (op_topo_connect(*s, self).value_or(process::kInvalidObjId) != peer) continue;
        r.in_stream = *s;
        r.in_index = stream_attr(*s, "dest stream");
        break;
    }
    return r;
}

int out_stream_to(ObjId self, ObjId peer) { return neighbour_streams(self, peer).out_index; }

}  // namespace netlab::udp::detail
