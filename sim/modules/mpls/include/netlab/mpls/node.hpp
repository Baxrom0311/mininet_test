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
#include "netlab/mpls/cspf.hpp"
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
    double reserved = 0;             // bit/s currently reserved
    // No per-flow limit: `Maximum Bandwidth Per Flow` is not a traffic-engineering constraint in
    // the reference. It is a classical-RSVP queue-admission percentage, applied in
    // `ip/ip_output_iface.pr.c:1867` against the physical link rate; the TE admission check
    // (`ip/ip_te_support.ex.c:295-328`) has no case for it at all. See M22.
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

// ---- per-node LSP runtime state (spec 24.3) --------------------------------------------------
// The path objects of `PathList` are configuration: every node of the scenario reads the same
// list, so nothing a node learns during the run may be written into them. The reference model
// keeps `lsp_active`, `fail_time` and `estab_start_time` in the shared path attributes and gets
// away with it only because it is single-threaded; here every node of a partitioned run would
// write the same words at the same instant on a network-wide failure notification, which is a
// data race and would make the recovery-time sample depend on the interleaving. Each node keeps
// its own copy instead, keyed by the path object's id so iteration stays ordered.
struct LspRuntime {
    bool lsp_active = false;        // this node's view of the LSP's mappings
    SimTime fail_time{};            // when this node saw the LSP go down; zero = never
    bool failed = false;            // whether `fail_time` has been set at all
    SimTime estab_start_time{};     // when the current setup attempt began (head end only)
    bool establishing = false;      // whether `estab_start_time` has been set at all
    // The load-balancing weight the signalling protocol was handed for this LSP, which arrives
    // in the ingress-LER notification rather than being read back out of the shared path object.
    double weight = 0;
    bool has_weight = false;
    // The incoming label this node allocated for the LSP, i.e. the label it told its upstream
    // hop to use. It is this node's own bookkeeping: the point of local repair needs the label
    // the MERGE node expects, and that one can only come from configuration or from a
    // record-route object the signalling does not carry yet (see sim/docs/mpls.md, open items).
    std::int32_t recorded_in_label = MPLSC_Label_Invalid;
    // The retry walk of spec 15.9, which only the head end runs: which configured route the next
    // attempt takes, how many attempts are left and when the next one is due. Seeded from the
    // LSP's attributes at the first failure; the attributes themselves stay configuration.
    std::size_t next_attempt_rte = 0;
    std::int32_t attempts_left = 0;
    SimTime next_attempt_time{};
    bool retry_state_set = false;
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
    // The constrained-route graph. In the reference this is not MPLS's: it is the OSPF process's
    // `CSPF Graph` registry attribute, or the IS-IS system pointer when IS-IS TE is present, and
    // IS-IS is preferred when both exist (rsvp.pr.c:3947-3983). We hold it here so the two
    // signalling protocols can be driven before an ospf module publishes one; a node whose graph
    // is empty behaves exactly like a node with neither IGP, which is the reference's own
    // `cspf_graph_ptr == OPC_NIL` arm.
    //
    // Until 2026-12-18 nothing read it at all (finding M1): every configured hop became one ERO
    // entry and bandwidth, delay and resource-class constraints never influenced path selection.
    CspfGraph cspf_graph;
    std::int32_t node_frr_status = FRR_STATUS_PER_LSP_CONFIG;
    std::int32_t lsp_signaling_protocol = MPLSC_LSP_SIGNALING_PROTOCOL_CR_LDP;
    bool ldp_topo_enabled = false;

    // Statistics, one set per LSP object (spec 19.1).
    LspStatTable lsp_stats;

    // This node's own runtime view of each LSP; see `LspRuntime`.
    std::map<process::ObjId, LspRuntime> lsp_runtime;
    LspRuntime& lsp_rt(process::ObjId lsp_objid) { return lsp_runtime[lsp_objid]; }
    const LspRuntime* lsp_rt_find(process::ObjId lsp_objid) const {
        auto it = lsp_runtime.find(lsp_objid);
        return it == lsp_runtime.end() ? nullptr : &it->second;
    }
    // The weight to build this LSP's FTN entries with: the one the signalling protocol was
    // given, and the configured one until it has been.
    double lsp_weight(process::ObjId lsp_objid, double configured) const {
        const LspRuntime* r = lsp_rt_find(lsp_objid);
        return r != nullptr && r->has_weight ? r->weight : configured;
    }
    // Which configured route this LSP's next setup attempt takes: the retry walk's own index
    // once it has started, and the configured one until then.
    std::size_t lsp_next_rte(process::ObjId lsp_objid, std::size_t configured) const {
        const LspRuntime* r = lsp_rt_find(lsp_objid);
        return r != nullptr && r->retry_state_set ? r->next_attempt_rte : configured;
    }
    bool lsp_is_active(process::ObjId lsp_objid) const {
        const LspRuntime* r = lsp_rt_find(lsp_objid);
        return r != nullptr && r->lsp_active;
    }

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
