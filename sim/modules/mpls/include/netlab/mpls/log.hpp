#pragma once
// The log handles, their limits and the notification messages (spec-mpls.md section 20).
//
// Every message body is written in our own words; what is reproduced from the reference model is
// the *structure* -- a short headline, a numbered `ERROR(S):` or `WARNING:` block and a numbered
// `ACTION(S):` block -- together with the number of causes and remedies each message carries,
// because that is what a user comparing two runs sees.
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/process/kp.hpp"
#include "netlab/mpls/ldp.hpp"
#include "netlab/mpls/types.hpp"

namespace netlab::mpls {

// ---- 20.1 handles and limits -----------------------------------------------------------------
inline constexpr std::int32_t kConfigLogLimit = 64;   // `MPLS Configuration Log Message Limit`
inline constexpr std::int32_t kLdpLogLimit = 128;     // `MPLS LDP Log Message Limit`
inline constexpr std::int32_t kRsvpConfigLogLimit = 25;
inline constexpr std::int32_t kRsvpResultsLogLimit = 50;

enum class LogCategory : std::uint8_t { Configuration, Protocol, Results };

struct LogHandleSpec {
    LogCategory category = LogCategory::Configuration;
    std::string_view klass;        // "MPLS" or "RSVP"
    std::string_view subcategory;
    std::int32_t limit = 0;
};

// The three MPLS handles, all under the class "MPLS".
inline constexpr LogHandleSpec kMplsConfigLog{LogCategory::Configuration, "MPLS", "Configuration", kConfigLogLimit};
inline constexpr LogHandleSpec kMplsSignalingLog{LogCategory::Protocol, "MPLS", "LSP Signaling", kLdpLogLimit};
inline constexpr LogHandleSpec kMplsSetupLog{LogCategory::Results, "MPLS", "LSP Setup", kRsvpResultsLogLimit};

// The six RSVP handles, all under the class "RSVP".
inline constexpr std::array<LogHandleSpec, 6> kRsvpLogs{{
    {LogCategory::Configuration, "RSVP", "Model_Configuration_Error", 25},
    {LogCategory::Configuration, "RSVP", "Model_Protocol_Error", 25},
    {LogCategory::Configuration, "RSVP", "Model_Configuration_Warning", 25},
    {LogCategory::Results, "RSVP", "Unexpected_Results", 25},
    {LogCategory::Results, "RSVP", "Results", 50},
    {LogCategory::Results, "RSVP", "Protocol_Warning", 50},
}};

// A log a process owns: the handle plus the entries it has written, so a test can read them back
// and the limit can be asserted. The authoritative sink is op_prg_log_entry_write.
//
// It must be a *member* of the process, opened once. A stack-local log would restart its counter
// on every event, so the configured message limit would never be reached and a flapping LSP
// would write one full message per retry for the whole run.
class MplsLog {
public:
    MplsLog() = default;
    // Creates the kernel log handle. `limit_override` replaces the spec's limit when the
    // corresponding simulation attribute is set.
    void open(const LogHandleSpec& spec, std::int32_t limit_override = 0);
    // Writes an entry unless the limit is reached. Returns false when it was dropped.
    bool write(std::string_view text);
    // False once the limit is reached, so a caller can skip building a body that would be
    // dropped: every message body is a std::format headline plus two numbered blocks, which is
    // five to ten allocations for nothing.
    bool would_write() const { return limit_ <= 0 || written_ < static_cast<std::size_t>(limit_); }
    bool opened() const { return handle_.has_value(); }
    std::int32_t limit() const { return limit_; }
    std::size_t written() const { return written_; }
    std::size_t dropped() const { return dropped_; }
    const std::vector<std::string>& entries() const { return entries_; }
    // Keep the entries in memory as well (tests); off for a simulation run.
    void set_record(bool on) { record_ = on; }

private:
    std::optional<process::ProcessorModule::LogHandle> handle_;
    std::int32_t limit_ = 0;
    std::size_t written_ = 0;
    std::size_t dropped_ = 0;
    bool record_ = false;
    std::vector<std::string> entries_;
};

// ---- 20.2 the MPLS notification messages -----------------------------------------------------
// Each writer returns the body it wrote, so a test can count its causes and actions. The three
// parts are separated by newlines; a cause or action line starts with "<n>) ".
std::string invalid_binding_object_log_write(MplsLog& log, std::string_view name, ObjectType type);
std::string no_route_found(MplsLog& log, std::string_view node, std::string_view dest, std::string_view lsp);
std::string lsp_setup_failed(MplsLog& log, std::string_view node, std::string_view lsp, double next_attempt_time,
                             std::int32_t attempts_left);
std::string discovery_not_configured(MplsLog& log);
std::string remote_next_hop_not_supported_log_write(MplsLog& log, std::string_view address);
std::string per_iface_label_space_not_supported_log_write(MplsLog& log);
std::string invalid_label_space_log_write(MplsLog& log);
std::string bypass_tunnel_not_eligible(MplsLog& log, std::string_view tunnel, std::string_view lsp,
                                       BypassTunnelErrCode code);
std::string bypass_tunnel_hop_not_eligible(MplsLog& log, std::string_view tunnel, std::string_view lsp,
                                           BypassTunnelErrCode code);
std::string bypass_tunnel_bw_not_sufficient(MplsLog& log, std::string_view tunnel, std::string_view lsp);
std::string bypass_tunnel_does_not_exist(MplsLog& log, std::string_view tunnel, std::string_view node);
std::string bypass_tunnel_egress_does_not_use_gla(MplsLog& log, std::string_view tunnel, std::string_view lsp);
std::string notify_fast_reroute_with_ldp(MplsLog& log);
std::string notify_lsp_path_configured_not_found(MplsLog& log, std::string_view lsp);
std::string single_hop_lsp_interference_log_write(MplsLog& log, std::string_view lsp);

// ---- 20.3 the RSVP messages ------------------------------------------------------------------
std::string rsvp_log_route_not_found(MplsLog& log, std::string_view address, std::string_view reason);
std::string rsvp_notif_log_higher_max_res_bw_log_write(MplsLog& log, std::string_view iface_name);

// How many numbered causes and actions a body carries.
struct LogShape {
    std::size_t causes = 0;
    std::size_t actions = 0;
};
LogShape log_shape(std::string_view body);

// ---- 20.4 the ODB trace labels ---------------------------------------------------------------
namespace trace {
inline constexpr std::string_view mpls_data = "mpls_data";
inline constexpr std::string_view mpls_ip = "mpls_ip";
inline constexpr std::string_view ldp_topo_data = "ldp_topo_data";
inline constexpr std::string_view mpls_lsp = "mpls_lsp";
inline constexpr std::string_view mpls_hello = "mpls_hello";
inline constexpr std::string_view ldp_topo_adj = "ldp_topo_adj";
inline constexpr std::string_view ldp_topo = "ldp_topo";
inline constexpr std::string_view ldp_topo_redist = "ldp_topo_redist";
inline constexpr std::string_view ldp_topo_lmap = "ldp_topo_lmap";
inline constexpr std::string_view ldp_topo_lreq = "ldp_topo_lreq";
inline constexpr std::string_view ldp_topo_lib = "ldp_topo_lib";
inline constexpr std::string_view ldp_topo_status = "ldp_topo_status";
inline constexpr std::string_view rsvp = "rsvp";
inline constexpr std::string_view rsvp_msg = "rsvp_msg";
inline constexpr std::string_view rsvp_resv = "rsvp_resv";
inline constexpr std::string_view rsvp_path = "rsvp_path";
inline constexpr std::string_view rsvp_request = "rsvp_request";
inline constexpr std::string_view rsvp_sender = "rsvp_sender";
inline constexpr std::string_view lsp_rsvp = "lsp_rsvp";
}  // namespace trace

// The trace codes `mpls_lsp_mgr_trace_print` is called with (spec 10.8).
namespace lsp_trace {
inline constexpr std::string_view request_sent = "Request_Sent";
inline constexpr std::string_view mapping_sent = "Mapping_Sent";
inline constexpr std::string_view mapping_received = "Mapping_Received";
inline constexpr std::string_view release_sent = "Release_Sent";
inline constexpr std::string_view label_released = "Label_Released";
inline constexpr std::string_view close = "Close";
}  // namespace lsp_trace

}  // namespace netlab::mpls
