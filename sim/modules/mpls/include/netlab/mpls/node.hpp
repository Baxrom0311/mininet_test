#pragma once
// Everything a node's MPLS processes share: the label spaces, the node-wide EXP maps, the
// per-interface MPLS configuration, the resource classes, the TE bandwidth counters and the
// scenario-wide path list. The root process owns it and installs it as its module memory, the
// way `ip_dispatch` owns the IP module data.
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/process/types.hpp"
#include "netlab/mpls/exp_phb.hpp"
#include "netlab/mpls/lib.hpp"
#include "netlab/mpls/path.hpp"
#include "netlab/mpls/stats.hpp"
#include "netlab/mpls/types.hpp"

namespace netlab::mpls {

// ---- 15.6 / 10.6 the TE bandwidth counter ----------------------------------------------------
// Both signalling protocols' admission control is a single scalar bandwidth counter per
// interface (`ip_te_resource_reserve` / `ip_te_resource_free`), with no priorities and no
// preemption. Spec 24.2 item 4 says the counter belongs in the ip module because `ip_dispatch`
// also reads the available bandwidth; until it is there it lives here, which is recorded as an
// open item in sim/docs/mpls.md.
struct TeIfaceInfo {
    double link_bandwidth = 0;       // bit/s
    double max_reservable = 0;       // bit/s, resolved from `Maximum Reservable BW`
    double max_reservable_pct = 0;   // the same limit as a percentage of the link rate
    double max_per_flow = 0;         // bit/s, resolved from `Maximum Bandwidth Per Flow`
    double max_per_flow_pct = 0;
    double reserved = 0;             // bit/s currently reserved
    bool rsvp_enabled = false;
    bool mpls_enabled = false;
};

class TeResources {
public:
    void configure(std::int32_t iface, TeIfaceInfo info);
    TeIfaceInfo* iface(std::int32_t index);
    const TeIfaceInfo* iface(std::int32_t index) const;
    // `ip_te_resource_reserve`: true when the reservation fits both limits.
    bool reserve(std::int32_t index, double bandwidth);
    void free(std::int32_t index, double bandwidth);
    double available(std::int32_t index) const;
    const std::map<std::int32_t, TeIfaceInfo>& all() const { return ifaces_; }

private:
    std::map<std::int32_t, TeIfaceInfo> ifaces_;
};

// `ip_te_rsvp_max_reservable_bw_get`: a string that contains a `%` is a percentage of the link
// rate, anything else an absolute bit rate. The return value is always a bit rate and the
// percentage only ever leaves through the out-parameter (spec 15.6).
double rsvp_max_reservable_bw_get(std::string_view bw_str, double link_bw, double* bw_percent);

// ---- per-interface MPLS configuration (spec 18.3) --------------------------------------------
struct MplsIfaceInfo {
    std::string name;
    bool status = false;  // `Status`, default Disabled
    std::optional<double> te_link_cost;  // `TE Link Cost`, default Unspecified
    std::uint32_t supported_resource_classes = 0;
    std::vector<std::string> bypass_tunnels;  // up to five `LSP Name` rows
    bool ldp_status = false;                  // `LDP Parameters.Interface Information.Status`
};

struct NodeData {
    process::ObjId module = process::kInvalidObjId;
    process::ObjId node = process::kInvalidObjId;
    std::string node_name;
    bool gateway = false;
    bool pe_router = false;

    // Label spaces: one global one by default (`Label Space Allocation` = `Global (GLA)`).
    LabelSpaceTable spaces{true};
    // The node-wide maps, both defaulting to `Standard Mappings`.
    ExpPhbMap exp_to_phb;
    ExpPhbMap exp_to_drop_precedence;

    // The scenario-wide path list. Not owned: every node of the scenario reads the same list.
    PathList* paths = nullptr;

    RegisteredLsps registered_lsps;
    ResourceClasses resource_classes;
    std::map<std::int32_t, MplsIfaceInfo> ifaces;
    TeResources te;
    std::int32_t node_frr_status = FRR_STATUS_PER_LSP_CONFIG;
    std::int32_t lsp_signaling_protocol = MPLSC_LSP_SIGNALING_PROTOCOL_CR_LDP;
    bool ldp_topo_enabled = false;

    // Statistics, one set per LSP object (spec 19.1).
    LspStatTable lsp_stats;

    // Diagnostics the tests read; never used for a decision.
    std::uint64_t pushed = 0, popped = 0, swapped = 0;
    std::uint64_t delivered_to_ip = 0, forwarded = 0;
    std::uint64_t ttl_drops = 0, no_nhlfe_drops = 0, null0_drops = 0, trunk_drops = 0;
    std::uint64_t unknown_labels_popped = 0;
    std::uint64_t bypass_switches = 0;

    bool mpls_enabled_on(std::int32_t iface) const;
    bool ldp_enabled_on(std::int32_t iface) const;
    // Any interface with LDP enabled? The LDP manager frees its per-interface array when none
    // has, which is the test it uses to decide whether to spawn the topology child (spec 7.5).
    bool any_ldp_iface() const;
};

}  // namespace netlab::mpls
