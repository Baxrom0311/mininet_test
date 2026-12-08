#include "netlab/process/types.hpp"

namespace netlab::process {

std::string_view to_string(Errc e) {
    switch (e) {
        case Errc::invalid_argument: return "invalid_argument";
        case Errc::invalid_object: return "invalid_object";
        case Errc::invalid_process: return "invalid_process";
        case Errc::invalid_handle: return "invalid_handle";
        case Errc::not_connected: return "not_connected";
        case Errc::out_of_range: return "out_of_range";
        case Errc::capacity_exceeded: return "capacity_exceeded";
        case Errc::past_time: return "past_time";
        case Errc::no_context: return "no_context";
        case Errc::partition: return "partition";
        case Errc::transition: return "transition";
        case Errc::livelock: return "livelock";
        case Errc::unimplemented: return "unimplemented";
        case Errc::kernel: return "kernel";
        case Errc::io: return "io";
    }
    return "?";
}

std::string_view to_string(IntrptType t) {
    switch (t) {
        case IntrptType::Recover: return "recover";
        case IntrptType::Fail: return "fail";
        case IntrptType::Procedure: return "procedure";
        case IntrptType::Self: return "self";
        case IntrptType::Strm: return "strm";
        case IntrptType::Regular: return "regular";
        case IntrptType::Stat: return "stat";
        case IntrptType::Remote: return "remote";
        case IntrptType::Begsim: return "begsim";
        case IntrptType::Endsim: return "endsim";
        case IntrptType::Access: return "access";
        case IntrptType::Mcast: return "mcast";
        case IntrptType::Process: return "process";
        case IntrptType::Invalid: return "invalid";
    }
    return "?";
}

std::string_view to_string(ObjType t) {
    switch (t) {
        case ObjType::SubnetFix: return "subnet";
        case ObjType::NodeFix: return "node";
        case ObjType::Proc: return "processor";
        case ObjType::Queue: return "queue";
        case ObjType::Strm: return "stream";
        case ObjType::Statwire: return "statwire";
        case ObjType::Subq: return "subqueue";
        case ObjType::Invalid: return "invalid";
    }
    return "?";
}

}  // namespace netlab::process
