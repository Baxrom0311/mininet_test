#pragma once
// The statistics of spec-mpls.md section 19.
//
// The sixteen LSP and flow statistics are *object* statistics: they are registered against the
// LSP path object (or the outgoing link), not against a module, which is what `op_stat_obj_reg`
// does. The fifteen RSVP statistics are ordinary module statistics, thirteen local and two
// global.
//
// `LSP.Setup Time (seconds)` is registered only by the RSVP process, so a CR-LDP-only run
// produces fifteen of the sixteen.
#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/process/types.hpp"

namespace netlab::mpls::stat {

// ---- 19.1 object statistics ------------------------------------------------------------------
inline constexpr std::string_view lsp_traffic_in_bits = "LSP.Traffic In (bits/sec)";
inline constexpr std::string_view lsp_traffic_in_pkts = "LSP.Traffic In (packets/sec)";
inline constexpr std::string_view lsp_traffic_out_bits = "LSP.Traffic Out (bits/sec)";
inline constexpr std::string_view lsp_traffic_out_pkts = "LSP.Traffic Out (packets/sec)";
inline constexpr std::string_view lsp_delay = "LSP.Delay (seconds)";
inline constexpr std::string_view lsp_utilization = "LSP.Utilization";
inline constexpr std::string_view lsp_setup_time = "LSP.Setup Time (seconds)";
inline constexpr std::string_view lsp_recovery_time = "LSP.LSP Recovery Time (seconds)";
inline constexpr std::string_view lsp_reroute_time = "LSP.Traffic Reroute Time (seconds)";
inline constexpr std::string_view flow_traffic_in_bits = "Flows.Flow Traffic In (bits/sec)";
inline constexpr std::string_view flow_traffic_in_pkts = "Flows.Flow Traffic In (packets/sec)";
inline constexpr std::string_view flow_traffic_out_bits = "Flows.Flow Traffic Out (bits/sec)";
inline constexpr std::string_view flow_traffic_out_pkts = "Flows.Flow Traffic Out (packets/sec)";
inline constexpr std::string_view flow_delay = "Flows.Flow Delay (seconds)";
inline constexpr std::string_view flow_utilization = "Flows.Flow Utilization";
inline constexpr std::string_view flow_throughput = "Flows.Throughput (bits/sec)";

// The sixteen names, in the order section 19.1 lists them.
inline constexpr std::array<std::string_view, 16> object_statistics{
    lsp_traffic_in_bits,  lsp_traffic_in_pkts,   lsp_traffic_out_bits,  lsp_traffic_out_pkts,
    lsp_delay,            lsp_utilization,       lsp_setup_time,        lsp_recovery_time,
    lsp_reroute_time,     flow_traffic_in_bits,  flow_traffic_in_pkts,  flow_traffic_out_bits,
    flow_traffic_out_pkts, flow_delay,           flow_utilization,      flow_throughput};

// ---- 19.3 RSVP module statistics -------------------------------------------------------------
inline constexpr std::string_view rsvp_path_sent = "RSVP.Path Messages Sent (packets/sec)";
inline constexpr std::string_view rsvp_path_received = "RSVP.Path Messages Received (packets/sec)";
inline constexpr std::string_view rsvp_resv_sent = "RSVP.Resv Messages Sent (packets/sec)";
inline constexpr std::string_view rsvp_resv_received = "RSVP.Resv Messages Received (packets/sec)";
inline constexpr std::string_view rsvp_resv_conf_sent = "RSVP.Resv Conf Messages Sent (packets/sec)";
inline constexpr std::string_view rsvp_resv_conf_received = "RSVP.Resv Conf Messages Received (packets/sec)";
inline constexpr std::string_view rsvp_total_sent = "RSVP.Total RSVP Traffic Sent (packets/sec)";
inline constexpr std::string_view rsvp_total_received = "RSVP.Total RSVP Traffic Received (packets/sec)";
inline constexpr std::string_view rsvp_successful = "RSVP.Number of Successful Requests";
inline constexpr std::string_view rsvp_rejected = "RSVP.Number of Rejected Requests";
inline constexpr std::string_view rsvp_path_states = "RSVP.Number of Path States";
inline constexpr std::string_view rsvp_resv_states = "RSVP.Number of Resv States";
inline constexpr std::string_view rsvp_blockade_states = "RSVP.Number of Blockade States";
inline constexpr std::string_view rsvp_control_sent = "RSVP.RSVP Control Traffic Sent (packets/sec)";
inline constexpr std::string_view rsvp_control_received = "RSVP.RSVP Control Traffic Received (packets/sec)";

// The thirteen local ones, in registration order.
inline constexpr std::array<std::string_view, 13> rsvp_local_statistics{
    rsvp_path_sent,      rsvp_path_received, rsvp_resv_sent,          rsvp_resv_received,
    rsvp_resv_conf_sent, rsvp_resv_conf_received, rsvp_total_sent,    rsvp_total_received,
    rsvp_successful,     rsvp_rejected,      rsvp_path_states,        rsvp_resv_states,
    rsvp_blockade_states};
// The two global ones.
inline constexpr std::array<std::string_view, 2> rsvp_global_statistics{rsvp_control_sent, rsvp_control_received};

}  // namespace netlab::mpls::stat

namespace netlab::mpls {

// The handles of one LSP object. They are registered together under the single guard that the
// NHLFE belongs to an LSP that has a path object behind it, so an NHLFE with no path object (a
// bypass NHLFE built on the fly, for instance) carries none of them (spec 19.1).
struct LspStatHandles {
    process::Stathandle traffic_in_bits{}, traffic_in_pkts{};
    process::Stathandle traffic_out_bits{}, traffic_out_pkts{};
    process::Stathandle delay{}, utilization{};
    process::Stathandle setup_time{}, recovery_time{}, reroute_time{};
    bool registered = false;
};

// Per-LSP handles plus the rate bookkeeping of spec 19.2. Keyed by the LSP objid, so the
// iteration order is the path list's creation order and never a pointer's.
class LspStatTable {
public:
    // Registers the six `[lib.c]` handles for `lsp_objid`, once. `reg` is the registrar the
    // caller supplies (the KP layer's object-statistic registration, or a test's recorder);
    // it is called once per name and must return a handle.
    using Registrar = std::function<process::Stathandle(process::ObjId obj, std::string_view name)>;
    LspStatHandles& ensure(process::ObjId lsp_objid, const Registrar& reg);
    // Registers `LSP.Setup Time (seconds)`, which only the RSVP process owns.
    void ensure_setup_time(process::ObjId lsp_objid, const Registrar& reg);
    LspStatHandles* find(process::ObjId lsp_objid);
    const std::map<process::ObjId, LspStatHandles>& all() const { return m_; }
    std::vector<std::string> registered_names() const;

    // The registrar every caller in `src/` uses: the KP layer's object-statistic registration.
    // Shared so that the setup-time registration cannot drift from the other six.
    static Registrar kp_object_registrar();

private:
    std::map<process::ObjId, LspStatHandles> m_;
    std::vector<std::string> names_;  // registration order, for the name-set acceptance test
};

}  // namespace netlab::mpls
