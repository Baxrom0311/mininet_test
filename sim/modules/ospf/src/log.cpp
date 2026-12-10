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

// Every text below is this project's own wording. The reference model's own diagnostic sentences
// are its expression, not its interface, and the clean-room rule of sim/CONTRACT.md forbids
// reproducing them; what a reader or a test may rely on is the stable machine-readable name each
// entry carries (the `ospf_warn` name and the `ospf_trace` tag), never the prose. Spec 15.2 and
// 15.4 describe what each entry reports.

std::string interface_state_change(std::string_view addr, InterfaceState from, InterfaceState to) {
    return std::format("interface {}: operational state {} -> {}", addr, to_string(from), to_string(to));
}

std::string neighbor_state_change(std::string_view id, NeighborState from, NeighborState to, NeighborEvent e) {
    return std::format("neighbour {}: state {} -> {}, driven by event {}", id, to_string(from), to_string(to),
                       to_string(e));
}

std::string interface_event(std::string_view addr, InterfaceState st, InterfaceEvent e) {
    return std::format("interface {} is invoked with event {} while in state {}", addr, to_string(e),
                       to_string(st));
}

std::string neighbor_event(std::string_view id, NeighborState st, NeighborEvent e) {
    return std::format("neighbour {} is invoked with event {} while in state {}", id, to_string(e), to_string(st));
}

std::string lsa_received(std::int32_t seq, int type, std::string_view intf, std::string_view nbr,
                         std::string_view orig) {
    return std::format("advertisement seq {} (type {}) arrived over interface {} from neighbour {}; it was "
                       "originated by router {}",
                       seq, type, intf, nbr, orig);
}

std::string self_originated_received(std::string_view intf) {
    return std::format("one of our own advertisements came back over interface {}", intf);
}

std::string network_lsa_originated(std::string_view router, std::int32_t seq, std::string_view net) {
    return std::format("router {} builds network advertisement seq {} for segment {}", router, seq, net);
}

std::string network_lsa_suppressed() { return "the network advertisement was not installed"; }

std::string lsa_flushed(std::int32_t seq, std::string_view area) {
    return std::format("advertisement seq {} is withdrawn from area {}", seq, area);
}

std::string lsa_flooded(std::int32_t seq, std::string_view intf, std::string_view router) {
    return std::format("router {} sends advertisement seq {} out of interface {}", router, seq, intf);
}

std::string lsa_retransmitted(std::string_view node, std::string_view intf, std::int32_t seq, std::string_view nbr) {
    return std::format("node {} resends advertisement seq {} to neighbour {} over interface {}", node, seq, nbr,
                       intf);
}

std::string lsa_acknowledged(std::int32_t seq, std::string_view orig, std::string_view nbr) {
    return std::format("neighbour {} has acknowledged advertisement seq {}, originated by router {}", nbr, seq,
                       orig);
}

std::string unicast_message_sent(std::string_view type, std::string_view nbr, std::string_view intf) {
    return std::format("a {} message was unicast to neighbour {} over interface {}", type, nbr, intf);
}

std::string hello_successive_unicasts(std::size_t n, std::string_view intf) {
    return std::format("the Hello of interface {} went out as {} separate unicasts", intf, n);
}

std::string spf_calculation(std::string_view router, std::string_view area) {
    return std::format("router {} recomputes the shortest-path tree of area {}", router, area);
}

std::string ospf_starting() { return "OSPF begins operating on this node"; }

std::string start_time_set(double t) { return std::format("this node will start OSPF at {} s", t); }

std::string not_yet_active() {
    return "an OSPF packet arrived before this node started OSPF, and is discarded";
}

std::string invalid_interface_state_event(InterfaceEvent e, InterfaceState s, std::string_view addr) {
    return std::format("interface {}: event {} has no meaning in state {}, and is ignored", addr, to_string(e),
                       to_string(s));
}

std::string invalid_neighbor_state_event(NeighborEvent e, NeighborState s, std::string_view id) {
    return std::format("neighbour {}: event {} has no meaning in state {}, and is ignored", id, to_string(e),
                       to_string(s));
}

std::string hello_inconsistent_header() {
    return "Hello discarded: its header does not match the receiving interface";
}

std::string hello_inconsistent_mask(std::string_view got, std::string_view mine) {
    return std::format("Hello discarded: it carries network mask {} while this interface uses {}", got, mine);
}

std::string hello_inconsistent_address(std::string_view got, std::string_view mine) {
    return std::format("Hello discarded: its source {} is not on this interface's network {}", got, mine);
}

std::string hello_inconsistent_hello_interval(double got, double mine) {
    return std::format("Hello discarded: it advertises a hello interval of {} s against this interface's {} s",
                       got, mine);
}

std::string hello_inconsistent_dead_interval(double got, double mine) {
    return std::format("Hello discarded: it advertises a dead interval of {} s against this interface's {} s", got,
                       mine);
}

std::string hello_inconsistent_ext_capability() {
    return "Hello discarded: its E bit disagrees with this area's external-routing setting";
}

std::string hello_lls_on_non_manet() {
    return "Hello discarded: it carries the L bit but the receiving interface is not a MANET interface";
}

std::string hello_lls_missing_on_manet() {
    return "Hello discarded: it carries no L bit although the receiving interface is a MANET interface";
}

std::string dd_inconsistent_header() {
    return "Database Description discarded: its header does not match the receiving interface";
}

std::string dd_neighbor_not_found(std::string_view intf) {
    return std::format("Database Description discarded: no neighbour of interface {} owns it", intf);
}

std::string lsr_inconsistent_header() {
    return "Link State Request discarded: its header does not match the receiving interface";
}

std::string lsu_inconsistent_header() {
    return "Link State Update discarded: its header does not match the receiving interface";
}

std::string lsack_inconsistent_header() {
    return "Link State Acknowledgement discarded: its header does not match the receiving interface";
}

std::string invalid_lsa_type() {
    return "advertisement skipped: its type is outside the five types OSPFv2 defines";
}

std::string packet_decode_failed(std::string_view kind) {
    return std::format("a {} packet could not be decoded and was discarded whole", kind);
}

std::string unknown_lsa_type_in_dd() {
    return "a Database Description listed an advertisement whose type is outside the five types OSPFv2 defines";
}

std::string self_orig_unknown_type() {
    return "one of our own advertisements came back with a type this model does not know";
}

std::string lsa_older_than_database(std::int32_t seq, std::string_view intf) {
    return std::format("advertisement seq {} from interface {} is staler than the instance already in the "
                       "database",
                       seq, intf);
}

std::string pkt_header_mismatch(std::string_view rcv_intf, std::string_view src) {
    return std::format("an OSPF packet from {} does not agree with receiving interface {}, and is discarded",
                       rcv_intf, src);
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

std::string too_many_parameters() { return "The OSPF Parameters attribute must hold exactly one row."; }

}  // namespace msg

}  // namespace netlab::ospf
