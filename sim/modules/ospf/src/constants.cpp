#include "netlab/ospf/constants.hpp"

namespace netlab::ospf {

std::string_view to_string(MsgType t) {
    switch (t) {
        case MsgType::Hello: return "Hello";
        case MsgType::DbaseDesc: return "Database Description";
        case MsgType::LsRequest: return "Link State Request";
        case MsgType::LsUpdate: return "Link State Update";
        case MsgType::LsAck: return "Link State Acknowledgement";
    }
    return "?";
}

std::string_view to_string(InterfaceType t) {
    switch (t) {
        case InterfaceType::PtToPt: return "Point To Point";
        case InterfaceType::Broadcast: return "Broadcast";
        case InterfaceType::NonBroadcast: return "Non-Broadcast";
        case InterfaceType::PtToMultiPt: return "Point To Multipoint";
        case InterfaceType::Manet: return "MANET";
        case InterfaceType::VirtualLink: return "Virtual Link";
    }
    return "?";
}

std::string_view to_string(InterfaceState s) {
    switch (s) {
        case InterfaceState::Down: return "Down";
        case InterfaceState::Loopback: return "Loopback";
        case InterfaceState::Waiting: return "Waiting";
        case InterfaceState::PtToPt: return "Point-to-Point";
        case InterfaceState::DrOther: return "DR Other";
        case InterfaceState::Backup: return "Backup";
        case InterfaceState::Dr: return "DR";
    }
    return "?";
}

std::string_view to_string(InterfaceEvent e) {
    switch (e) {
        case InterfaceEvent::IntfUp: return "Intf_Up";
        case InterfaceEvent::Wait: return "Wait";
        case InterfaceEvent::BkupSeen: return "Bkup_Seen";
        case InterfaceEvent::NbrChange: return "Nbr_Change";
        case InterfaceEvent::LoopInd: return "Loop_Ind";
        case InterfaceEvent::UnloopInd: return "Unloop_Ind";
        case InterfaceEvent::IntfDown: return "Intf_Down";
    }
    return "?";
}

std::string_view to_string(NeighborState s) {
    switch (s) {
        case NeighborState::Down: return "Down";
        case NeighborState::Attempt: return "Attempt";
        case NeighborState::Init: return "Init";
        case NeighborState::TwoWay: return "2-Way";
        case NeighborState::ExStart: return "ExStart";
        case NeighborState::Exchange: return "Exchange";
        case NeighborState::Loading: return "Loading";
        case NeighborState::Full: return "Full";
    }
    return "?";
}

std::string_view to_string(NeighborEvent e) {
    switch (e) {
        case NeighborEvent::HelloRcvd: return "Hello_Rcvd";
        case NeighborEvent::Start: return "Start";
        case NeighborEvent::TwoWayRcvd: return "Two_Way_Rcvd";
        case NeighborEvent::NegDone: return "Neg_Done";
        case NeighborEvent::ExchgDone: return "Exchg_Done";
        case NeighborEvent::BadLsReq: return "Bad_Ls_Req";
        case NeighborEvent::LoadDone: return "Load_Done";
        case NeighborEvent::AdjOk: return "Adj_OK";
        case NeighborEvent::SeqNumMismatch: return "Seq_Num_Mismatch";
        case NeighborEvent::OneWayRcvd: return "One_Way_Rcvd";
        case NeighborEvent::KillNbr: return "Kill_Nbr";
        case NeighborEvent::InactiveTimer: return "Inactive_Timer";
        case NeighborEvent::LlDown: return "Ll_Down";
    }
    return "?";
}

std::string_view to_string(AreaType t) {
    switch (t) {
        case AreaType::Normal: return "Normal";
        case AreaType::Stub: return "Stub Area";
        case AreaType::TotallyStub: return "Totally Stub Area";
    }
    return "?";
}

std::string_view to_string(LsaType t) {
    switch (t) {
        case LsaType::RouterLinks: return "Router Links";
        case LsaType::NetworkLinks: return "Network Links";
        case LsaType::NetworkSummaryLinks: return "Network Summary Links";
        case LsaType::AsbrSummaryLinks: return "ASBR Summary Links";
        case LsaType::AsExternalLinks: return "AS External Links";
    }
    return "?";
}

bool lsa_type_valid_v2(int t) { return t >= 1 && t <= 5; }

std::string_view to_string(RouterLinkType t) {
    switch (t) {
        case RouterLinkType::PointToPoint: return "Point-To-Point";
        case RouterLinkType::TransitNet: return "Transit Net";
        case RouterLinkType::StubNet: return "Stub Net";
        case RouterLinkType::VirtualLink: return "Virtual Link";
    }
    return "?";
}

std::string_view to_string(ExternalMetricType t) {
    switch (t) {
        case ExternalMetricType::Type1: return "External Type 1";
        case ExternalMetricType::Type2: return "External Type 2";
    }
    return "?";
}

std::string_view to_string(RouteDestType t) {
    switch (t) {
        case RouteDestType::Invalid: return "Invalid";
        case RouteDestType::Network: return "Network";
        case RouteDestType::Abr: return "ABR";
        case RouteDestType::Asbr: return "ASBR";
    }
    return "?";
}

std::string_view to_string(PathType t) {
    switch (t) {
        case PathType::IntraArea: return "Intra-Area";
        case PathType::InterArea: return "Inter-Area";
        case PathType::Type1External: return "Type 1 External";
        case PathType::Type2External: return "Type 2 External";
    }
    return "?";
}

std::string_view to_string(NodeType t) {
    switch (t) {
        case NodeType::Router: return "Router";
        case NodeType::TransitNet: return "Transit Net";
        case NodeType::StubNet: return "Stub Net";
        case NodeType::All: return "All";
    }
    return "?";
}

}  // namespace netlab::ospf
