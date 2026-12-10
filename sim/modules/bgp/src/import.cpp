// spec-bgp.md 9.4-9.6 and 4.4: the import path.
#include <algorithm>

#include "netlab/bgp/pipeline.hpp"

namespace netlab::bgp {

UpdateIn update_info_get(const UpdatePayload& payload) {
    UpdateIn in;
    in.withdrawn = payload.withdrawn_routes;
    in.nlri = payload.nlr_information;
    if (payload.path_attributes) {
        if (payload.path_attributes->base) in.attrs = *payload.path_attributes->base;
        if (payload.path_attributes->mp_unreach) {
            const auto& p = payload.path_attributes->mp_unreach->prefixes;
            in.withdrawn.insert(in.withdrawn.end(), p.begin(), p.end());
        }
        if (payload.path_attributes->mp_reach) {
            const MpNlri& mp = *payload.path_attributes->mp_reach;
            in.nlri.insert(in.nlri.end(), mp.prefixes.begin(), mp.prefixes.end());
            // The next hop travelled in MP_REACH, which is why the base NEXT_HOP was zeroed.
            if (in.attrs) in.attrs->next_hop = mp.nhop_address;
        }
    }
    return in;
}

bool update_loop_check(const LocalSystemInfo& local, const ConnInfo& conn, const PathAttrs& attrs) {
    const bool head_only = local.deviations.as_path_match_head_segment_only;
    if (conn.allow_as_in()) {
        // The early return precedes everything, so `allow-as-in` disables all FOUR checks, not
        // only the AS-path ones -- broader than the Cisco feature of the same name (9.5). With
        // the deviation switched off only the AS-path checks are relaxed.
        if (local.deviations.allow_as_in_disables_all_checks) return false;
        if (local.is_route_reflector()) {
            if (attrs.originator_id == local.my_bgp_identifier && !attrs.originator_id.is_unspecified()) return true;
            if (local.cluster_id && cluster_id_find(attrs.cluster_list, *local.cluster_id)) return true;
        }
        return false;
    }
    if (as_path_match(attrs, local.as_number, MatchCondition::Contains, head_only)) return true;
    if (local.in_confederation() && as_path_match(attrs, local.confed_id, MatchCondition::Contains, head_only)) {
        return true;
    }
    if (local.is_route_reflector()) {
        if (attrs.originator_id == local.my_bgp_identifier && !attrs.originator_id.is_unspecified()) return true;
        if (local.cluster_id && cluster_id_find(attrs.cluster_list, *local.cluster_id)) return true;
    }
    return false;
}

std::size_t remove_local_intf_updates(const LocalSystemInfo& local, std::vector<MpPrefix>& prefixes) {
    if (!local.is_local_interface) return 0;
    const std::size_t before = prefixes.size();
    std::erase_if(prefixes, [&local](const MpPrefix& p) {
        // The host-route test is `mask length == IPC_ADDR_STR_LEN`, and that macro is 32. So the
        // filter catches an IPv4 /32 and never an IPv6 /128; for IPv6 it catches a /32, which is
        // an ordinary aggregate. Reproduced deliberately (9.4).
        if (p.mask_len != IPC_ADDR_STR_LEN) return false;
        return local.is_local_interface(p);
    });
    return before - prefixes.size();
}

namespace {

// 9.4: `bgp_conn_previously_advertised_route_check`. A route rejected by the loop check or by an
// inbound policy counts as an implicit withdrawal if this peer had advertised it before.
void previously_advertised_route_check(ConnInfo& conn, const MpPrefix& prefix) {
    if (conn.adj_rib_in.find(prefix) == nullptr) return;
    if (!conn.unreachable_rte_list) conn.unreachable_rte_list.emplace();
    if (std::find(conn.unreachable_rte_list->begin(), conn.unreachable_rte_list->end(), prefix) ==
        conn.unreachable_rte_list->end()) {
        conn.unreachable_rte_list->push_back(prefix);
    }
    conn.unreachable_rte_exists = true;
    (void)conn.adj_rib_in.unreachable_routes_withdraw(std::span<const MpPrefix>(&prefix, 1));
}

// 9.6: `bgp_conn_route_entry_process`.
void route_entry_process(ConnInfo& conn, const RteEntryPtr& rte) {
    std::size_t pos = 0;
    if (conn.adj_rib_in.find(rte->dest_prefix, &pos) != nullptr) {
        conn.adj_rib_in.ith_entry_replace(pos, rte);
    } else {
        conn.adj_rib_in.ith_place_insert(pos, rte);
    }
    // A COPY goes on the hand-off list, because the Loc-RIB entry and the Adj-RIB-In entry can
    // differ (at a VPN PE the one from a CE is IPv4 while the Loc-RIB route is VPNv4).
    conn.adj_rib_in.new_routes().push_back(rte_entry_copy(*rte));
    ++conn.adj_rib_in.num_new_routes;
}

// 9.6: `bgp_conn_reachability_info_process`.
void reachability_info_process(LocalSystemInfo& local, ConnInfo& conn, const std::vector<MpPrefix>& nlri,
                               const std::shared_ptr<PathAttrs>& attrs) {
    conn.adj_rib_in.new_routes().clear();
    conn.adj_rib_in.num_new_routes = 0;
    for (const MpPrefix& prefix : nlri) {
        RteEntryPtr rte = rte_entry_create(prefix, attrs, conn.peer_id, 0);
        rte->weight = 0;
        ConnAddrFamilyInfo* af = conn.af(prefix.family);
        if (af == nullptr) continue;  // the address family is not enabled on this peer
        rte->weight = af->weight;
        // The connection type is deliberately passed as None on the INBOUND call, so the
        // well-known-community rules are not applied to a route being received (9.6).
        bool edited = false;
        if (!rte_filter_policy_apply(rte, FilterSpec::inbound(af->filters), /*rte_received=*/true, &edited,
                                     ConnType::None, local.policy_context())) {
            previously_advertised_route_check(conn, prefix);
            if (local.stats != nullptr) local.stats->policy_discard();
            continue;
        }
        rte->advertising_rtr_bgp_id = conn.neighbor_bgp_id;
        rte->advertising_rtr_as_number = conn.neighbor_as_number;
        if (!local.is_route_reflector()) {
            rte->advertising_neighbor_type = NeighborType::None;
        } else {
            rte->advertising_neighbor_type =
                conn.is_rr_client(prefix.family) ? NeighborType::Client : NeighborType::NonClient;
        }
        route_entry_process(conn, rte);
    }
    if (conn.adj_rib_in.num_new_routes == 0) conn.adj_rib_in.new_routes().clear();
}

}  // namespace

void update_message_handle(LocalSystemInfo& local, ConnInfo& conn, const UpdateIn& in) {
    std::vector<MpPrefix> withdrawn = in.withdrawn;
    std::vector<MpPrefix> nlri = in.nlri;

    // STEP 1 -- withdrawals.
    if (!withdrawn.empty()) {
        (void)remove_local_intf_updates(local, withdrawn);
        if (withdrawn.empty()) {
            conn.unreachable_rte_exists = false;
            conn.unreachable_rte_list.reset();
        } else {
            (void)conn.adj_rib_in.unreachable_routes_withdraw(withdrawn);
            conn.unreachable_rte_list = withdrawn;
            conn.unreachable_rte_exists = true;
        }
    } else {
        conn.unreachable_rte_exists = false;
    }

    // STEP 2 -- reachability.
    if (nlri.empty()) {
        conn.adj_rib_in.num_new_routes = 0;
        return;
    }
    (void)remove_local_intf_updates(local, nlri);
    if (nlri.empty()) return;
    if (!in.attrs) return;
    PathAttrs attrs = *in.attrs;
    // The -1 normalisation, before the loop check.
    if (attrs.local_pref == BGPC_LOCAL_PREF_UNSET) attrs.local_pref = BGPC_DEFAULT_LOCAL_PREF;
    if (attrs.multi_exit_disc == BGPC_MULTI_EXIT_DISC_UNSET) {
        attrs.multi_exit_disc = BGPC_DEFAULT_MULTI_EXIT_DISC;
    }
    if (update_loop_check(local, conn, attrs)) {
        for (const MpPrefix& p : nlri) previously_advertised_route_check(conn, p);
        return;
    }
    // The eBGP reset happens AFTER the loop check and after the normalisation, and it overwrites
    // whatever the peer sent: a LOCAL_PREF received on an eBGP session is always discarded (8.4).
    if (conn.bgp_connection_type == ConnType::Ebgp) attrs.local_pref = BGPC_DEFAULT_LOCAL_PREF;
    reachability_info_process(local, conn, nlri, std::make_shared<PathAttrs>(std::move(attrs)));
}

std::optional<std::vector<MpPrefix>> all_exchanged_rte_withdraw(ConnInfo& conn) {
    if (conn.adj_rib_in.empty()) return std::nullopt;
    // The reference drains the Adj-RIB-In from the head while building the result at the head, so
    // the withdrawal list is the REVERSE of the prefix-sorted order, and that order reaches the
    // wire. The table's contents are taken in one move and walked backwards, which is the same
    // list without the two memmoves per route.
    const std::vector<RteEntryPtr> gone = conn.adj_rib_in.take_routes();
    std::vector<MpPrefix> out;
    out.reserve(gone.size());
    for (auto it = gone.rbegin(); it != gone.rend(); ++it) {
        if (*it) out.push_back((*it)->dest_prefix);
    }
    conn.adj_rib_in.new_routes().clear();
    conn.adj_rib_in.num_new_routes = 0;
    return out;
}

bool neighbor_hold_time_value_set(ConnInfo& conn, double incoming) {
    if (incoming == conn.hold_timer_value) return false;
    const double old = conn.hold_timer_value;
    conn.hold_timer_value = std::min(incoming, conn.hold_timer_value);
    if (conn.hold_timer_value == old) return false;
    // Recomputed ONLY when the hold time actually decreased, and never raised.
    conn.keepalive_timer_sec = std::min(conn.hold_timer_value / 3.0, conn.keepalive_timer_sec);
    if (conn.local_info != nullptr) {
        conn.local_info->log(LogKind::HoldTimerValueChanged,
                             conn.neighbor_ip_address.to_string() + ": " + std::to_string(old) + " -> " +
                                 std::to_string(conn.hold_timer_value));
    }
    return true;
}

}  // namespace netlab::bgp
