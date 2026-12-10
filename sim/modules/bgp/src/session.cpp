#include "netlab/bgp/session.hpp"

#include <algorithm>
#include <memory>

namespace netlab::bgp {

std::string_view to_string(LogKind k) {
    switch (k) {
        case LogKind::TransportOpenUnsuccessful: return "bgp_transport_open_unsuccessful";
        case LogKind::MaxConnectRetryCountReached: return "bgp_max_connect_retry_count_reached";
        case LogKind::HoldTimerValueChanged: return "bgp_hold_timer_value_changed";
        case LogKind::AttemptToCreateDuplicateConnection: return "bgp_attempt_to_create_duplicate_connection";
        case LogKind::AttemptToCreateBadConnection: return "bgp_attempt_to_create_bad_connection";
        case LogKind::ConnectionAttemptFromUnallowedAddress: return "bgp_connection_attempt_from_unallowed_addess";
        case LogKind::UnmatchedConnectionRequestReceived: return "bgp_unmatched_connection_request_received_warn";
        case LogKind::ConnNoLocalInterface: return "bgp_conn_no_local_interface";
        case LogKind::AsNumberMismatchError: return "bgp_as_number_mismatch_error";
        case LogKind::InvalidRemoteAsNumberForNeighbor: return "bgp_invalid_remote_as_number_for_neighbor";
        case LogKind::UnassignedRemoteAsNumber: return "bgp_unassigned_remote_as_number";
        case LogKind::InvalidUpdateSource: return "bgp_invalid_update_source";
        case LogKind::NonDirectlyConnectedEbgpNeighbor: return "bgp_non_directly_connected_ebgp_neighbor";
        case LogKind::NoRtrId: return "bgp_no_rtr_id";
        case LogKind::PktBeingIgnored: return "bgp_pkt_being_ignored";
        case LogKind::RoutingPoliciesEnforcedWarning: return "bgp_routing_policies_enforced_warning";
        case LogKind::InvalidRouteMapLabelForNeighbor: return "bgp_invalid_route_map_label_for_neighbor";
        case LogKind::RouteMapLabelUnspecified: return "bgp_route_map_label_unspecified";
        case LogKind::InvalidRouteMapEntry: return "bgp_invalid_route_map_entry";
        case LogKind::InvalidNextLabel: return "bgp_invalid_next_label";
        case LogKind::InvalidMatchPropertyConditionCombo: return "bgp_invalid_match_property_condition_combo";
        case LogKind::InvalidSetAttributeOperationCombo: return "bgp_invalid_set_attribute_operation_combo";
        case LogKind::InvalidIpAddrValue: return "bgp_invalid_ip_addr_value";
        case LogKind::InvalidCommunityListNumber: return "bgp_invalid_community_list_number";
        case LogKind::InvalidCommunityNumberString: return "bgp_invalid_community_number_string";
        case LogKind::InvalidSetCommunityValue: return "bgp_invalid_set_community_value";
        case LogKind::InvaidNetworkAddress: return "bgp_invaid_network_address";
        case LogKind::InvaidSubnetMask: return "bgp_invaid_subnet_mask";
        case LogKind::ClientListEmpty: return "bgp_client_list_empty";
        case LogKind::NoIpv4AddrFamily: return "bgp_no_ipv4_addr_family";
        case LogKind::UnsupportedAddrFamily: return "bgp_unsupported_addr_family";
        case LogKind::RouteFileNotSpecified: return "bgp_route_file_not_specified";
        case LogKind::RouteFileDoesNotExist: return "bgp_route_file_does_not_exist";
        case LogKind::InvalidLineInRouteFile: return "bgp_invalid_line_in_route_file";
        case LogKind::NoValidLspBetweenNodes: return "bgp_no_valid_lsp_between_nodes";
        case LogKind::NoConnToMsfcAltNbr: return "bgp_no_conn_to_msfc_alt_nbr";
    }
    return "?";
}

// ---- 5.5 the MRAI delay store -----------------------------------------------------------------

bool MraiStore::check(const MpPrefix& prefix, const Env& env, RteEntryPtr rte) {
    const double jitter = env.jitter ? env.jitter() : 0.0;
    const SimTime deadline = env.now + SimTime::from_seconds(env.mrai_seconds + jitter);
    const auto it = elems_.find(prefix);
    if (it == elems_.end()) {
        // The FIRST advertisement of a prefix to a peer is never delayed, and the clock starts
        // at that moment.
        Elem e;
        e.earliest_mrai_compliant_time = deadline;
        elems_.emplace(prefix, std::move(e));
        return BGPC_MRAI_COMPLIANT;
    }
    Elem& e = it->second;
    if (e.earliest_mrai_compliant_time <= env.now) {
        e.earliest_mrai_compliant_time = deadline;
        e.rte_entry.reset();
        e.event_pending = false;
        return BGPC_MRAI_COMPLIANT;
    }
    // Not compliant: stash the route -- REPLACING whatever was held, never queueing -- and make
    // sure a send event is pending for the earliest compliant time.
    e.rte_entry = std::move(rte);
    if (!e.event_pending) {
        e.event_pending = true;
        if (env.ensure_event) env.ensure_event(e.earliest_mrai_compliant_time);
    }
    return BGPC_MRAI_NONCOMPLIANT;
}

bool MraiStore::purge_one(const MpPrefix& prefix, const Env& env) {
    const auto it = elems_.find(prefix);
    if (it != elems_.end()) {
        const bool had = it->second.rte_entry != nullptr;
        // The entry itself STAYS, with its deadline untouched; only the held route goes. Our MRAI
        // send event is a procedure call that simply invokes the child, so there is nothing to
        // cancel: the child finds nothing due and does nothing.
        it->second.rte_entry.reset();
        it->second.event_pending = false;
        return had;
    }
    Elem e;
    const double jitter = env.jitter ? env.jitter() : 0.0;
    e.earliest_mrai_compliant_time = env.now + SimTime::from_seconds(env.mrai_seconds + jitter);
    elems_.emplace(prefix, std::move(e));
    return false;
}

std::size_t MraiStore::purge(std::span<const MpPrefix> withdrawn) {
    std::size_t gone = 0;
    for (const MpPrefix& p : withdrawn) {
        const auto it = elems_.find(p);
        if (it == elems_.end()) continue;
        if (it->second.rte_entry) ++gone;
        it->second.rte_entry.reset();
        it->second.event_pending = false;
    }
    return gone;
}

std::vector<RteEntryPtr> MraiStore::take_due(const Env& env) {
    std::vector<RteEntryPtr> out;
    // Prefix order, because the map is ordered: the emission order is a pure function of the
    // contents (19.6).
    for (auto& [prefix, e] : elems_) {
        if (!e.rte_entry || e.earliest_mrai_compliant_time > env.now) continue;
        out.push_back(e.rte_entry);
        e.rte_entry.reset();
        e.event_pending = false;
        // A fresh interval starts the moment the delayed route goes out.
        const double jitter = env.jitter ? env.jitter() : 0.0;
        e.earliest_mrai_compliant_time = env.now + SimTime::from_seconds(env.mrai_seconds + jitter);
    }
    return out;
}

bool MraiStore::reset_deadline(const MpPrefix& prefix, SimTime at) {
    const auto it = elems_.find(prefix);
    if (it == elems_.end()) return false;
    it->second.earliest_mrai_compliant_time = at;
    return true;
}

std::optional<SimTime> MraiStore::next_deadline() const {
    std::optional<SimTime> best;
    for (const auto& [prefix, e] : elems_) {
        if (!e.rte_entry) continue;
        if (!best || e.earliest_mrai_compliant_time < *best) best = e.earliest_mrai_compliant_time;
    }
    return best;
}

// ---- LocalSystemInfo --------------------------------------------------------------------------

PolicyContext LocalSystemInfo::policy_context() const {
    PolicyContext c;
    c.engine = policy_engine;
    c.path_lists = &path_lists;
    c.community_lists = &community_lists;
    c.dev = deviations;
    return c;
}

bool LocalSystemInfo::is_confed_peer(AsNumber remote_as) const {
    // False immediately when this node is not in a confederation.
    if (!in_confederation()) return false;
    return std::find(confed_peers.begin(), confed_peers.end(), remote_as) != confed_peers.end();
}

ConnInfo* LocalSystemInfo::conn_by_tcp_id(int tcp_conn_id) {
    for (const ConnInfoPtr& c : conn_list) {
        if (c->tcp_connection_id == tcp_conn_id) return c.get();
    }
    return nullptr;
}

ConnInfo* LocalSystemInfo::conn_by_peer_id(int id) {
    for (const ConnInfoPtr& c : conn_list) {
        if (c->peer_id == id) return c.get();
    }
    return nullptr;
}

ConnInfo* LocalSystemInfo::conn_by_address(const Addr& address) {
    for (const ConnInfoPtr& c : conn_list) {
        if (c->neighbor_ip_address == address) return c.get();
    }
    return nullptr;
}

std::size_t LocalSystemInfo::count_log(LogKind k) const {
    return static_cast<std::size_t>(
        std::count_if(logs.begin(), logs.end(), [k](const LogEntry& e) { return e.kind == k; }));
}

void policy_info_copy(const ConnInfo& from, ConnInfo& to) {
    for (std::size_t f = 0; f < BgpC_Addr_Family_Count; ++f) {
        if (!from.af_info_array[f]) continue;
        auto af = std::make_unique<ConnAddrFamilyInfo>();
        af->family = from.af_info_array[f]->family;
        af->flags = from.af_info_array[f]->flags;
        af->mrai_timer_value = from.af_info_array[f]->mrai_timer_value;
        af->weight = from.af_info_array[f]->weight;
        af->filters = from.af_info_array[f]->filters;
        af->default_originate_policy = from.af_info_array[f]->default_originate_policy;
        // The MRAI store starts empty: the reference creates a fresh hash table here, on the
        // grounds that this runs at connection setup, when nothing can be delayed yet.
        to.af_info_array[f] = std::move(af);
    }
    to.neighbor_site_vrf_name = from.neighbor_site_vrf_name;
    to.flags = from.flags;
    to.route_file_name = from.route_file_name;
    to.hold_timer_value = from.hold_timer_value;
    to.keepalive_timer_sec = from.keepalive_timer_sec;
    if (from.update_source_addr.is_valid) to.update_source_addr = from.update_source_addr;
}

ConnType connection_type_set(const LocalSystemInfo& local, AsNumber neighbor_as) {
    if (neighbor_as == local.as_number) return ConnType::Ibgp;
    if (local.is_confed_peer(neighbor_as)) return ConnType::ConfedEbgp;
    return ConnType::Ebgp;
}

}  // namespace netlab::bgp
