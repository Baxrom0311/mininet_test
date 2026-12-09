#include "netlab/ospf/log.hpp"

#include <algorithm>
#include <format>
#include <utility>

namespace netlab::ospf {

std::string_view to_string(LogCategory c) {
    switch (c) {
        case LogCategory::Protocol: return "Protocol";
        case LogCategory::Configuration: return "Configuration";
        case LogCategory::LowLevel: return "Low-level";
        case LogCategory::Results: return "Results";
    }
    return "?";
}

std::string_view to_string(LogSub s) {
    switch (s) {
        case LogSub::ProtocolError: return "Protocol_Error";
        case LogSub::ProtocolWarning: return "Protocol_Warning";
        case LogSub::LsdbExport: return "LSDB_Export";
        case LogSub::ModelConfigurationError: return "Model_Configuration_Error";
        case LogSub::ModelConfigurationWarning: return "Model_Configuration_Warning";
        case LogSub::KpInvocationError: return "KP_Invocation_Error";
        case LogSub::UnexpectedResults: return "Unexpected_Results";
    }
    return "?";
}

LogCategory category_of(LogSub s) {
    switch (s) {
        case LogSub::ProtocolError:
        case LogSub::ProtocolWarning:
        case LogSub::LsdbExport: return LogCategory::Protocol;
        case LogSub::ModelConfigurationError:
        case LogSub::ModelConfigurationWarning: return LogCategory::Configuration;
        case LogSub::KpInvocationError: return LogCategory::LowLevel;
        case LogSub::UnexpectedResults: return LogCategory::Results;
    }
    return LogCategory::Protocol;
}

void Journal::set_limit(LogSub s, int lim) { limits_[static_cast<std::size_t>(s)] = lim; }
int Journal::limit(LogSub s) const { return limits_[static_cast<std::size_t>(s)]; }

bool Journal::trace(SimTime now, std::string_view tag, std::string text) {
    if (!trace_active(tag)) return false;
    if (traces_.size() >= kTraceCap) {
        ++suppressed_;
        return false;
    }
    traces_.push_back(TraceRecord{now, std::string(tag), std::move(text)});
    return true;
}

bool Journal::log(SimTime now, LogSub sub, std::string_view name, std::string text) {
    const auto i = static_cast<std::size_t>(sub);
    if (limits_[i] >= 0 && written_[i] >= static_cast<std::size_t>(limits_[i])) {
        ++suppressed_;
        return false;
    }
    ++written_[i];
    logs_.push_back(LogRecord{now, category_of(sub), sub, std::string(name), std::move(text)});
    return true;
}

std::size_t Journal::count_log(std::string_view name) const {
    return static_cast<std::size_t>(
        std::count_if(logs_.begin(), logs_.end(), [name](const LogRecord& r) { return r.name == name; }));
}

std::size_t Journal::count_trace(std::string_view tag) const {
    return static_cast<std::size_t>(
        std::count_if(traces_.begin(), traces_.end(), [tag](const TraceRecord& r) { return r.tag == tag; }));
}

void Journal::clear() {
    traces_.clear();
    logs_.clear();
    for (std::size_t& n : written_) n = 0;
    suppressed_ = 0;
}

namespace msg {

std::string interface_state_change(std::string_view addr, InterfaceState from, InterfaceState to) {
    return std::format("Interface ({}) changed states from ({}) to ({})", addr, to_string(from), to_string(to));
}

std::string neighbor_state_change(std::string_view id, NeighborState from, NeighborState to, NeighborEvent e) {
    return std::format("Neighbor ({}) changed states from ({}) to ({}) with event {}", id, to_string(from),
                       to_string(to), to_string(e));
}

std::string interface_event(std::string_view addr, InterfaceState st, InterfaceEvent e) {
    return std::format("On interface {} in state {} invoked event {}", addr, to_string(st), to_string(e));
}

std::string neighbor_event(std::string_view id, NeighborState st, NeighborEvent e) {
    return std::format("On neighbor {} in state {}, invoked event {}", id, to_string(st), to_string(e));
}

std::string lsa_received(std::int32_t seq, int type, std::string_view intf, std::string_view nbr,
                         std::string_view orig) {
    return std::format("LSA ({}) of type {} received on interface {} from neighbor {} originated by router {}", seq,
                       type, intf, nbr, orig);
}

std::string self_originated_received(std::string_view intf) {
    return std::format("Received self-originated LSA on interface {}", intf);
}

std::string network_lsa_originated(std::string_view router, std::int32_t seq, std::string_view net) {
    return std::format("Router {} originates network LSA ({}) for network {}", router, seq, net);
}

std::string network_lsa_suppressed() { return "Network LSA installation suppressed."; }

std::string lsa_flushed(std::int32_t seq, std::string_view area) {
    return std::format("Flushing LSA ({}) out of area ({})", seq, area);
}

std::string lsa_flooded(std::int32_t seq, std::string_view intf, std::string_view router) {
    return std::format("LSA ({}) flooded on interface {} on router {}", seq, intf, router);
}

std::string lsa_retransmitted(std::string_view node, std::string_view intf, std::int32_t seq, std::string_view nbr) {
    return std::format("Node {} on Interface {} retransmits LSA ({}) to neighbor {}", node, intf, seq, nbr);
}

std::string lsa_acknowledged(std::int32_t seq, std::string_view orig, std::string_view nbr) {
    return std::format("LSA ({}) originated by router {}, is acknowledged by neighbor {}", seq, orig, nbr);
}

std::string unicast_message_sent(std::string_view type, std::string_view nbr, std::string_view intf) {
    return std::format("Unicast {} message sent to neighbor {} on interface {}", type, nbr, intf);
}

std::string hello_successive_unicasts(std::size_t n, std::string_view intf) {
    return std::format("Hello message sent as successive unicasts to {} neighbors on interface {}", n, intf);
}

std::string spf_calculation(std::string_view router, std::string_view area) {
    return std::format("Performing SPF calculation for router {}, area {}", router, area);
}

std::string ospf_starting() { return "OSPF now Starting ..."; }

std::string start_time_set(double t) { return std::format("Setting the OSPF start time on this node to {}", t); }

std::string not_yet_active() { return "OSPF not yet active. Dropping received OSPF packet."; }

std::string invalid_interface_state_event(InterfaceEvent e, InterfaceState s, std::string_view addr) {
    return std::format("Invalid state/event combination: Event {} received in state {} in interface {}.",
                       to_string(e), to_string(s), addr);
}

std::string invalid_neighbor_state_event(NeighborEvent e, NeighborState s, std::string_view id) {
    return std::format("Invalid state/event combination: Event {} received in state {} in neighbor {}", to_string(e),
                       to_string(s), id);
}

std::string hello_inconsistent_header() { return "Hello packet received with inconsistent header. Packet will be dropped"; }

std::string hello_inconsistent_mask(std::string_view got, std::string_view mine) {
    return std::format("Hello packet received with inconsistent network mask: {} received on interface mask {}", got,
                       mine);
}

std::string hello_inconsistent_address(std::string_view got, std::string_view mine) {
    return std::format("Hello packet received with inconsistent network address: {} of source mismatch with {}", got,
                       mine);
}

std::string hello_inconsistent_hello_interval(double got, double mine) {
    return std::format("Hello packet received with inconsistent hello interval: {} received on interface with {}",
                       got, mine);
}

std::string hello_inconsistent_dead_interval(double got, double mine) {
    return std::format("Hello packet received with inconsistent dead interval: {} received on interface with {}", got,
                       mine);
}

std::string hello_inconsistent_ext_capability() {
    return "Hello packet received with inconsistent ExternalRoutingCapability for area.";
}

std::string dd_inconsistent_header() {
    return "Database Description packet received with inconsistent header. Packet will be dropped";
}

std::string dd_neighbor_not_found(std::string_view intf) {
    return std::format("Unable to find neighbor for Database Description received on interface {}", intf);
}

std::string lsr_inconsistent_header() {
    return "Link State Request packet received with inconsistent header. Packet will be dropped";
}

std::string lsu_inconsistent_header() {
    return "Link State Update packet received with inconsistent header. Packet will be dropped";
}

std::string lsack_inconsistent_header() {
    // The reference model spells this one "Acknowledgment" and every statistic name
    // "Acknowledgement"; both spellings are reproduced deliberately (spec 15.3).
    return "Link State Acknowledgment packet received with inconsistent header. Packet will be dropped";
}

std::string invalid_lsa_type() { return "Invalid LSA type found."; }

std::string lsa_older_than_database(std::int32_t seq, std::string_view intf) {
    return std::format("Received LSA ({}) on interface {} that is older than database instance.", seq, intf);
}

std::string pkt_header_mismatch(std::string_view rcv_intf, std::string_view src) {
    return std::format("OSPF packet with an inconsistent header received on interface {} from {}", rcv_intf, src);
}

std::string router_id_invalid() { return "No router id could be assigned to this node; its interfaces are ignored."; }

std::string intf_area_id_invalid(std::string_view intf) {
    return std::format("The Area ID of interface {} cannot be parsed.", intf);
}

std::string summary_area_id_invalid(std::string_view area) {
    return std::format("An Area Summarization row names the unknown area {}.", area);
}

std::string loopback_area_not_found(std::string_view addr, std::string_view area) {
    return std::format("Loopback {} names the area {}, which does not exist.", addr, area);
}

std::string router_not_running_ospf() { return "This node has no physical interfaces running OSPF."; }

std::string intf_table_rows_missing() {
    return "The Interface Information table has fewer rows than IP has interfaces; the hard-coded defaults "
           "are used for the missing rows.";
}

std::string sim_eff_enabled() {
    return "OSPF Sim Efficiency is enabled: Hellos and the OSPF timers stop after OSPF Stop Time.";
}

std::string virtual_link_config_error(std::string_view why, std::size_t row) {
    return std::format("Virtual link row {} is inconsistent: {}", row, why);
}

std::string manet_with_v2(std::string_view router, std::string_view intf) {
    return std::format("Router {}: interface {} is of type MANET under an OSPFv2 process; the type is changed to "
                       "point-to-point.",
                       router, intf);
}

std::string nssa_refused(std::string_view area) {
    return std::format("Area {} is configured as an NSSA, which this model does not implement; the configuration is "
                       "refused.",
                       area);
}

std::string too_many_parameters() { return "OSPF has none or too many parameters."; }

}  // namespace msg

}  // namespace netlab::ospf
