// spec-bgp.md 9.7-9.11, 12.4 and 14: the speaker-side route processing.
#include <algorithm>

#include "netlab/bgp/pipeline.hpp"

namespace netlab::bgp {

namespace {

bool next_hop_resolvable(const LocalSystemInfo& local, const PathAttrs& attrs) {
    const Addr& nh = attrs.next_hop;
    // 9.9: the gate does not apply to a VPNv4 route, to an unset next hop, to 0.0.0.0 (a
    // locally originated route) or to an IPv4-mapped address, which is the 6PE case.
    if (!nh.is_valid || nh.is_unspecified() || nh.is_v4_mapped()) return true;
    if (!local.next_hop_reachable) return true;  // no FIB installed: a unit test without one
    return local.next_hop_reachable(nh);
}

}  // namespace

RouteSelectResult route_select(LocalSystemInfo& local, const RteEntryPtr& rte) {
    RouteSelectResult out;
    if (!rte || !rte->path_attrs) return out;
    // 9.9: rejected outright, before any comparison, when the NEXT_HOP is not resolvable. This
    // is what "synchronisation is always on" means in this model.
    if (rte->dest_prefix.family != AddrFamily::Vpnv4 && !next_hop_resolvable(local, *rte->path_attrs)) {
        return out;
    }
    std::size_t pos = 0;
    RteEntryPtr old = local.loc_rib.find(rte->dest_prefix, &pos);
    out.old_rte = old;
    out.old_pos = pos;
    if (old == nullptr) {
        out.selected = true;
        return out;
    }
    // 9.10: an incumbent from the SAME peer is replaced without running the decision process at
    // all -- so a peer can make the local best route worse by re-advertising.
    if (old->local_adv_receive_peer_id == rte->local_adv_receive_peer_id) {
        out.selected = true;
        return out;
    }
    ++local.decision_calls;
    // ARGUMENT ORDER MATTERS. The comparator's last line returns "the first one" on a complete
    // tie, so it is not antisymmetric: the incumbent has to be the FIRST argument and the
    // newcomer wins only on an explicit `Better::B`. With the arguments the other way round a
    // tie would evict the incumbent, churning the route and emitting a convergence event the
    // reference never emits.
    out.selected = best_rte_find(*old, *rte, local.as_number, local.igp, local.deviations) == Better::B;
    return out;
}

bool reachable_rte_process(LocalSystemInfo& local, const RteEntryPtr& rte) {
    const RouteSelectResult sel = route_select(local, rte);
    if (!sel.selected) return false;
    // So it gets propagated onward.
    local.new_rte_list.push_back(rte);

    LocalSystemInfo::IpUpdate up;
    up.old_rte = sel.old_rte;
    up.new_rte = rte;
    if (sel.old_rte == nullptr) {
        up.add = true;
    } else if (sel.old_rte->admin != rte->admin ||
               !(sel.old_rte->attrs().next_hop == rte->attrs().next_hop)) {
        // IP cannot be edited in place, so the route is deleted and added again.
        up.add = true;
        up.del = true;
    } else {
        up.update = true;
    }
    // IP is updated BEFORE the BGP table (9.7).
    if (local.install_into_ip) local.install_into_ip(up);
    if (sel.old_rte == nullptr) {
        local.loc_rib.ith_place_insert(sel.old_pos, rte);
    } else {
        local.loc_rib.ith_entry_replace(sel.old_pos, rte);
    }
    return true;
}

RteEntryPtr replacement_route_find(LocalSystemInfo& local, const RteEntry& old_rte) {
    RteEntryPtr best;
    // Connection-list order, which is the configuration order and must stay fixed (19.6).
    for (const ConnInfoPtr& conn : local.conn_list) {
        RteEntryPtr candidate = conn->adj_rib_in.find(old_rte.dest_prefix);
        if (candidate == nullptr || !candidate->path_attrs) continue;
        // The withdrawing peer's own Adj-RIB-In no longer holds the prefix -- its child removed
        // it before reporting (9.6) -- so this skip can never fire; it states the invariant.
        if (candidate->local_adv_receive_peer_id == old_rte.local_adv_receive_peer_id) continue;
        // NO next-hop reachability gate here, deliberately: the reference picks the best
        // candidate whether or not its next hop resolves, and this path does not run
        // `route_select`, so §9.9's gate never gets a say. An unresolvable replacement is
        // installed, exactly as the reference installs it.
        if (!best) {
            best = candidate;
            continue;
        }
        ++local.decision_calls;
        // The incumbent best is the first argument here too, so a tie keeps the candidate found
        // on the earlier connection.
        if (best_rte_find(*best, *candidate, local.as_number, local.igp, local.deviations) == Better::B) {
            best = candidate;
        }
    }
    if (!best) return nullptr;
    // The Loc-RIB entry is a copy, as it is on the import hand-off path (9.6).
    RteEntryPtr copy = rte_entry_copy(*best);
    copy->admin = best->advertising_rtr_as_number == local.as_number ? local.ibgp_admin_distance
                                                                     : local.admin_distance;
    return copy;
}

std::size_t unfeasible_routes_process(LocalSystemInfo& local, std::vector<MpPrefix>& withdrawn,
                                      int withdrawing_peer_id) {
    std::size_t replaced = 0;
    for (const MpPrefix& prefix : withdrawn) {
        std::size_t pos = 0;
        RteEntryPtr old = local.loc_rib.find(prefix, &pos);
        if (old == nullptr) continue;
        // Only the peer that owned the best route can withdraw it.
        if (old->local_adv_receive_peer_id != withdrawing_peer_id) continue;
        RteEntryPtr replacement = replacement_route_find(local, *old);
        // The three cases, as the reference picks them: no replacement is a plain delete; a
        // replacement with the SAME admin distance is an in-place update, which leaves IP's entry
        // alone except for its next hop; a replacement with a different one has to be removed and
        // re-added, because IP keys its entry by protocol id and the two distances belong to two
        // different route protocols (BGP and iBGP).
        LocalSystemInfo::IpUpdate up;
        up.old_rte = old;
        up.new_rte = replacement;
        if (replacement == nullptr) {
            up.del = true;
        } else if (replacement->admin == old->admin) {
            up.update = true;
        } else {
            up.del = true;
            up.add = true;
        }
        if (local.install_into_ip) local.install_into_ip(up);
        // The same three flags drive the Loc-RIB, in the reference's order: delete, then update,
        // then insert at the position the deleted entry had.
        if (up.del) (void)local.loc_rib.ith_entry_delete(pos);
        if (up.update) local.loc_rib.ith_entry_replace(pos, replacement);
        if (up.add) local.loc_rib.ith_place_insert(pos, replacement);
        if (replacement) {
            local.new_rte_list.push_back(replacement);
            ++replaced;
        }
    }
    // The list is deliberately NOT pruned. `bgp_unfeasible_routes_process` (bgp.pr.c:2567-2678)
    // only ever reads it -- `op_prg_list_size` and `op_prg_list_access`, never a remove -- and
    // the reference states twice why. At bgp.pr.c:2930-2934, where the per-connection MRAI purge
    // is run: "We want to use the whole list of withdrawn routes, rather than the purged version
    // of it constructed below." And at bgp_support.ex.c:1536-1540, on the difference between
    // resetting and cancelling: cancelling a pending MRAI timer "should happen for all withdrawn
    // routes, even if they did not make it to the local RIB (but made it into the MRAI delayed
    // hash for this connection)".
    //
    // `new_routes_propagate` below already implements that correctly and says so in its own
    // comment -- it purges with the whole list and prunes per connection afterwards. Pruning here
    // was what starved it: a prefix this peer advertised but that never became the Loc-RIB best
    // left the list before the purge could see it, so a pending delayed advertisement of that
    // prefix to another peer was never cancelled. Finding B1.
    //
    // A stale comment in the reference at bgp.pr.c:2592-2594 claims the route "will be removed
    // from the list and added on only if the route existed in the local table"; no code in that
    // function does it, and this implementation read as though someone had implemented the
    // comment instead of the code.
    return replaced;
}

std::size_t absorb_new_routes(LocalSystemInfo& local, ConnInfo& conn) {
    const std::size_t n = conn.adj_rib_in.num_new_routes;
    if (n == 0) return 0;
    std::vector<RteEntryPtr>& list = conn.adj_rib_in.new_routes();
    std::size_t accepted = 0;
    // The reference's loop indexes with an increasing counter while removing, which visits every
    // other element of a longer list; walking the list by index is the same for a list whose size
    // equals the counter, and the whole list is cleared below either way (9.7).
    for (std::size_t i = 0; i < n && i < list.size(); ++i) {
        const RteEntryPtr& e = list[i];
        e->admin = conn.bgp_connection_type == ConnType::Ebgp ? local.admin_distance : local.ibgp_admin_distance;
        if (reachable_rte_process(local, e)) ++accepted;
    }
    list.clear();
    conn.adj_rib_in.num_new_routes = 0;
    return accepted;
}

std::size_t unreachable_routes_list_prune(ConnInfo& conn, std::vector<MpPrefix>& withdrawn,
                                          int withdrawing_peer_id) {
    std::vector<MpPrefix> kept;
    const SimTime now = conn.local_info != nullptr ? conn.local_info->now() : SimTime{};
    for (const MpPrefix& prefix : withdrawn) {
        const RteEntryPtr out = conn.adj_rib_out.find(prefix);
        if (out == nullptr || out->local_adv_receive_peer_id != withdrawing_peer_id) continue;
        kept.push_back(prefix);
        // A prefix that really is being withdrawn from this peer has its MRAI deadline reset, so
        // the next advertisement of it is held for a full interval. The jitter is drawn only when
        // the store has an entry, which is the reference's draw order.
        ConnAddrFamilyInfo* af = conn.af(prefix.family);
        if (af == nullptr || !af->mrai.has(prefix)) continue;
        double jitter = 0;
        if (conn.local_info != nullptr && conn.local_info->uniform) {
            jitter = conn.local_info->uniform(BGPC_MRAI_TIMER_JITTER);
        }
        af->mrai.reset_deadline(prefix, now + SimTime::from_seconds(af->mrai_timer_value + jitter));
    }
    withdrawn = std::move(kept);
    return withdrawn.size();
}

std::size_t new_routes_propagate(LocalSystemInfo& local, const std::vector<MpPrefix>* withdrawn, std::size_t n,
                                 int source_peer_id) {
    std::size_t touched = 0;
    // Connection-list order (19.6). EVERY established connection is visited, the source one
    // included: the skip below is per route, not per connection.
    for (const ConnInfoPtr& conn : local.conn_list) {
        if (conn->bgp_connection_state != ConnState::Established) continue;
        for (std::size_t i = 0; i < n && i < local.new_rte_list.size(); ++i) {
            const RteEntryPtr& rte = local.new_rte_list[i];
            // A route is not sent back to the peer that advertised it -- but another peer's
            // route in the same batch is, which is how a replacement reaches the peer whose own
            // route went away.
            if (conn->peer_id == rte->local_adv_receive_peer_id) continue;
            const SendPreprocessResult r = route_send_preprocess(local, *conn, rte);
            if (!r.route) continue;
            conn->adj_rib_out.new_routes().push_back(r.route);
            ++conn->adj_rib_out.num_new_routes;
        }
        if (withdrawn != nullptr && conn->peer_id != source_peer_id) {
            // The MRAI store is purged with the WHOLE list first, so a withdrawal is never
            // queued behind a delayed advertisement of the same prefix (5.5) -- and a prefix with
            // no entry in the store gets one, so its first later advertisement to this peer is
            // delayed. A prefix whose family this connection does not carry is skipped.
            for (const MpPrefix& prefix : *withdrawn) {
                ConnAddrFamilyInfo* af = conn->af(prefix.family);
                if (af == nullptr) continue;
                MraiStore::Env env;
                env.now = local.now();
                env.mrai_seconds = af->mrai_timer_value;
                if (local.uniform) {
                    env.jitter = [&local] { return local.uniform(BGPC_MRAI_TIMER_JITTER); };
                }
                (void)af->mrai.purge_one(prefix, env);
            }
            // ... and the list this peer actually gets is pruned to the prefixes its own
            // Adj-RIB-Out holds from the withdrawing peer (9.11).
            std::vector<MpPrefix> list = *withdrawn;
            (void)unreachable_routes_list_prune(*conn, list, source_peer_id);
            if (!list.empty()) {
                (void)conn->adj_rib_out.unreachable_routes_withdraw(list);
                conn->unreachable_rte_list = std::move(list);
                conn->unreachable_rte_exists = true;
            } else {
                conn->unreachable_rte_list.reset();
            }
        }
        if (conn->unreachable_rte_exists || conn->adj_rib_out.num_new_routes > 0) ++touched;
    }
    return touched;
}

// ---- 14.1 network statements -------------------------------------------------------------------

std::size_t external_networks_read(LocalSystemInfo& local, const BgpConfig& cfg) {
    std::size_t added = 0;
    // The IPv4 address family first, then the IPv6 one, as the reference reads them.
    for (AddrFamily family : {AddrFamily::Ipv4, AddrFamily::Ipv6}) {
        const AddrFamilyConfig* af = cfg.family_of(family);
        if (af == nullptr) continue;
        for (const NetworkStatement& n : af->network_statements) {
            const netaddr::Ipv4Prefix prefix = network_statement_prefix(n);
            MpPrefix mp = MpPrefix::of(prefix);
            auto attrs = std::make_shared<PathAttrs>(default_path_attrs_create(PathOrigin::Igp));
            // The MED of a `network` route is the IGP metric of the matching IP route, when one
            // exists, and the default MED (0) otherwise.
            const IgpMetricQuery::Entry e = local.igp.at(prefix.network());
            if (e.found) attrs->multi_exit_disc = static_cast<std::int64_t>(e.least_cost);
            auto rte = rte_entry_create(mp, std::move(attrs), BGPC_NETWORK_REACHABILITY_PEER_ID, 0);
            // Inserted UNCONDITIONALLY, so a `network` statement always wins over a
            // redistributed route for the same prefix. `network` routes never reach IP.
            std::size_t pos = 0;
            if (local.loc_rib.find(mp, &pos) != nullptr) {
                local.loc_rib.ith_entry_replace(pos, rte);
            } else {
                local.loc_rib.ith_place_insert(pos, rte);
            }
            if (std::find(local.nlri_routes.begin(), local.nlri_routes.end(), mp) == local.nlri_routes.end()) {
                local.nlri_routes.push_back(mp);
            }
            ++added;
        }
    }
    return added;
}

// ---- 14.2.3 redistribution ---------------------------------------------------------------------

bool ext_rte_ind_handle(LocalSystemInfo& local, const RedistRoute& r) {
    if (r.action == RedistAction::Withdraw) {
        std::size_t pos = 0;
        RteEntryPtr old = local.loc_rib.find(r.prefix, &pos);
        if (old == nullptr || old->local_adv_receive_peer_id != BGPC_REDIST_ROUTE_PEER_ID) return false;
        LocalSystemInfo::IpUpdate up;
        up.old_rte = old;
        up.del = true;
        if (local.install_into_ip) local.install_into_ip(up);
        (void)local.loc_rib.ith_entry_delete(pos);
        return true;
    }
    std::shared_ptr<PathAttrs> attrs;
    if (r.vrf) {
        // The VRF branch builds the attributes by hand: ORIGIN Igp, LOCAL_PREF 100, MED 0.
        attrs = std::make_shared<PathAttrs>(default_path_attrs_create(PathOrigin::Igp));
        attrs->local_pref = BGPC_DEFAULT_LOCAL_PREF;
        attrs->multi_exit_disc = BGPC_DEFAULT_MULTI_EXIT_DISC;
        attrs->originator_id = netaddr::Ipv4Address{};
    } else {
        // The ordinary case: ORIGIN Incomplete, which matters for decision step 5.
        attrs = std::make_shared<PathAttrs>(default_path_attrs_create(PathOrigin::Incomplete));
        attrs->multi_exit_disc = static_cast<std::int64_t>(r.metric);
    }
    // A redistributed route gets the iBGP administrative distance, not the eBGP one.
    auto rte = rte_entry_create(r.prefix, std::move(attrs), BGPC_REDIST_ROUTE_PEER_ID, local.ibgp_admin_distance);
    if (!r.route_map.empty() && local.policy_engine != nullptr) {
        FilterSpec spec;
        spec.route_map = r.route_map;
        bool edited = false;
        if (!rte_filter_policy_apply(rte, spec, /*rte_received=*/true, &edited, ConnType::None,
                                     local.policy_context())) {
            if (local.stats != nullptr) local.stats->policy_discard();
            return false;
        }
    }
    // A `network` statement for the same prefix wins, because it was inserted unconditionally
    // and carries peer id -1 (14.1).
    std::size_t pos = 0;
    RteEntryPtr old = local.loc_rib.find(r.prefix, &pos);
    if (old != nullptr && old->local_adv_receive_peer_id == BGPC_NETWORK_REACHABILITY_PEER_ID) return false;
    return reachable_rte_process(local, rte);
}

// ---- 14.3 route files ---------------------------------------------------------------------------

std::vector<RouteFileEntry> route_file_parse(LocalSystemInfo& local, std::span<const std::string> lines) {
    std::vector<RouteFileEntry> out;
    for (const std::string& line : lines) {
        std::string_view s = line;
        while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
        if (s.empty() || s.front() == '#') continue;
        const std::size_t sep = s.find_first_of(" \t");
        const std::string_view prefix_text = s.substr(0, sep);
        const auto prefix = netaddr::Ipv4Prefix::parse(prefix_text);
        if (!prefix) {
            local.log(LogKind::InvalidLineInRouteFile, line);
            continue;
        }
        RouteFileEntry e;
        e.dest_prefix = MpPrefix::of(*prefix);
        e.path_attrs = default_path_attrs_create(PathOrigin::Igp);
        if (sep != std::string_view::npos) {
            std::string_view rest = s.substr(sep + 1);
            if (!as_path_parse(rest, e.path_attrs)) {
                local.log(LogKind::InvalidLineInRouteFile, line);
                continue;
            }
        }
        out.push_back(std::move(e));
    }
    return out;
}

// ---- 12.4 the periodic scan ---------------------------------------------------------------------

ScanResult periodic_scan(LocalSystemInfo& local, bool fib_changed_recently, bool node_in_failure) {
    ScanResult out;
    // The whole body is guarded by "the FIB's last update is within one scan period", so a quiet
    // network costs one comparison per period.
    if (!fib_changed_recently) return out;
    // The metric part comes FIRST: collect the `network`-statement routes whose IGP metric
    // changed onto the speaker's hand-off list, so the caller propagates them to every
    // established neighbour with the REDISTRIBUTED peer id (12.4).
    for (const MpPrefix& prefix : local.nlri_routes) {
        RteEntryPtr rte = local.loc_rib.find(prefix);
        if (rte == nullptr || !rte->path_attrs) continue;
        const netaddr::Ipv4Address addr = prefix.family == AddrFamily::Ipv6 ? netaddr::Ipv4Address{} : prefix.v4;
        const IgpMetricQuery::Entry e = local.igp.at(addr);
        if (!e.found) continue;
        const auto metric = static_cast<std::int64_t>(e.least_cost);
        if (rte->attrs().multi_exit_disc == metric) continue;
        rte->attrs().multi_exit_disc = metric;
        out.nlri_metric_changes.push_back(prefix);
        local.new_rte_list.push_back(rte);
        // The fourth convergence trigger site: it names the Loc-RIB handle directly, with no
        // table-type guard (9.8).
        if (local.convergence_hook) local.convergence_hook();
    }
    // Then the neighbour part, under THREE guards: the session is Idle, the neighbour address is
    // in the IP route table, and this node is not in "Node Failure" -- the recovery interrupt
    // does not by itself put the speaker back into Active. And a reachable neighbour is
    // re-connected only from the INITIATING side (12.4).
    if (node_in_failure) return out;
    for (const ConnInfoPtr& conn : local.conn_list) {
        if (conn->bgp_connection_state != ConnState::Idle) continue;
        if (!local.next_hop_reachable || !local.next_hop_reachable(conn->neighbor_ip_address)) continue;
        if (!conn->locally_initiated) continue;
        out.peers_up_again.push_back(conn->peer_id);
    }
    return out;
}

}  // namespace netlab::bgp
