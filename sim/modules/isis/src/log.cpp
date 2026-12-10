#include "netlab/isis/log.hpp"

#include <algorithm>
#include <format>

#include "netlab/isis/config.hpp"
#include "netlab/process/kp.hpp"

namespace netlab::isis {

using namespace netlab::process;
using namespace netlab::process::kp;

LogCategory category_of(LogHandleId h) {
    switch (h) {
        case LogHandleId::ProtocolError:
        case LogHandleId::ProtocolWarning: return LogCategory::Protocol;
        case LogHandleId::ConfigError:
        case LogHandleId::ConfigWarning: return LogCategory::Configuration;
        case LogHandleId::KpError: return LogCategory::Lowlevel;
        case LogHandleId::ResultsWarning:
        case LogHandleId::PacketDiscard: return LogCategory::Results;
    }
    return LogCategory::Configuration;
}

std::string_view category_name(LogCategory c) {
    switch (c) {
        case LogCategory::Protocol: return "Protocol";
        case LogCategory::Configuration: return "Configuration";
        case LogCategory::Lowlevel: return "Lowlevel";
        case LogCategory::Results: return "Results";
    }
    return "?";
}

std::string_view subclass_name(LogHandleId h) {
    switch (h) {
        case LogHandleId::ProtocolError: return "Protocol_Error";
        case LogHandleId::ProtocolWarning: return "Protocol_Warning";
        case LogHandleId::ConfigError: return "Model_Configuration_Error";
        case LogHandleId::ConfigWarning: return "Model_Configuration_Warning";
        case LogHandleId::KpError: return "KP_Invocation_Error";
        case LogHandleId::ResultsWarning: return "Unexpected_Results";
        case LogHandleId::PacketDiscard: return "Packet_Discards";
    }
    return "?";
}

LogHandleId handle_of(LogKind k) {
    switch (k) {
        case LogKind::NoNetConfigured:
        case LogKind::InvalidNet:
        case LogKind::NetsWithDifferentSystemId: return LogHandleId::ConfigError;
        case LogKind::TooManyNets:
        case LogKind::MisconfiguredInterface:
        case LogKind::MissingInterfaceAttrRow:
        case LogKind::IntfMetricTooLarge:
        case LogKind::NodeFailedAtStart: return LogHandleId::ConfigWarning;
        case LogKind::DiscardPacket: return LogHandleId::PacketDiscard;
    }
    return LogHandleId::ConfigError;
}

std::string_view log_name(LogKind k) {
    switch (k) {
        case LogKind::NoNetConfigured: return "isisnl_no_net_configured";
        case LogKind::InvalidNet: return "isisnl_invalid_net";
        case LogKind::TooManyNets: return "isisnl_too_many_nets";
        case LogKind::NetsWithDifferentSystemId: return "isisnl_nets_with_different_system_id";
        case LogKind::MisconfiguredInterface: return "isisnl_misconfigured_interface";
        case LogKind::MissingInterfaceAttrRow: return "isisnl_missing_interface_attr_row";
        case LogKind::IntfMetricTooLarge: return "isisnl_intf_metric_too_large";
        case LogKind::DiscardPacket: return "isisnl_discard_packet";
        case LogKind::NodeFailedAtStart: return "isisnl_node_failed_at_start";
    }
    return "?";
}

void Logger::init(const SimAttrs& attrs) {
    limits_[static_cast<std::size_t>(LogCategory::Protocol)] = attrs.proto_log_limit;
    limits_[static_cast<std::size_t>(LogCategory::Configuration)] = attrs.conf_log_limit;
    limits_[static_cast<std::size_t>(LogCategory::Lowlevel)] = attrs.low_lev_log_limit;
    limits_[static_cast<std::size_t>(LogCategory::Results)] = attrs.results_log_limit;
    for (std::size_t i = 0; i < kNumLogHandles; ++i) {
        const auto h = static_cast<LogHandleId>(i);
        const LogCategory c = category_of(h);
        auto handle = op_prg_log_handle_create(static_cast<int>(c), category_name(c), subclass_name(h), limits_[static_cast<std::size_t>(c)]);
        if (handle) handles_[i] = *handle;
    }
    created_ = true;
}

int Logger::limit_of(LogCategory c) const { return limits_[static_cast<std::size_t>(c)]; }

bool Logger::would_write(LogKind kind) {
    const LogCategory c = category_of(handle_of(kind));
    const std::size_t n = written_[static_cast<std::size_t>(c)];
    if (limit_of(c) >= 0 && n >= static_cast<std::size_t>(limit_of(c))) {
        ++suppressed_;
        return false;
    }
    return true;
}

void Logger::write(LogKind kind, std::string text) {
    const LogHandleId h = handle_of(kind);
    const LogCategory c = category_of(h);
    std::size_t& n = written_[static_cast<std::size_t>(c)];
    if (limit_of(c) >= 0 && n >= static_cast<std::size_t>(limit_of(c))) {
        ++suppressed_;
        return;
    }
    ++n;
    entries_.push_back(LogEntry{kind, h, text});
    if (created_) (void)op_prg_log_entry_write(handles_[static_cast<std::size_t>(h)], text);
}

std::size_t Logger::count(LogKind k) const {
    return static_cast<std::size_t>(std::count_if(entries_.begin(), entries_.end(),
                                                  [k](const LogEntry& e) { return e.kind == k; }));
}

std::size_t Logger::count(LogHandleId h) const {
    return static_cast<std::size_t>(std::count_if(entries_.begin(), entries_.end(),
                                                  [h](const LogEntry& e) { return e.handle == h; }));
}

void Logger::diagnostic_major(std::string_view text) { (void)op_prg_odb_print_major(text); }
void Logger::diagnostic_minor(std::string_view text) { (void)op_prg_odb_print_minor(text); }

// ---- the eight messages ------------------------------------------------------------------------

void isisnl_no_net_configured(Logger& log, std::string_view node) {
    log.write(LogKind::NoNetConfigured,
              std::format("Node {}: no Network Entity Title is configured, so IS-IS cannot run on this node. "
                          "Set at least one row of IS-IS Parameters > Processes > Process Parameters > "
                          "Network Entity Titles to an area id, a system id and the selector 00, "
                          "for example 49.0001.1111.1111.1111.00.",
                          node));
}

void isisnl_invalid_net(Logger& log, std::string_view node, std::string_view net) {
    log.write(LogKind::InvalidNet,
              std::format("Node {}: the Network Entity Title \"{}\" cannot be parsed and is ignored. A NET is an "
                          "area id of 1 to 16 bytes, then the system id of System ID Length bytes, then the "
                          "selector 00, written as hexadecimal digits with optional dots.",
                          node, net));
}

void isisnl_too_many_nets(Logger& log, std::string_view node, std::size_t num, std::size_t max) {
    log.write(LogKind::TooManyNets,
              std::format("Node {}: {} Network Entity Titles are configured but Maximum Area Addresses is {}, so "
                          "only the first {} are used. Either remove the surplus rows or raise Maximum Area "
                          "Addresses on every router of the area.",
                          node, num, max, max));
}

void isisnl_nets_with_different_system_id(Logger& log, std::string_view node, std::string_view net1,
                                          std::string_view net2, std::size_t id_str_len) {
    log.write(LogKind::NetsWithDifferentSystemId,
              std::format("Node {}: the Network Entity Titles \"{}\" and \"{}\" do not share a system id. A router "
                          "has exactly one system id ({} hexadecimal characters); the one from the first NET is "
                          "used and the other NET's system id is ignored.",
                          node, net1, net2, id_str_len));
}

void isisnl_misconfigured_interface(Logger& log, std::string_view node, std::string_view iface, Level circuit_type,
                                    Level system_type) {
    log.write(LogKind::MisconfiguredInterface,
              std::format("Node {}: interface {} has Circuit Type {} but the system runs {}, so the interface is "
                          "skipped and IS-IS does not run on it.",
                          node, iface, level_attr_name(circuit_type), level_attr_name(system_type)));
}

void isisnl_missing_interface_attr_row(Logger& log, std::string_view node, std::string_view iface) {
    log.write(LogKind::MissingInterfaceAttrRow,
              std::format("Node {}: interface {} has IS-IS enabled in its Routing Protocol(s) but there is no "
                          "matching row in IS-IS Parameters > Interface Information, so the interface is skipped.",
                          node, iface));
}

void isisnl_intf_metric_too_large(Logger& log, std::string_view node, std::string_view iface, Level level,
                                  std::uint64_t configured, std::uint32_t max) {
    log.write(LogKind::IntfMetricTooLarge,
              std::format("Node {}: interface {} has a {} metric of {}, which is larger than the maximum {} the "
                          "configured Metric Style allows; the metric is clamped to {}.",
                          node, iface, level_attr_name(level), configured, max, max));
}

void isisnl_node_failed_at_start(Logger& log, std::string_view node) {
    log.write(LogKind::NodeFailedAtStart,
              std::format("Node {}: the node is failed at the IS-IS start time, so IS-IS never starts on it. The "
                          "failure and recovery interrupts are still disabled at that point, so the recovery "
                          "interrupt that would start IS-IS is never delivered and the node stays silent for the "
                          "whole run. Recover the node before the IS-IS start time, or raise Start Time.",
                          node));
}

void isisnl_discard_packet(Logger& log, std::string_view node, const PduHeader& header, std::string_view reason) {
    // The only writer with a per-packet caller, so the only one whose message is worth not
    // building past the limit; the other seven fire at most once per configuration row.
    if (!log.would_write(LogKind::DiscardPacket)) return;
    log.write(LogKind::DiscardPacket,
              std::format("Node {}: an IS-IS PDU was discarded: {}. Header: type {}, header length {}, system id "
                          "length {}, maximum area addresses {}.",
                          node, reason, to_string(header.pdu_type), header.header_len, header.id_length,
                          header.max_area_addrs));
}

}  // namespace netlab::isis
