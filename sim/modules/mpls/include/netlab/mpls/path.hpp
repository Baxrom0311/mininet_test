#pragma once
// LSP path objects, their constraints and the scenario-wide path list
// (spec-mpls.md sections 6, 16 and 24.3).
//
// An LSP is a *path object*: an ordered hop list plus an attribute block. A node discovers the
// LSPs that touch it by asking for the paths associated with its own name, and the LSPs that
// start at it by counting the paths whose first hop it is. The order of that list decides the
// order in which LSPs are signalled and therefore which label each one gets, so every lookup
// here returns objects in a deterministic order (the list's own creation order).
//
// `netmodel` has no path object yet (spec 24.3), so the list lives in this module and a path's
// identifier is the id the list hands out. It is stable for the whole run, which is what every
// per-LSP statistic needs.
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/process/types.hpp"
#include "netlab/mpls/lib.hpp"
#include "netlab/mpls/types.hpp"

namespace netlab::mpls {

// ---- 16.1 constraints ------------------------------------------------------------------------
struct ConstraintInfo {
    double bandwidth = 0;  // bit/s
    double delay = 0;      // seconds
    std::uint32_t include_rc_bit_stream = 0;  // 32-bit resource-class mask
    std::uint32_t exclude_rc_bit_stream = 0;
    bool include_all = false;  // all-of versus any-of for the include mask
};
// There is deliberately no hop-count constraint. `CspfC_Resource_Type_Hop_Count` exists in the
// reference's `include/cspf_defs.h:43` and is never used: neither of the two switches over
// `resource_type` in `ospf/cspf_support.ex.c` -- the per-link admission test at `:459` and the
// per-path test at `:584` -- has a case for it, and no caller anywhere in the installation ever
// passes it to `cspf_constraint_info_list_create`. A hop-count constraint there would be accepted
// by the variadic builder, stored, and then silently ignored. Ours used to filter on it. See M25.

inline constexpr std::int32_t MPLSC_METRIC_RELATIVE = 0;
inline constexpr std::int32_t MPLSC_METRIC_ABSOLUTE = 1;
inline constexpr std::int32_t MPLSC_LSP_DISABLED = 0;
inline constexpr std::int32_t MPLSC_LSP_ENABLED = 1;

// A hop's node-specification flag, the RFC's loose bit.
inline constexpr std::int32_t MPLSC_Node_Specification_Strict = 0;
inline constexpr std::int32_t MPLSC_Node_Specification_Loose = 1;

// One configured hop. The record is shared between static LSP configuration (where `label_in`,
// `label_out` and `label_op` matter) and dynamic explicit routes (where only `node_name`,
// `hop_ip_address` and `hop_type` do).
struct StaticHopInfo {
    std::string node_name;
    std::string link_name;
    netaddr::Ipv4Address hop_ip_address{};
    std::int32_t intf_out = Unspecified_Int;
    std::int32_t label_out = MPLSC_Label_Invalid;
    std::int32_t intf_in = Unspecified_Int;
    std::int32_t label_in = MPLSC_Label_Invalid;
    LabelOperation label_op = LabelOperation::Label_Operation_Push;
    std::int32_t hop_type = MPLSC_Node_Specification_Strict;
    std::string exp_to_phb;
    // The label this hop records for the LSP once it is signalled. The point of local repair
    // reads it out of the *protected* LSP's hop list when it switches to a bypass (spec 22.3).
    std::int32_t recorded_in_label = MPLSC_Label_Invalid;
};

enum class RouteType : std::uint8_t { MplsC_Route_Dynamic = 0, MplsC_Route_Explicit = 1 };

// One of the LSP's configured routes. An LSP may carry several, each with a priority;
// `PathAttrs::next_attempt_rte` indexes them (spec 15.9).
struct RouteInfo {
    std::string route_name;
    RouteType route_type = RouteType::MplsC_Route_Explicit;
    std::int32_t priority = 0;
    std::vector<StaticHopInfo> path_details;
};

struct RcInfo {
    std::string rc_name;
    std::int32_t rc_bit_num = 0;
};

// ---- fast reroute (spec 18.6, 22.2) ----------------------------------------------------------
enum class FrrProtectionScheme : std::int32_t {
    RsvpC_Frr_Protection_Scheme_None = 0,
    RsvpC_Frr_Protection_Scheme_Onetoone = 1,
    RsvpC_Frr_Protection_Scheme_Manytoone = 2,
};
enum class ManytooneScheme : std::int32_t {
    RsvpC_Manytoone_Scheme_NA = -1,
    RsvpC_Manytoone_Scheme_None = 0,
    RsvpC_Manytoone_Scheme_Link = 1,
    RsvpC_Manytoone_Scheme_Node = 2,
};
// The node-level `Fast Reroute Status` symbols.
inline constexpr std::int32_t FRR_STATUS_DISABLED = 0;
inline constexpr std::int32_t FRR_STATUS_ENABLED = 1;
inline constexpr std::int32_t FRR_STATUS_PER_LSP_CONFIG = 2;

// ---- 16.1 the LSP's attribute block ----------------------------------------------------------
struct PathAttrs {
    std::string lsp_name;
    netaddr::Ipv4Address source_address{};
    netaddr::Ipv4Address dest_address{};
    LspType lsp_type = MplsC_Lsp_Type_Unspec;
    double start_time = 0;
    double end_time = -1.0;       // < 0 = never torn down
    ConstraintInfo constraints{};
    double retry_timer = 120.0;
    // The configured retry budget and the configured starting route index. Both are read-only
    // during the run: the walk that consumes them is per node, in `NodeData::lsp_runtime`.
    std::int32_t max_attempts = 0;
    // `lsp_active`, `fail_time` and `estab_start_time` are NOT here: they are what a node learns
    // during the run, and the path object is shared by every node of the scenario. They live in
    // `NodeData::lsp_runtime` (see `LspRuntime` in node.hpp).
    TunnelType tunnel_type = TunnelType::MplsC_Lsp_Tunnel;
    std::int32_t lsp_metric_type = MPLSC_METRIC_RELATIVE;
    double lsp_metric_value = 0;
    bool igp_shortcuts = false;
    std::size_t next_attempt_rte = 0;  // index into `routes`; 0 == the top of the list
    FrrProtectionScheme protection_scheme = FrrProtectionScheme::RsvpC_Frr_Protection_Scheme_None;
    ManytooneScheme manytoone_scheme = ManytooneScheme::RsvpC_Manytoone_Scheme_NA;
    double traffic_intensity = 0;
    std::string traffic_trunk;
    double weight = 1.0;
};

// Per-path mutable state both signalling protocols keep (`MplsT_Lsp_State_Info`, spec 24.3).
struct LspStateInfo {
    std::vector<TeBinding> bindings;
    std::vector<double> weights;  // one per binding
};

struct PathObject {
    process::ObjId objid = process::kInvalidObjId;
    std::string lsp_name;
    std::vector<StaticHopInfo> hops;  // the signalled or configured hop list, in order
    PathAttrs attrs{};
    std::vector<RouteInfo> routes;
    LspStateInfo state{};
    std::vector<std::string> primary_lsps, backup_lsps;
    std::vector<std::string> bypass_tunnels;  // `Bypass Tunnel Configuration`, up to five rows
    TeBinding binding{};                      // the binding the traffic mapping produced

    const std::string& name() const { return lsp_name; }
    bool starts_at(std::string_view node) const { return !hops.empty() && hops.front().node_name == node; }
    bool ends_at(std::string_view node) const { return !hops.empty() && hops.back().node_name == node; }
    std::optional<std::size_t> hop_index_of(std::string_view node) const;
};

// The scenario-wide path list. One per scenario; every node's MPLS process reads the same list.
class PathList {
public:
    // Adds a path and returns its stable id. Ids rise in creation order.
    process::ObjId add(PathObject p);
    PathObject* by_objid(process::ObjId id);
    const PathObject* by_objid(process::ObjId id) const;
    PathObject* by_name(std::string_view name);
    const PathObject* by_name(std::string_view name) const;
    // Every path, in creation order: the order in which LSPs are signalled.
    const std::vector<PathObject>& all() const { return paths_; }
    std::vector<PathObject>& all() { return paths_; }
    // Paths whose hop list names `node`, in creation order.
    std::vector<process::ObjId> associated_with(std::string_view node) const;
    // Paths whose FIRST hop is `node` ("op_topo_assoc_count(node, OUT, PATH)").
    std::size_t count_starting_at(std::string_view node) const;
    bool any_dynamic() const;
    std::size_t size() const { return paths_.size(); }

private:
    std::vector<PathObject> paths_;
    std::map<std::string, std::size_t, std::less<>> by_name_;
};

// The label the protected LSP recorded for `node` (`mpls_label_from_lsp_hop_get`, spec 22.3).
// A node that is not in the LSP's hop list, or whose hop recorded no label, yields the null
// label, because that is the value the reference model's result variable is initialised to and
// the point of local repair writes the result into the shim header unconditionally.
std::int32_t label_from_lsp_hop_get(const PathObject& lsp, std::string_view node);

// ---- 16.2 resource classes -------------------------------------------------------------------
// A node's `Resource Class Configuration`: 32 predefined names mapped onto bit numbers.
class ResourceClasses {
public:
    ResourceClasses();  // Resource_Class_0 .. Resource_Class_31 mapped onto bits 0..31
    void set(std::string name, std::int32_t bit);
    // `mpls_support_rc_bit_num_get`: -1 when the name is unknown.
    std::int32_t bit_num_get(std::string_view name) const;
    // `mpls_support_resource_class_bit_string_get`: the 32-bit mask of a comma-separated list.
    std::uint32_t bit_string_get(std::string_view csv) const;
    const std::map<std::string, std::int32_t, std::less<>>& all() const { return m_; }

private:
    std::map<std::string, std::int32_t, std::less<>> m_;
};

// `cspf_rc_constraint_conformance_check`: the single predicate applied at every hop, and it
// takes exactly these three masks. An interface conforms when it carries none of the excluded
// classes and at least one of the included ones; an empty include mask includes everything.
// `ConstraintInfo::include_all` is configured but read by nothing, exactly as in the reference
// model, whose exported predicate has no such parameter (spec 16.2, 26).
bool rc_constraint_conformance_check(std::uint32_t intf_rc, std::uint32_t include_rc, std::uint32_t exclude_rc);

// ---- 6.3 which signalling protocol starts ----------------------------------------------------
struct SignallingChoice {
    bool any_dynamic = false;
    bool start_rsvp = false;
    bool start_cr_ldp = false;
};
// `mpls_dynamic_lsps_signaling_protocol_invoke`: the protocol choice is scenario-wide and read
// once; RSVP is only started on a node whose IP module is a gateway, CR-LDP has no such test;
// the loop breaks after the first dynamic LSP found.
SignallingChoice signalling_protocol_invoke(const PathList& paths, std::int32_t scenario_protocol, bool is_gateway);

}  // namespace netlab::mpls
