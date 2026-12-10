#include "netlab/bgp/config.hpp"

#include <algorithm>

namespace netlab::bgp {

using process::AttrDef;
using process::AttrValue;

const NeighborAfConfig* NeighborConfig::family_of(AddrFamily f) const {
    const auto it = std::find_if(families.begin(), families.end(),
                                 [f](const NeighborAfConfig& a) { return a.family == f; });
    return it == families.end() ? nullptr : &*it;
}

const AddrFamilyConfig* BgpConfig::family_of(AddrFamily f) const {
    const auto it =
        std::find_if(families.begin(), families.end(), [f](const AddrFamilyConfig& a) { return a.family == f; });
    return it == families.end() ? nullptr : &*it;
}

double effective_mrai(const RouterConfig& router, const NeighborAfConfig* af, ConnType conn_type) {
    // The per-address-family value, falling back to the per-router value, falling back to the
    // 30/5 defaults (5.5). BGPC_MRAI_TIMER_FOR_IBGP is dead in the reference, so the iBGP
    // fallback is 5 seconds, not 30.
    if (af != nullptr && af->mrai > 0) return af->mrai;
    if (router.mrai > 0) return router.mrai;
    return conn_type == ConnType::Ebgp ? BGPC_DEFAULT_MRAI_EBGP : BGPC_DEFAULT_MRAI_IBGP;
}

double effective_hold_timer(const RouterConfig& router, const NeighborConfig& nbr) {
    return nbr.hold_timer > 0 ? nbr.hold_timer : router.hold_timer;
}

double effective_keepalive_timer(const RouterConfig& router, const NeighborConfig& nbr) {
    return nbr.keep_alive_timer > 0 ? nbr.keep_alive_timer : router.keep_alive_timer;
}

std::uint32_t send_community_flags(SendCommunity v) {
    switch (v) {
        case SendCommunity::Standard:
            return BGPC_CONN_AF_FLAG_SEND_COMM_EBGP | BGPC_CONN_AF_FLAG_SEND_COMM_IBGP;
        case SendCommunity::Extended:
            return BGPC_CONN_AF_FLAG_SEND_EXTCOMM_EBGP | BGPC_CONN_AF_FLAG_SEND_EXTCOMM_IBGP;
        case SendCommunity::Both:
            return BGPC_CONN_AF_FLAG_SEND_COMM_EBGP | BGPC_CONN_AF_FLAG_SEND_COMM_IBGP |
                   BGPC_CONN_AF_FLAG_SEND_EXTCOMM_EBGP | BGPC_CONN_AF_FLAG_SEND_EXTCOMM_IBGP;
        case SendCommunity::None:
        case SendCommunity::NotConfigured: break;
    }
    return 0;
}

bool next_hop_self_enabled(const NeighborConfig& nbr, const NeighborAfConfig* af) {
    const int per_family = af != nullptr ? af->next_hop_self : BGPC_NEXT_HOP_SELF_NOT_CONFIGURED;
    if (per_family != BGPC_NEXT_HOP_SELF_NOT_CONFIGURED) {
        // The per-family value is tested for being non-zero at all, not for "Enabled", so
        // `Disable Inherited` (2) turns next-hop-self ON (18.5).
        return per_family != BGPC_NEXT_HOP_SELF_DISABLED;
    }
    // The neighbour-level value, where only the exact `Enabled` counts. The router-level
    // attribute is never read (15.1.1).
    return nbr.next_hop_self == BGPC_NEXT_HOP_SELF_ENABLED;
}

netaddr::Ipv4Prefix network_statement_prefix(const NetworkStatement& n) {
    const unsigned len = n.prefix_length.value_or(n.address.classful_prefix_length());
    return netaddr::Ipv4Prefix{n.address, len};
}

bool update_source_unset(std::string_view s) {
    return s.empty() || s == kUpdateSourceNotUsed || s == kUpdateSourceDefault;
}

std::vector<std::string_view> unread_router_attributes() {
    // 15.1.1: the flow-analysis-only group. Published so a scenario that carries them loads, and
    // deliberately never read by either process model.
    return {
        "MED Comparison",
        "AS Path Consideration",
        "Router ID Consideration",
        "Missing AS Path",
        "Missing MED",
        "MED Confed Comparison",
        "Cost Community Consideration",
        "Graceful Restart Status",
        "Purge Time",
        "Restart Time",
        "Stalepath Time",
        "Graceful Reset",
        "Log Neighbor Changes",
        "Maximum Neighbor",
        "Redistribute Internal",
        "Update Delay Value",
        "Update Delay Always",
        "Write Limit Group Limit",
        "Write Limit Global Limit",
        "Write Limit Desynchronize",
        "Min AS Origination Interval",
        "Enforce First AS",
        "Session Open Mode",
        "Shutdown",
        "TTL Security",
        "Prefix Limit",
        "Socket Receive Buffer Size",
        "Socket Send Buffer Size",
        "BGP Size",
        "External Paths",
        "Default Information Originate",
    };
}

std::vector<AttrDef> declare_attributes() {
    std::vector<AttrDef> out;
    const auto num = [&out](std::string_view name, double def, std::string units, std::string doc,
                            std::vector<std::pair<std::string, double>> symbols = {}) {
        out.push_back(AttrDef{std::string(name), AttrValue{def}, std::move(units), std::move(doc),
                              std::move(symbols)});
    };
    const auto str = [&out](std::string_view name, std::string def, std::string doc) {
        out.push_back(AttrDef{std::string(name), AttrValue{std::move(def)}, "", std::move(doc), {}});
    };

    str(attr_name::status, "Disabled",
        "Enabled / Disabled. Never read by either process model: `disabled` comes only from the "
        "router-id and interface-count test (3.2)");
    num(attr_name::start_time, kDefaultStartTime, "seconds", "a distribution attribute, default constant (70)");
    num(attr_name::as_number, BGPC_AS_NUM_AUTO_ASSGN, "",
        "read from the IP module, not from a BGP attribute; -1 = Auto Assigned",
        {{"Auto Assigned", BGPC_AS_NUM_AUTO_ASSGN}});
    num(attr_name::scan_time, kDefaultScanTime, "seconds", "the periodic scan's period",
        {{"Not Configured", BGPC_TIMER_SCAN_NOT_USED}});
    num(attr_name::hold_timer, kDefaultHoldTimer, "seconds", "min 3, max 4294967295",
        {{"30", 30}, {"60", 60}, {"90", 90}, {"180", 180}});
    num(attr_name::keep_alive_timer, kDefaultKeepAliveTimer, "seconds",
        "the attribute's own description claims it has no simulation effect, which is false: it "
        "is every connection's starting keepalive interval and hold/3 only ever lowers it (5.4)",
        {{"15", 15}, {"30", 30}, {"60", 60}});
    num(attr_name::connect_retry_timer, kDefaultConnectRetryTimer, "seconds", "min 1",
        {{"120", 120}, {"200", 200}});
    num(attr_name::mrai, kDefaultRouterMrai, "seconds", "the router-wide MRAI fallback",
        {{"30", 30}, {"60", 60}, {"90", 90}});
    num(attr_name::confed_id, BGPC_INVALID_CONFED_ID, "", "-1 = not in a confederation",
        {{"Unassigned", BGPC_INVALID_CONFED_ID}});
    str(attr_name::cluster_id, "Not Configured", "setting it makes the node a route reflector");
    str(attr_name::client_to_client_reflection, "Enabled", "Enabled / Disabled");
    str(attr_name::send_community, "None", "None / Both / Standard / Extended");
    num(attr_name::next_hop_self, BGPC_NEXT_HOP_SELF_DISABLED, "",
        "router level: Disabled by default, and never read by either process model -- "
        "next-hop-self is resolved per neighbour per family (11.3, 15.1.1)",
        {{"Disabled", BGPC_NEXT_HOP_SELF_DISABLED},
         {"Enabled", BGPC_NEXT_HOP_SELF_ENABLED},
         {"Disable Inherited", BGPC_NEXT_HOP_SELF_DISABLE_INHERITED}});
    num(attr_name::default_metric, BGPC_REDIST_METRIC_NOT_CONFIGURED, "", "router level",
        {{"Not Configured", static_cast<double>(BGPC_REDIST_METRIC_NOT_CONFIGURED)}});
    num(attr_name::failure_detection_mode, BGPC_FAST_EXTERNAL_FALLOVER, "",
        "the first symbol is the default, so fast external fallover is ON by default (15.1)",
        {{"Fast External Fallover", BGPC_FAST_EXTERNAL_FALLOVER}, {"Not Configured", 1}, {"Timer Triggered", 2}});
    // 15.1.1: accepted and ignored.
    for (std::string_view name : unread_router_attributes()) {
        out.push_back(AttrDef{std::string(name), AttrValue{std::string("Not Configured")}, "",
                              "flow-analysis / configuration-import only; never read by the process model",
                              {}});
    }
    return out;
}

}  // namespace netlab::bgp
