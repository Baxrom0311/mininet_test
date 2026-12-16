#include "netlab/mpls/attributes.hpp"

#include <format>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "netlab/mpls/processes.hpp"
#include "netlab/process/kp.hpp"

namespace netlab::mpls::attr {

double lifetime_multiplier_from_symbol(std::string_view symbol) {
    for (const auto& [name, value] : kLifetimeMultiplierSymbols) {
        if (name == symbol) return value;
    }
    return 3.0;  // the documented default
}

// ---- the published attribute interfaces (spec 18) ----------------------------------------------

namespace {

using process::AttrDef;
using process::AttrValue;
using Symbols = std::vector<std::pair<std::string, double>>;

AttrDef a_int(std::string_view name, std::int64_t v, std::string_view units, std::string_view doc,
              Symbols syms = {}) {
    return AttrDef{std::string(name), AttrValue{v}, std::string(units), std::string(doc), std::move(syms)};
}
AttrDef a_dbl(std::string_view name, double v, std::string_view units, std::string_view doc,
              Symbols syms = {}) {
    return AttrDef{std::string(name), AttrValue{v}, std::string(units), std::string(doc), std::move(syms)};
}
AttrDef a_str(std::string_view name, std::string_view v, std::string_view units, std::string_view doc,
              Symbols syms = {}) {
    return AttrDef{std::string(name), AttrValue{std::string(v)}, std::string(units), std::string(doc),
                   std::move(syms)};
}
Symbols toggle_symbols() { return {{std::string(frr_disabled), 0.0}, {std::string(frr_enabled), 1.0}}; }

// `MPLS Parameters` and `LDP Parameters` both hold a leaf called `Status`. `AttrDef` is flat, so
// the two are declared -- and read -- under the dotted path the specification names them by, the
// same way `SPF Calculation Parameters.Style` is spelled out in the ospf module. Every other leaf
// of spec 18 is unique across the four models and keeps its own name.
const std::string& mpls_parameters_status() {
    static const std::string s = std::string(mpls_parameters) + "." + std::string(mpls_status);
    return s;
}
const std::string& ldp_parameters_status() {
    static const std::string s = std::string(ldp_parameters) + "." + std::string(mpls_status);
    return s;
}
Symbols numeric_symbols(std::span<const double> values) {
    Symbols s;
    for (double v : values) {
        std::string label = std::format("{}", v);
        s.emplace_back(std::move(label), v);
    }
    return s;
}

// One override step: read the attribute, apply it only when it differs from the default this
// model declared for it. The `op_ima_*` accessors need an active process context, which is where
// `apply_attribute_overrides` is called from.
std::optional<double> changed_dbl(process::ObjId obj, std::string_view name, double decl) {
    auto v = process::kp::op_ima_obj_attr_get_dbl(obj, name);
    if (!v || *v == decl) return std::nullopt;
    return *v;
}
std::optional<bool> changed_toggle(process::ObjId obj, std::string_view name, bool decl) {
    auto v = process::kp::op_ima_obj_attr_get_toggle(obj, name);
    if (!v || *v == decl) return std::nullopt;
    return *v;
}
std::optional<double> changed_sim_dbl(std::string_view name, double decl) {
    if (!process::kp::op_ima_sim_attr_exists(name).value_or(false)) return std::nullopt;
    auto v = process::kp::op_ima_sim_attr_get_dbl(name);
    if (!v || *v == decl) return std::nullopt;
    return *v;
}
std::optional<std::int32_t> changed_sim_int(std::string_view name, std::int32_t decl) {
    if (!process::kp::op_ima_sim_attr_exists(name).value_or(false)) return std::nullopt;
    auto v = process::kp::op_ima_sim_attr_get_int32(name);
    if (!v || *v == decl) return std::nullopt;
    return *v;
}

}  // namespace

const std::vector<AttrDef>& mgr_attribute_defs() {
    static const std::vector<AttrDef> defs = [] {
        const SimulationDefaults sim{};
        const MplsParametersDefaults p{};
        std::vector<AttrDef> d;
        // -- 18.2 simulation attributes ---------------------------------------------------------
        d.push_back(a_dbl(sim_ldp_discovery_start, sim.ldp_discovery_start_time, "seconds",
                          "simulation attribute: a negative value means LDP discovery never starts at all"));
        d.push_back(a_dbl(sim_ldp_discovery_end, sim.ldp_discovery_end_time, "seconds",
                          "simulation attribute: link hellos stop before this time"));
        d.push_back(a_dbl(sim_lsp_start, sim.lsp_start_time, "seconds",
                          "simulation attribute: default establishment time of a dynamic LSP"));
        d.push_back(a_dbl(sim_cspf_retry, sim.cspf_retry_timer, "seconds",
                          "simulation attribute: CR-LDP LSP retry period"));
        d.push_back(a_int(sim_lsp_signaling_protocol, sim.lsp_signaling_protocol, "",
                          "simulation attribute: which protocol signals a dynamic LSP",
                          {{"CR-LDP", static_cast<double>(MPLSC_LSP_SIGNALING_PROTOCOL_CR_LDP)},
                           {"RSVP-TE", static_cast<double>(MPLSC_LSP_SIGNALING_PROTOCOL_RSVP)}}));
        d.push_back(a_int(sim_config_log_limit, sim.config_log_limit, "",
                          "simulation attribute: cap on MPLS configuration log entries"));
        d.push_back(a_int(sim_ldp_log_limit, sim.ldp_log_limit, "",
                          "simulation attribute: cap on MPLS LDP log entries"));
        // -- 18.3 `MPLS Parameters` ----------------------------------------------------------------
        d.push_back(a_int(mpls_parameters_status(), p.status ? 1 : 0, "",
                          "whether MPLS runs on this node", toggle_symbols()));
        d.push_back(a_str(label_space_allocation, label_space_global, "",
                          "one label space for the node, or one per interface",
                          {{std::string(label_space_global), 0.0}, {std::string(label_space_interface), 1.0}}));
        d.push_back(a_str(exp_phb, standard_mappings, "",
                          "named EXP-to-per-hop-behaviour map, defined on an `MPLS_Config` node"));
        d.push_back(a_str(exp_drop_precedence, standard_mappings, "",
                          "named EXP-to-drop-precedence map, defined on an `MPLS_Config` node"));
        d.push_back(a_str(fast_reroute_status, frr_use_lsp, "",
                          "node-wide fast-reroute switch, or `Use LSP Configuration` to leave it per LSP",
                          {{std::string(frr_disabled), 0.0},
                           {std::string(frr_enabled), 1.0},
                           {std::string(frr_use_lsp), static_cast<double>(FRR_STATUS_PER_LSP_CONFIG)}}));
        d.push_back(a_str(traffic_mapping_configuration, "Default", "",
                          "how traffic is bound to a trunk or an LSP"));
        d.push_back(a_str(interface_information, "None", "",
                          "per-interface MPLS rows; installed through `MplsSetup` and `NodeData`"));
        d.push_back(a_str(resource_class_configuration, "Default", "",
                          "the 32 rows `Resource_Class_0` .. `Resource_Class_31`"));
        d.push_back(a_str(announce_igp_shortcuts, std::string_view(none), "",
                          "whether the IGP announces LSPs as shortcuts"));
        d.push_back(a_str(traffic_engineering_configuration, "Default", "",
                          "the node's traffic-engineering parameters"));
        d.push_back(a_str(diffserv_te_parameters, "Not Configured", "", "no simulation effect"));
        d.push_back(a_str(revert_timer, frr_use_lsp, "seconds",
                          "no simulation effect; documented as Juniper-only"));
        d.push_back(a_str(traffic_engineering, "bgp", "", "no simulation effect; Juniper-only"));
        d.push_back(a_str(reoptimization_parameters, "Default", "", "no simulation effect"));
        d.push_back(a_dbl("Reoptimization Parameters.Reoptimization Time", p.reoptimization_time, "seconds",
                          "no simulation effect"));
        d.push_back(a_dbl("Reoptimization Parameters.Delay.Cleanup Delay", p.reoptimization_cleanup_delay,
                          "seconds", "no simulation effect"));
        d.push_back(a_dbl("Reoptimization Parameters.Delay.Installation Delay",
                          p.reoptimization_installation_delay, "seconds", "no simulation effect"));
        d.push_back(a_dbl(retry_timer_attr, p.retry_timer, "seconds",
                          "how long an LSP waits before another establishment attempt; range 30..600"));
        d.push_back(a_str(layer_2_switching, std::string_view(none), "", "no simulation effect"));
        // The per-interface row of `MPLS Parameters.Interface Information` (18.3).
        d.push_back(a_int("Interface Information.Status", p.iface_status ? 1 : 0, "",
                          "whether MPLS runs on this interface", toggle_symbols()));
        d.push_back(a_str(iface_te_link_cost, unspecified, "",
                          "traffic-engineering cost of the link terminating on this interface"));
        d.push_back(a_str(iface_supported_resource_classes, unspecified, "",
                          "the resource classes this link is a member of"));
        d.push_back(a_str(iface_bypass_tunnel_configuration, not_used, "",
                          "up to five `LSP Name` rows naming the bypass tunnels of this interface"));
        d.push_back(a_str(iface_srlg_membership, "Not Configured", "", "no simulation effect"));
        d.push_back(a_str(iface_passive_interface, "Not Configured", "", "no simulation effect"));
        d.push_back(a_str(iface_flooding_thresholds, "Default", "",
                          "the occupancy steps at which the link re-floods its reservable bandwidth"));
        d.push_back(a_str(iface_subinterface_information, std::string_view(none), "",
                          "the same per-interface attributes repeated for subinterfaces"));
        return d;
    }();
    return defs;
}

const std::vector<AttrDef>& config_attribute_defs() {
    static const std::vector<AttrDef> defs = [] {
        std::vector<AttrDef> d;
        // -- 18.1 the `MPLS_Config` node ----------------------------------------------------------
        d.push_back(a_str(traffic_trunk_definitions, std::string_view(none), "",
                          "named traffic trunks: a traffic profile, an out-of-profile action and a class"));
        d.push_back(a_str(fec_specifications, std::string_view(none), "",
                          "the forwarding equivalence classes this network recognises"));
        d.push_back(a_str(exp_phb, standard_mappings, "", "named EXP-to-per-hop-behaviour maps"));
        d.push_back(a_str(exp_drop_precedence, standard_mappings, "",
                          "named EXP-to-drop-precedence maps"));
        d.push_back(a_str(lsp_specification_file, std::string_view(none), "",
                          "a file of statically specified LSPs"));
        // The name the node model promotes `Traffic Trunk Definitions` under, deliberately
        // different from the module's own (spec 18.1).
        d.push_back(a_str(traffic_trunk_profiles, std::string_view(none), "",
                          "the name the node model promotes `Traffic Trunk Definitions` under"));
        return d;
    }();
    return defs;
}

const std::vector<AttrDef>& ldp_attribute_defs() {
    static const std::vector<AttrDef> defs = [] {
        const LdpParametersDefaults p{};
        std::vector<AttrDef> d;
        // -- 18.4 `LDP Parameters` -------------------------------------------------------------
        d.push_back(a_int(ldp_parameters_status(), p.status ? 1 : 0, "",
                          "whether LDP runs on this node; documented as not affecting CR-LDP",
                          toggle_symbols()));
        d.push_back(a_str(ldp_router_id, "Not Specified", "", "no simulation effect"));
        d.push_back(a_str(ldp_discovery_configuration, "Default", "",
                          "`Default` or `No Discovery`"));
        d.push_back(a_int(ldp_link_hellos, p.discovery.link_hellos ? 1 : 0, "",
                          "periodic hellos on every outgoing link: how LDP finds its direct neighbours",
                          toggle_symbols()));
        d.push_back(a_dbl(ldp_link_hello_interval, p.discovery.link_hello_interval, "seconds",
                          "gap between two successive link hellos"));
        d.push_back(a_dbl(ldp_link_hello_hold_time, p.discovery.link_hello_hold_time, "seconds",
                          "a hello adjacency is removed after this long without a hello"));
        d.push_back(a_int(ldp_targeted_hellos, p.discovery.targeted_hellos ? 1 : 0, "",
                          "hellos to an LSR that is not directly connected", toggle_symbols()));
        d.push_back(a_dbl(ldp_targeted_hello_interval, p.targeted_hello_interval, "seconds",
                          "no simulation effect"));
        d.push_back(a_dbl(ldp_targeted_hello_hold_time, p.targeted_hello_hold_time, "seconds",
                          "no simulation effect"));
        d.push_back(a_str(ldp_targeted_hello_receive_filters, std::string_view(none), "",
                          "no simulation effect"));
        d.push_back(a_str(ldp_backoff_delay, "Default", "", "no simulation effect"));
        d.push_back(a_dbl("Backoff Delay.Initial Delay", p.backoff_initial_delay, "seconds",
                          "no simulation effect"));
        d.push_back(a_dbl("Backoff Delay.Maximum Delay", p.backoff_maximum_delay, "seconds",
                          "no simulation effect"));
        d.push_back(a_str(ldp_session_configuration, "Default", "",
                          "`Default` or `No Keepalive Messages`"));
        // Both session timers arrive as -1.0: their defaults are symbols whose mapped value is
        // negative, not the 0.0 their numeric slot holds (spec 18.4).
        d.push_back(a_dbl(ldp_keepalive_interval, p.session.keepalive_interval, "seconds",
                          "gap between keepalives on an established session",
                          {{std::string(symbol_no_keepalive_messages), -1.0}}));
        d.push_back(a_dbl(ldp_hold_time, p.session.hold_time, "seconds",
                          "a session is torn down after this long without a keepalive",
                          {{std::string(symbol_none), -1.0}}));
        d.push_back(a_str(ldp_protection, std::string_view(frr_disabled), "", "no simulation effect"));
        d.push_back(a_dbl("Protection.Duration", p.protection_duration_hours, "hours",
                          "no simulation effect"));
        d.push_back(a_str(ldp_recovery_configuration, "Default", "",
                          "how a link or a node failure is detected"));
        d.push_back(a_str(ldp_link_failure_detection, symbol_through_loss_of_signal, "",
                          "a link failure is seen at once, or only when keepalives stop",
                          {{std::string(symbol_through_loss_of_signal), 0.0},
                           {std::string(symbol_through_keepalives), 1.0}}));
        d.push_back(a_str(ldp_node_failure_detection, symbol_immediate, "",
                          "a node failure is seen at once, or only when keepalives stop",
                          {{std::string(symbol_immediate), 0.0},
                           {std::string(symbol_through_keepalives), 1.0}}));
        d.push_back(a_str(ldp_label_configuration, "Default", "", "no simulation effect"));
        d.push_back(a_str(ldp_advertisement_policies, std::string_view(none), "", "no simulation effect"));
        d.push_back(a_str(ldp_target_lsr_name, "", "",
                          "one row of `Targeted Hellos`: the LSR this node sends targeted hellos to"));
        d.push_back(a_str(ldp_hello_mode, "", "", "whether that row sends, accepts or does both"));
        d.push_back(a_int("Interface Information.Status", 0, "",
                          "whether LDP runs on this interface", toggle_symbols()));
        return d;
    }();
    return defs;
}

const std::vector<AttrDef>& rsvp_attribute_defs() {
    static const std::vector<AttrDef> defs = [] {
        const RsvpParametersDefaults p{};
        const MplsSetup s{};
        std::vector<AttrDef> d;
        // -- 18.5 `RSVP Protocol Parameters` ------------------------------------------------------
        d.push_back(a_dbl(rsvp_waiting_time, p.waiting_time, "seconds",
                          "how long a path refresh is deferred after a routing-table change",
                          numeric_symbols(kWaitingTimeSymbols)));
        d.push_back(a_dbl(rsvp_refresh_interval, p.refresh_interval, "seconds",
                          "gap between successive Path and Resv refreshes",
                          numeric_symbols(kRefreshIntervalSymbols)));
        // The symbol `4` is stored with the value 3.0: a user who selects 4 gets 3 (spec 18.5).
        d.push_back(a_dbl(rsvp_lifetime_multiplier, p.lifetime_multiplier, "",
                          "a state unrefreshed for refresh interval x this many seconds expires; "
                          "the symbol `4` is stored with the value 3, as in the reference",
                          [] {
                              Symbols sy;
                              for (const auto& [n, v] : kLifetimeMultiplierSymbols) sy.emplace_back(n, v);
                              return sy;
                          }()));
        d.push_back(a_dbl(rsvp_blockade_multiplier, p.blockade_multiplier, "",
                          "blockade state lives for the refresh period times this",
                          numeric_symbols(kBlockadeMultiplierSymbols)));
        d.push_back(a_str(rsvp_preemption, "Normal", "", "no simulation effect"));
        d.push_back(a_str(rsvp_authentication, std::string_view(frr_disabled), "", "no simulation effect"));
        d.push_back(a_dbl("Authentication.Life Time", p.authentication_life_time, "seconds",
                          "no simulation effect"));
        d.push_back(a_str(rsvp_neighbor_configuration, "Not Configured", "", "no simulation effect"));
        d.push_back(a_str(rsvp_graceful_restart, std::string_view(frr_disabled), "", "no simulation effect"));
        d.push_back(a_dbl("Graceful Restart.Restart Time", p.graceful_restart_time, "seconds",
                          "no simulation effect"));
        d.push_back(a_dbl("Graceful Restart.Refresh Interval", p.graceful_refresh_interval_ms,
                          "milliseconds", "no simulation effect"));
        d.push_back(a_int("Graceful Restart.Refresh Misses", p.graceful_refresh_misses, "",
                          "no simulation effect"));
        d.push_back(a_str(rsvp_prefix_filtering, "Not Configured", "", "no simulation effect"));
        // The per-interface rows.
        d.push_back(a_int(rsvp_iface_status, 0, "", "whether RSVP runs on this interface; off by "
                          "default on every interface", toggle_symbols()));
        d.push_back(a_str(rsvp_max_reservable_bw, p.max_reservable_bw, "",
                          "a percentage of the link rate or a bit/sec value; the shipped default is "
                          "100%, not the 75% the attribute's own description recommends",
                          {{"75%", 75.0}, {"100%", 100.0}}));
        d.push_back(a_str(rsvp_max_bandwidth_per_flow, p.max_bandwidth_per_flow, "",
                          "a percentage of `Maximum Reservable BW` or a bit/sec value; -1 is shown as "
                          "`Maximum Reservable Bandwidth`",
                          {{"Maximum Reservable Bandwidth", -1.0}}));
        // -- this port's own two switches ---------------------------------------------------------
        d.push_back(a_int(rsvp_jitter, s.rsvp_jitter ? 1 : 0, "",
                          "scale each refresh by 0.5 + uniform(0,1), as spec 13.5 describes",
                          toggle_symbols()));
        d.push_back(a_int(rsvp_sim_efficiency, s.rsvp_sim_efficiency ? 1 : 0, "",
                          "silence the periodic Path and Resv refreshes", toggle_symbols()));
        return d;
    }();
    return defs;
}

void apply_attribute_overrides(process::ObjId module, MplsSetup& setup) {
    const SimulationDefaults sim{};
    const MplsParametersDefaults mp{};
    const LdpParametersDefaults lp{};
    const RsvpParametersDefaults rp{};
    const MplsSetup sd{};
    // -- 18.2 the simulation attributes -------------------------------------------------------
    if (auto v = changed_sim_dbl(sim_ldp_discovery_start, sim.ldp_discovery_start_time)) {
        setup.ldp_discovery_start_time = *v;
    }
    if (auto v = changed_sim_dbl(sim_ldp_discovery_end, sim.ldp_discovery_end_time)) {
        setup.ldp_discovery_end_time = *v;
    }
    if (auto v = changed_sim_dbl(sim_lsp_start, sim.lsp_start_time)) setup.lsp_start_time = *v;
    if (auto v = changed_sim_dbl(sim_cspf_retry, sim.cspf_retry_timer)) setup.cspf_retry_timer = *v;
    if (auto v = changed_sim_int(sim_lsp_signaling_protocol, sim.lsp_signaling_protocol)) {
        setup.lsp_signaling_protocol = *v;
    }
    if (auto v = changed_sim_int(sim_config_log_limit, sim.config_log_limit)) {
        setup.mpls_config_log_limit = *v;
    }
    if (auto v = changed_sim_int(sim_ldp_log_limit, sim.ldp_log_limit)) setup.mpls_ldp_log_limit = *v;
    // -- 18.3, 18.4, 18.5: the node-wide scalars. Each is read off the module the manager runs in;
    // a node whose MPLS, LDP and RSVP modules are separate carries the same setup record under
    // each of their object ids, which is what `mplsnet.hpp` already installs.
    if (auto v = changed_toggle(module, mpls_parameters_status(), mp.status)) setup.mpls_status = *v;
    if (auto v = changed_toggle(module, ldp_parameters_status(), lp.status)) setup.ldp_status = *v;
    if (auto v = changed_toggle(module, ldp_link_hellos, lp.discovery.link_hellos)) {
        setup.discovery.link_hellos = *v;
    }
    if (auto v = changed_dbl(module, ldp_link_hello_interval, lp.discovery.link_hello_interval)) {
        setup.discovery.link_hello_interval = *v;
    }
    if (auto v = changed_dbl(module, ldp_link_hello_hold_time, lp.discovery.link_hello_hold_time)) {
        setup.discovery.link_hello_hold_time = *v;
    }
    if (auto v = changed_toggle(module, ldp_targeted_hellos, lp.discovery.targeted_hellos)) {
        setup.discovery.targeted_hellos = *v;
    }
    if (auto v = changed_dbl(module, ldp_keepalive_interval, lp.session.keepalive_interval)) {
        setup.session.keepalive_interval = *v;
    }
    if (auto v = changed_dbl(module, ldp_hold_time, lp.session.hold_time)) setup.session.hold_time = *v;
    if (auto v = changed_dbl(module, rsvp_waiting_time, rp.waiting_time)) setup.rsvp_waiting_time = *v;
    if (auto v = changed_dbl(module, rsvp_refresh_interval, rp.refresh_interval)) {
        setup.rsvp_refresh_interval = *v;
    }
    if (auto v = changed_dbl(module, rsvp_lifetime_multiplier, rp.lifetime_multiplier)) {
        setup.rsvp_lifetime_multiplier = *v;
    }
    if (auto v = changed_dbl(module, rsvp_blockade_multiplier, rp.blockade_multiplier)) {
        setup.rsvp_blockade_multiplier = *v;
    }
    if (auto v = changed_toggle(module, rsvp_jitter, sd.rsvp_jitter)) setup.rsvp_jitter = *v;
    if (auto v = changed_toggle(module, rsvp_sim_efficiency, sd.rsvp_sim_efficiency)) {
        setup.rsvp_sim_efficiency = *v;
    }
}

}  // namespace netlab::mpls::attr
