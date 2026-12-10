#include <format>

#include "netlab/eigrp/config.hpp"
#include "netlab/eigrp/host.hpp"

namespace netlab::eigrp {

std::string_view to_string(Opcode o) {
    switch (o) {
        case Opcode::Invalid: return "Invalid";
        case Opcode::Update: return "Update";
        case Opcode::Query: return "Query";
        case Opcode::Reply: return "Reply";
        case Opcode::Hello: return "Hello";
        case Opcode::IpxSap: return "IPX SAP";
    }
    return "Unknown";
}

std::string_view opcode_article_name(Opcode o) {
    // spec 18.2: the log names the opcode as "an Update" / "a Query" / "a Reply" / "an Unknown".
    switch (o) {
        case Opcode::Update: return "an Update";
        case Opcode::Query: return "a Query";
        case Opcode::Reply: return "a Reply";
        default: return "an Unknown";
    }
}

std::string_view to_string(ExtProtocolId p) {
    switch (p) {
        case ExtProtocolId::Undef: return "Undefined";
        case ExtProtocolId::Igrp: return "IGRP";
        case ExtProtocolId::Eigrp: return "EIGRP";
        case ExtProtocolId::StaticRoute: return "Static Route";
        case ExtProtocolId::Rip: return "RIP";
        case ExtProtocolId::Hello: return "Hello";
        case ExtProtocolId::Ospf: return "OSPF";
        case ExtProtocolId::IsIs: return "IS-IS";
        case ExtProtocolId::Egp: return "EGP";
        case ExtProtocolId::Bgp: return "BGP";
        case ExtProtocolId::ConnLink: return "Connected Link";
    }
    return "Unknown";
}

std::string_view to_string(EventType e) {
    switch (e) {
        case EventType::MsgRcvd: return "Msg_Rcvd";
        case EventType::NodeFail: return "Node_Fail";
        case EventType::NodeRec: return "Node_Rec";
        case EventType::LinkFail: return "Link_Fail";
        case EventType::LinkRec: return "Link_Rec";
        case EventType::Redistr: return "Redistr";
    }
    return "Unknown";
}

std::string_view to_string(AttrKind a) {
    switch (a) {
        case AttrKind::HelloInt: return "Hello Interval";
        case AttrKind::HoldTime: return "Hold Time";
        case AttrKind::SplitHor: return "Split Horizon";
    }
    return "Unknown";
}

std::string_view to_string(AsStat s) {
    switch (s) {
        case AsStat::SentBits: return stat_name::as_sent_bits;
        case AsStat::SentPkts: return stat_name::as_sent_pkts;
        case AsStat::RcvdBits: return stat_name::as_rcvd_bits;
        case AsStat::RcvdPkts: return stat_name::as_rcvd_pkts;
        case AsStat::TableSize: return stat_name::as_table_size;
    }
    return "";
}

std::string as_stat_display_name(AsStat s, std::int32_t as_id) {
    // spec 17.2: the handle is renamed to the BARE statistic name plus the AS id, without the
    // "EIGRP AS." group prefix.
    std::string_view full = to_string(s);
    const std::size_t dot = full.find('.');
    const std::string_view bare = dot == std::string_view::npos ? full : full.substr(dot + 1);
    return std::format("{} [AS {}]", bare, as_id);
}

std::string_view to_string(LogKind k) {
    switch (k) {
        case LogKind::SimEff: return "simulation efficiency";
        case LogKind::StopTimeChange: return "stop time changed";
        case LogKind::IpConfErr: return "IP configuration error";
        case LogKind::IntfTableAttr: return "interface table attribute";
        case LogKind::NoConfForAs: return "no configuration for this AS";
        case LogKind::HelloGreaterThanHold: return "hello interval not smaller than hold time";
        case LogKind::InvalidPassiveInterface: return "invalid passive interface name";
        case LogKind::NegStartTime: return "non-positive start time";
        case LogKind::PktFromUnsuppAs: return "packet from an unsupported AS";
        case LogKind::AsIntfMismatch: return "interface/AS mismatch";
        case LogKind::MsgFromUnknownNeighbour: return "message from an unknown neighbour";
        case LogKind::RouteImportLineError: return "route table import line error";
        case LogKind::RouteImportDiffNetwork: return "route table import from a different network";
        case LogKind::InternalError: return "internal error";
        case LogKind::Error: return "error";
    }
    return "unknown";
}

LogHandleKind handle_of(LogKind k) {
    switch (k) {
        case LogKind::SimEff:
        case LogKind::MsgFromUnknownNeighbour: return LogHandleKind::Results;
        case LogKind::IpConfErr: return LogHandleKind::Conf;
        case LogKind::StopTimeChange:
        case LogKind::IntfTableAttr:
        case LogKind::NoConfForAs:
        case LogKind::HelloGreaterThanHold:
        case LogKind::InvalidPassiveInterface:
        case LogKind::NegStartTime:
        case LogKind::PktFromUnsuppAs: return LogHandleKind::AttrSetting;
        case LogKind::RouteImportLineError:
        case LogKind::RouteImportDiffNetwork: return LogHandleKind::RouteImport;
        case LogKind::AsIntfMismatch: return LogHandleKind::Own;
        case LogKind::InternalError:
        case LogKind::Error: return LogHandleKind::None;
    }
    return LogHandleKind::None;
}

bool once_per_simulation(LogKind k) {
    // spec 18.2: exactly two writers are guarded by a static flag.
    return k == LogKind::SimEff || k == LogKind::MsgFromUnknownNeighbour;
}

std::string_view to_string(ConfigLog l) {
    switch (l) {
        case ConfigLog::IntfTableAttr: return to_string(LogKind::IntfTableAttr);
        case ConfigLog::NoConfForAs: return to_string(LogKind::NoConfForAs);
        case ConfigLog::HelloGreaterThanHold: return to_string(LogKind::HelloGreaterThanHold);
        case ConfigLog::InvalidPassiveName: return to_string(LogKind::InvalidPassiveInterface);
        case ConfigLog::NegStartTime: return to_string(LogKind::NegStartTime);
        case ConfigLog::StopTimeChange: return to_string(LogKind::StopTimeChange);
        case ConfigLog::SimEff: return to_string(LogKind::SimEff);
    }
    return "unknown";
}

}  // namespace netlab::eigrp
