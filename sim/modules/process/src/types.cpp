#include "netlab/process/types.hpp"

#include <limits>

namespace netlab::process {

std::string_view to_string(ObjType t) {
    switch (t) {
        case ObjType::Invalid: return "invalid";
        case ObjType::Network: return "network";
        case ObjType::Node: return "node";
        case ObjType::Processor: return "processor";
        case ObjType::Queue: return "queue";
        case ObjType::Stream: return "stream";
        case ObjType::Statwire: return "statwire";
        case ObjType::Subqueue: return "subqueue";
        case ObjType::Generic: return "generic";
        case ObjType::NodeMobile: return "node_mob";
        case ObjType::NodeSat: return "node_sat";
        case ObjType::SubnetFix: return "subnet_fix";
        case ObjType::SubnetMobile: return "subnet_mob";
        case ObjType::SubnetSat: return "subnet_sat";
        case ObjType::LinkSimplex: return "lksimp";
        case ObjType::LinkDuplex: return "lkdup";
        case ObjType::LinkBus: return "lkbus";
        case ObjType::LinkTap: return "lktap";
        case ObjType::PtTx: return "pttx";
        case ObjType::PtRx: return "ptrx";
        case ObjType::PtTxCh: return "pttxch";
        case ObjType::PtRxCh: return "ptrxch";
        case ObjType::RaTx: return "ratx";
        case ObjType::RaRx: return "rarx";
        case ObjType::RaTxCh: return "ratxch";
        case ObjType::RaRxCh: return "rarxch";
        case ObjType::BusTx: return "butx";
        case ObjType::BusRx: return "burx";
        case ObjType::BusTxCh: return "butxch";
        case ObjType::BusRxCh: return "burxch";
        case ObjType::Antenna: return "ant";
        case ObjType::Compound: return "comp";
        case ObjType::Path: return "path";
        case ObjType::DemandFlow: return "demand_flow";
        case ObjType::DemandConn: return "demand_conn";
        case ObjType::WDomain: return "wdomain";
    }
    return "?";
}

std::string_view to_string(IntrptType t) {
    switch (t) {
        case IntrptType::Invalid: return "invalid";
        case IntrptType::BeginSim: return "begsim";
        case IntrptType::EndSim: return "endsim";
        case IntrptType::Stream: return "stream";
        case IntrptType::Self: return "self";
        case IntrptType::Remote: return "remote";
        case IntrptType::Process: return "process";
        case IntrptType::Stat: return "stat";
        case IntrptType::Access: return "access";
        case IntrptType::Fail: return "fail";
        case IntrptType::Recover: return "recover";
        case IntrptType::Regular: return "regular";
        case IntrptType::Procedure: return "procedure";
        case IntrptType::Mcast: return "mcast";
    }
    return "?";
}

std::string_view to_string(KpError e) {
    switch (e) {
        case KpError::Unimplemented: return "unimplemented";
        case KpError::NoContext: return "no process context";
        case KpError::InvalidArgument: return "invalid argument";
        case KpError::InvalidObject: return "invalid object";
        case KpError::InvalidStream: return "invalid stream";
        case KpError::EmptyStream: return "empty stream";
        case KpError::InvalidSubqueue: return "invalid subqueue";
        case KpError::QueueFull: return "queue full";
        case KpError::InvalidHandle: return "invalid handle";
        case KpError::InvalidProcess: return "invalid process";
        case KpError::InvalidStat: return "invalid statistic";
        case KpError::InvalidFormat: return "invalid format";
        case KpError::NotFound: return "not found";
        case KpError::TypeMismatch: return "type mismatch";
        case KpError::Kernel: return "kernel refused";
        case KpError::CrossPartition: return "cross-partition delivery";
        case KpError::WrongInterrupt: return "wrong interrupt type";
        case KpError::SimEnded: return "simulation ended";
        case KpError::Reentrant: return "process already executing";
        case KpError::FsmError: return "fsm error";
        case KpError::Running: return "simulation running";
        case KpError::Duplicate: return "duplicate";
        case KpError::Disabled: return "module disabled";
    }
    return "?";
}

std::uint64_t capacity_from_attr(double v) {
    if (!(v >= 0) || v >= kInfiniteDouble) return std::numeric_limits<std::uint64_t>::max();  // unlimited
    if (v >= 1.8446744073709552e19) return std::numeric_limits<std::uint64_t>::max();
    return static_cast<std::uint64_t>(v);
}

std::string_view to_string(FailMode m) {
    switch (m) {
        case FailMode::Disabled: return "disabled";
        case FailMode::LocalOnly: return "local only";
        case FailMode::NetworkWide: return "network wide";
    }
    return "disabled";
}

std::optional<FailMode> fail_mode_from(std::string_view s) {
    if (s == "disabled") return FailMode::Disabled;
    if (s == "local only") return FailMode::LocalOnly;
    if (s == "network wide") return FailMode::NetworkWide;
    return std::nullopt;
}

std::string_view to_string(QStat s) {
    switch (s) {
        case QStat::PkSize: return "pksize";
        case QStat::BitSize: return "bitsize";
        case QStat::PkSizeMax: return "pksize_max";
        case QStat::BitSizeMax: return "bitsize_max";
        case QStat::PkSizeAvg: return "pksize_avg";
        case QStat::BitSizeAvg: return "bitsize_avg";
        case QStat::Overflows: return "overflows";
        case QStat::Underflows: return "underflows";
        case QStat::Delay: return "delay";
        case QStat::DelayMax: return "delay_max";
        case QStat::FreePkSize: return "free_pksize";
        case QStat::FreeBitSize: return "free_bitsize";
        case QStat::Util: return "util";
        case QStat::PkInserted: return "pk_inserted";
        case QStat::PkRemoved: return "pk_removed";
        case QStat::BitsInserted: return "bits_inserted";
        case QStat::BitsRemoved: return "bits_removed";
    }
    return "?";
}

}  // namespace netlab::process
