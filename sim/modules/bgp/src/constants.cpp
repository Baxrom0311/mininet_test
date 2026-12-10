#include "netlab/bgp/constants.hpp"

namespace netlab::bgp {

std::string_view to_string(AddrFamily f) {
    switch (f) {
        case AddrFamily::Ipv4: return "Ipv4";
        case AddrFamily::Vpnv4: return "Vpnv4";
        case AddrFamily::Ipv6: return "Ipv6";
    }
    return "?";
}

std::string_view conn_state_name(ConnState s) {
    switch (s) {
        case ConnState::Idle: return "IDLE";
        case ConnState::Connect: return "CONNECT";
        case ConnState::Active: return "ACTIVE";
        case ConnState::OpenSent: return "OPEN SENT";
        case ConnState::OpenConfirm: return "OPEN CONFIRM";
        case ConnState::Established: return "ESTABLISHED";
    }
    return "?";
}

std::string_view to_string(PacketType t) {
    switch (t) {
        case PacketType::None: return "None";
        case PacketType::Open: return "Open";
        case PacketType::KeepAlive: return "KeepAlive";
        case PacketType::Update: return "Update";
        case PacketType::Notification: return "Notification";
    }
    return "?";
}

std::string_view to_string(TimerType t) {
    switch (t) {
        case TimerType::ConnectRetry: return "ConnectRetry";
        case TimerType::Hold: return "Hold";
        case TimerType::KeepAlive: return "KeepAlive";
        case TimerType::Restart: return "Restart";
    }
    return "?";
}

std::string_view to_string(ErrorCode e) {
    switch (e) {
        case ErrorCode::MessageHeader: return "Message_Header";
        case ErrorCode::OpenMessage: return "Open_Message";
        case ErrorCode::UpdateMessage: return "Update_Message";
        case ErrorCode::HoldTimeExpiry: return "Hold_Time_Expiry";
        case ErrorCode::Fsm: return "FSM";
        case ErrorCode::MaxRetries: return "Max_Retries";
        case ErrorCode::TcpAbort: return "Tcp_Abort";
        case ErrorCode::FastFallover: return "Fast_Fallover";
        case ErrorCode::Cease: return "Cease";
    }
    return "?";
}

std::string_view conn_type_name(ConnType t) {
    switch (t) {
        case ConnType::None: return "NONE";
        case ConnType::Ibgp: return "IBGP";
        case ConnType::Ebgp: return "EBGP";
        case ConnType::ConfedEbgp: return "CONFED_EBGP";
    }
    return "?";
}

std::string_view to_string(PathOrigin o) {
    switch (o) {
        case PathOrigin::Igp: return "IGP";
        case PathOrigin::Egp: return "EGP";
        case PathOrigin::Incomplete: return "INCOMPLETE";
    }
    return "?";
}

std::string_view to_string(PathSegType t) {
    switch (t) {
        case PathSegType::AsSet: return "As_Set";
        case PathSegType::AsSequence: return "As_Sequence";
        case PathSegType::AsConfedSet: return "As_Confed_Set";
        case PathSegType::AsConfedSequence: return "As_Confed_Sequence";
    }
    return "?";
}

std::string_view to_string(TcpConnStatus s) {
    switch (s) {
        case TcpConnStatus::None: return "None";
        case TcpConnStatus::OpenRequested: return "OpenRequested";
        case TcpConnStatus::Established: return "Established";
        case TcpConnStatus::Closed: return "Closed";
        case TcpConnStatus::Aborted: return "Aborted";
        case TcpConnStatus::FinReceived: return "Fin_Received";
    }
    return "?";
}

}  // namespace netlab::bgp
