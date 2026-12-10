#pragma once
// Notification-log entries, warnings and the trace lines of the OSPF model
// (spec-ospf.md section 15).
//
// The reference model gates every trace line on `op_prg_odb_ltrace_active(<tag>)`. Our KP layer
// answers that predicate with a constant false, so the module carries its own trace-tag set
// (spec 17.5): a test enables the tags it wants and reads the recorded lines back. The literal
// texts below are observable outputs an acceptance test matches on, so they are data.
#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/ospf/constants.hpp"

namespace netlab::ospf {

// ---- trace tags (spec 15.4) -------------------------------------------------------------------
namespace trace_tag {
inline constexpr std::string_view ospf = "ospf";
inline constexpr std::string_view area_config = "ospf_area_config";
inline constexpr std::string_view area_summary = "ospf_area_summary";
inline constexpr std::string_view event = "ospf_event";
inline constexpr std::string_view flood = "ospf_flood";
inline constexpr std::string_view flush = "ospf_flush";
inline constexpr std::string_view incremental_update = "ospf_incremental_update";
inline constexpr std::string_view interface_detailed = "ospf_interface_detailed";
inline constexpr std::string_view interface_summary = "ospf_interface_summary";
inline constexpr std::string_view lsa = "ospf_lsa";
inline constexpr std::string_view lsa_rxmt = "ospf_lsa_rxmt";
inline constexpr std::string_view ls_database = "ospf_ls_database";
inline constexpr std::string_view message = "ospf_message";
inline constexpr std::string_view message_dbase_desc = "ospf_message_dbase_desc";
inline constexpr std::string_view message_hello = "ospf_message_hello";
inline constexpr std::string_view message_ls_ack = "ospf_message_ls_ack";
inline constexpr std::string_view message_ls_request = "ospf_message_ls_request";
inline constexpr std::string_view message_ls_update = "ospf_message_ls_update";
inline constexpr std::string_view message_send = "ospf_message_send";
inline constexpr std::string_view neighbor_summary = "ospf_neighbor_summary";
inline constexpr std::string_view rte_table = "ospf_rte_table";
inline constexpr std::string_view start = "ospf_start";
inline constexpr std::string_view state = "ospf_state";
inline constexpr std::string_view summary = "ospf_summary";
inline constexpr std::string_view version = "ospf_version";
inline constexpr std::string_view warning = "ospf_warning";
}  // namespace trace_tag

// ---- notification log (spec 15.1) -------------------------------------------------------------
enum class LogCategory : std::uint8_t { Protocol, Configuration, LowLevel, Results };
enum class LogSub : std::uint8_t {
    ProtocolError,
    ProtocolWarning,
    LsdbExport,
    ModelConfigurationError,
    ModelConfigurationWarning,
    KpInvocationError,
    UnexpectedResults,
};
std::string_view to_string(LogCategory c);
std::string_view to_string(LogSub s);
LogCategory category_of(LogSub s);

// The limits of spec 15.1. The reference model reads the results and low-level limits under the
// *configuration* limit's name by copy-paste (spec 12.1 and 16 item 30); we read the right names
// and record the divergence.
inline constexpr int kDefaultLogLimit = 25;
inline constexpr int kLsdbExportLimit = 1000;

struct LogRecord {
    SimTime time{};
    LogCategory category = LogCategory::Protocol;
    LogSub sub = LogSub::ProtocolWarning;
    std::string name;  // the reference model's writer name, the stable identifier
    std::string text;
};

struct TraceRecord {
    SimTime time{};
    std::string tag;
    std::string text;
};

// The per-module trace and log store. Bounded: each subcategory keeps at most its limit, and the
// trace keeps at most `kTraceCap` lines, so a long run cannot grow without bound.
class Journal {
public:
    static constexpr std::size_t kTraceCap = 20000;

    void enable_trace(std::string_view tag) { tags_.emplace(tag); }
    void enable_all_traces() { all_tags_ = true; }
    // Heterogeneous lookup through the set's own `std::less<>`, so the predicate does not
    // materialise a `std::string` for a tag that is almost always absent.
    bool trace_active(std::string_view tag) const { return all_tags_ || tags_.contains(tag); }

    void set_limit(LogSub s, int limit);
    int limit(LogSub s) const;

    // Writes a trace line when its tag is active. Returns true when it was recorded.
    bool trace(SimTime now, std::string_view tag, std::string text);
    // Writes a log entry, subject to the subcategory's limit. Returns true when it was recorded.
    bool log(SimTime now, LogSub sub, std::string_view name, std::string text);

    const std::vector<TraceRecord>& traces() const { return traces_; }
    const std::vector<LogRecord>& logs() const { return logs_; }
    std::size_t count_log(std::string_view name) const;
    std::size_t count_trace(std::string_view tag) const;
    std::size_t suppressed() const { return suppressed_; }
    void clear();

private:
    std::set<std::string, std::less<>> tags_;
    bool all_tags_ = false;
    std::vector<TraceRecord> traces_;
    std::vector<LogRecord> logs_;
    int limits_[7] = {kDefaultLogLimit, kDefaultLogLimit, kLsdbExportLimit, kDefaultLogLimit,
                      kDefaultLogLimit, kDefaultLogLimit, kDefaultLogLimit};
    std::size_t written_[7] = {0, 0, 0, 0, 0, 0, 0};
    std::size_t suppressed_ = 0;
};

// ---- the message texts (spec 15.2, 15.3, 15.4) -----------------------------------------------
namespace msg {
std::string interface_state_change(std::string_view addr, InterfaceState from, InterfaceState to);
std::string neighbor_state_change(std::string_view id, NeighborState from, NeighborState to, NeighborEvent e);
std::string interface_event(std::string_view addr, InterfaceState st, InterfaceEvent e);
std::string neighbor_event(std::string_view id, NeighborState st, NeighborEvent e);
std::string lsa_received(std::int32_t seq, int type, std::string_view intf, std::string_view nbr,
                         std::string_view orig);
std::string self_originated_received(std::string_view intf);
std::string network_lsa_originated(std::string_view router, std::int32_t seq, std::string_view net);
std::string network_lsa_suppressed();
std::string lsa_flushed(std::int32_t seq, std::string_view area);
std::string lsa_flooded(std::int32_t seq, std::string_view intf, std::string_view router);
std::string lsa_retransmitted(std::string_view node, std::string_view intf, std::int32_t seq, std::string_view nbr);
std::string lsa_acknowledged(std::int32_t seq, std::string_view orig, std::string_view nbr);
std::string unicast_message_sent(std::string_view type, std::string_view nbr, std::string_view intf);
std::string hello_successive_unicasts(std::size_t n, std::string_view intf);
std::string spf_calculation(std::string_view router, std::string_view area);
std::string ospf_starting();
std::string start_time_set(double t);
std::string not_yet_active();
std::string invalid_interface_state_event(InterfaceEvent e, InterfaceState s, std::string_view addr);
std::string invalid_neighbor_state_event(NeighborEvent e, NeighborState s, std::string_view id);
std::string hello_inconsistent_header();
std::string hello_inconsistent_mask(std::string_view got, std::string_view mine);
std::string hello_inconsistent_address(std::string_view got, std::string_view mine);
std::string hello_inconsistent_hello_interval(double got, double mine);
std::string hello_inconsistent_dead_interval(double got, double mine);
std::string hello_inconsistent_ext_capability();
std::string hello_lls_on_non_manet();
std::string hello_lls_missing_on_manet();
std::string dd_inconsistent_header();
std::string dd_neighbor_not_found(std::string_view intf);
std::string lsr_inconsistent_header();
std::string lsu_inconsistent_header();
std::string lsack_inconsistent_header();
std::string invalid_lsa_type();
std::string packet_decode_failed(std::string_view kind);
std::string unknown_lsa_type_in_dd();
std::string self_orig_unknown_type();
std::string lsa_older_than_database(std::int32_t seq, std::string_view intf);
std::string pkt_header_mismatch(std::string_view rcv_intf, std::string_view src);
std::string router_id_invalid();
std::string intf_area_id_invalid(std::string_view intf);
std::string summary_area_id_invalid(std::string_view area);
std::string loopback_area_not_found(std::string_view addr, std::string_view area);
std::string router_not_running_ospf();
std::string intf_table_rows_missing();
std::string sim_eff_enabled();
std::string virtual_link_config_error(std::string_view why, std::size_t row);
std::string manet_with_v2(std::string_view router, std::string_view intf);
std::string nssa_refused(std::string_view area);
std::string too_many_parameters();
}  // namespace msg

}  // namespace netlab::ospf
