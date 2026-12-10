// spec-bgp.md 11.2, 9.12, 7.4.1, 14.4: the export side.
#include <algorithm>

#include "netlab/bgp/pipeline.hpp"

namespace netlab::bgp {

namespace {

// 11.2 step 10: the pair of send-community flags that applies to this connection type.
struct CommunityFlags {
    bool send_std = false;
    bool send_ext = false;
};

CommunityFlags community_flags_of(const ConnAddrFamilyInfo& af, ConnType type) {
    CommunityFlags f;
    if (type == ConnType::Ibgp) {
        f.send_std = af.has(BGPC_CONN_AF_FLAG_SEND_COMM_IBGP);
        f.send_ext = af.has(BGPC_CONN_AF_FLAG_SEND_EXTCOMM_IBGP);
    } else {
        f.send_std = af.has(BGPC_CONN_AF_FLAG_SEND_COMM_EBGP);
        f.send_ext = af.has(BGPC_CONN_AF_FLAG_SEND_EXTCOMM_EBGP);
    }
    return f;
}

// 11.2 step 8: the update-source address as the NEXT_HOP of this destination family.
Addr next_hop_for(const LocalSystemInfo& local, const ConnInfo& conn, AddrFamily dest_family) {
    const Addr& src = conn.update_source_addr;
    if (dest_family != AddrFamily::Ipv6 || !src.is_valid || src.family == AddrFamily::Ipv6) return src;
    // An IPv6 destination with an IPv4 update source: the 6PE case uses an IPv4-MAPPED address,
    // everything else an IPv4-COMPATIBLE one.
    return local.mpls_enabled ? Addr::v4_mapped(src.v4) : Addr::v4_compatible(src.v4);
}

}  // namespace

SendPreprocessResult route_send_preprocess(LocalSystemInfo& local, ConnInfo& conn, const RteEntryPtr& rte,
                                           std::vector<RteEntryPtr>* defer_rib_out) {
    SendPreprocessResult out;
    if (!rte || !rte->path_attrs) {
        out.suppressed = true;
        return out;
    }
    const AddrFamily family = rte->dest_prefix.family;

    // Step 1: the VRF import check of a BGP/MPLS VPN peer. A non-VPNv4 prefix towards a VRF site
    // is suppressed; a VRF with no policies at all (VRF-lite) advertises.
    if (!conn.neighbor_site_vrf_name.empty() && family != AddrFamily::Vpnv4) {
        out.suppressed = true;
        return out;
    }

    // Step 2: iBGP-to-iBGP suppression and the route-reflector rules.
    bool reflected_route = false;
    if (rte->advertising_rtr_as_number == local.as_number && conn.bgp_connection_type == ConnType::Ibgp) {
        if (!local.is_route_reflector()) {
            out.suppressed = true;
            return out;
        }
        const bool peer_is_client = conn.is_rr_client(family);
        if (rte->advertising_neighbor_type == NeighborType::NonClient && !peer_is_client) {
            out.suppressed = true;
            return out;
        }
        if (rte->advertising_neighbor_type == NeighborType::Client && peer_is_client &&
            !conn.cli_to_cli_refl(family)) {
            out.suppressed = true;
            return out;
        }
        reflected_route = true;
    }
    out.reflected = reflected_route;

    // Step 3: copy the route entry, so nothing below mutates the Loc-RIB. `edited` is tracked
    // exactly as the reference tracks it -- a flag set at each site, not a comparison of the
    // result -- because step 13 keys off it and two of the sites set it even when the edit they
    // performed changed nothing.
    RteEntryPtr copy = rte_entry_copy(*rte);
    bool edited = false;

    // Step 4 is the VPNv4 -> IPv4 conversion at a CE, which this port does not model (21.5); the
    // family therefore does not change here.

    // Step 5: the address-family gate.
    ConnAddrFamilyInfo* af = conn.af(family);
    if (af == nullptr) {
        out.suppressed = true;
        return out;
    }

    // Step 6: MED reset on eBGP, for a route that came from a real peer. Done BEFORE the
    // policies, so an outbound route map can set a MED.
    if (conn.bgp_connection_type == ConnType::Ebgp &&
        copy->local_adv_receive_peer_id >= BGPC_INITIAL_PEER_ID) {
        copy->attrs().multi_exit_disc = BGPC_MULTI_EXIT_DISC_UNSET;
        edited = true;
    }

    // Step 7: the route-reflector attributes, only for a reflected route.
    if (reflected_route) {
        if (!conn.is_rr_client(family)) {
            if (copy->attrs().originator_id.is_unspecified()) {
                copy->attrs().originator_id = local.my_bgp_identifier;
            }
            // `reflected_route` implies this node is a reflector, so the cluster id exists.
            if (local.cluster_id) local_cluster_id_add(copy->attrs(), *local.cluster_id);
            edited = true;
        } else if (copy->attrs().originator_id.is_unspecified()) {
            copy->attrs().originator_id = local.my_bgp_identifier;
            edited = true;
        }
    }

    // Step 8: the NEXT_HOP rewrite.
    const bool nhs = (conn.nhs_enabled(family) || family == AddrFamily::Vpnv4) && !reflected_route;
    if (nhs || copy->local_adv_receive_peer_id == BGPC_NETWORK_REACHABILITY_PEER_ID ||
        copy->local_adv_receive_peer_id == BGPC_REDIST_ROUTE_PEER_ID ||
        conn.bgp_connection_type == ConnType::Ebgp) {
        copy->attrs().next_hop = next_hop_for(local, conn, family);
        edited = true;
    }

    // Step 9: the outbound policy.
    bool policy_edited = false;
    if (!rte_filter_policy_apply(copy, FilterSpec::outbound(af->filters), /*rte_received=*/false,
                                 &policy_edited, conn.bgp_connection_type, local.policy_context())) {
        if (local.stats != nullptr) local.stats->policy_discard();
        out.suppressed = true;
        out.suppressed_by_policy = true;
        return out;
    }
    edited = edited || policy_edited;

    // Step 10: community stripping, skipped entirely for a reflected route.
    if (!reflected_route) {
        const CommunityFlags cf = community_flags_of(*af, conn.bgp_connection_type);
        if (!cf.send_std && !cf.send_ext) {
            // Only this branch reports whether anything actually changed; the other two set the
            // flag unconditionally.
            edited = communities_remove(*copy->path_attrs) || edited;
        } else if (!cf.send_std) {
            (void)specific_communities_remove(copy->attrs().community_set, /*ext=*/false);
            edited = true;
        } else if (!cf.send_ext) {
            (void)specific_communities_remove(copy->attrs().community_set, /*ext=*/true);
            edited = true;
        }
    }

    // Step 11: the AS path and LOCAL_PREF, by connection type.
    switch (conn.bgp_connection_type) {
        case ConnType::Ebgp: {
            copy->attrs().local_pref = BGPC_LOCAL_PREF_UNSET;
            // Unconditional, whether or not this router is a reflector, because it might itself
            // be a client (8.6).
            (void)cluster_attrs_remove(*copy->path_attrs);
            if (!local.in_confederation()) {
                local_as_add(*copy->path_attrs, local.as_number, PathSegType::AsSequence);
            } else {
                (void)confed_path_segments_remove(*copy->path_attrs);
                local_as_add(*copy->path_attrs, local.confed_id, PathSegType::AsSequence);
            }
            edited = true;
            break;
        }
        case ConnType::ConfedEbgp:
            // The local MEMBER AS as a confederation sequence; LOCAL_PREF and MED untouched.
            local_as_add(*copy->path_attrs, local.as_number, PathSegType::AsConfedSequence);
            edited = true;
            break;
        case ConnType::Ibgp:
        case ConnType::None:
            break;
    }

    // Step 12: AS override.
    if (conn.as_override()) {
        edited = rte_entry_as_override(copy->attrs().as_path_list, conn.neighbor_as_number,
                                       local.as_number) ||
                 edited;
    }

    // Step 13: if nothing in steps 4-12 edited the route, throw the copy away and reuse the
    // original entry.
    RteEntryPtr result = edited ? copy : rte;

    // Step 14: the MRAI check. Not compliant means "return NIL deliberately", so the caller does
    // not count a new Adj-RIB-Out route; the route reaches the Adj-RIB-Out when the event fires.
    MraiStore::Env env;
    env.now = local.now();
    env.mrai_seconds = af->mrai_timer_value;
    if (local.uniform) {
        auto* u = &local.uniform;
        env.jitter = [u] { return (*u)(BGPC_MRAI_TIMER_JITTER); };
    }
    if (conn.ensure_mrai_event) {
        auto* fn = &conn.ensure_mrai_event;
        env.ensure_event = [fn](SimTime at) { (*fn)(at); };
    }
    if (af->mrai.check(result->dest_prefix, env, result) == BGPC_MRAI_NONCOMPLIANT) {
        out.delayed_by_mrai = true;
        return out;
    }
    if (defer_rib_out != nullptr) {
        // The caller installs the batch. Nothing below step 14 reads the Adj-RIB-Out, and the
        // prefixes of one batch are distinct, so deferring cannot change what is stored.
        defer_rib_out->push_back(result);
        out.route = result;
        return out;
    }
    std::size_t pos = 0;
    if (conn.adj_rib_out.find(result->dest_prefix, &pos) != nullptr) {
        conn.adj_rib_out.ith_entry_replace(pos, result);
    } else {
        conn.adj_rib_out.ith_place_insert(pos, result);
    }
    out.route = result;
    return out;
}

// ---- 9.12 the incremental advertisement -------------------------------------------------------

std::vector<UpdateOut> new_route_indication_handle(ConnInfo& conn) {
    std::vector<UpdateOut> out;
    std::optional<std::vector<MpPrefix>> withdrawn;
    if (conn.unreachable_rte_exists) {
        withdrawn = std::move(conn.unreachable_rte_list);
        conn.unreachable_rte_list.reset();
        conn.unreachable_rte_exists = false;
    }

    if (conn.adj_rib_out.num_new_routes > 0) {
        const std::size_t n = conn.adj_rib_out.num_new_routes;
        std::vector<RteEntryPtr>& list = conn.adj_rib_out.new_routes();
        out.reserve(n);
        for (std::size_t i = 0; i < n && i < list.size(); ++i) {
            // The reference removes each entry from the HEAD as it builds its UPDATE; walking by
            // index is the same order, and the whole list is cleared below either way.
            const RteEntryPtr& rte = list[i];
            UpdateOut u;
            u.nlri.push_back(rte->dest_prefix);
            // Its own copy of the path attributes: a replacement route found after a withdrawal
            // can carry attributes that differ from its neighbours in the batch.
            if (rte->path_attrs) u.attrs = *rte->path_attrs;
            if (withdrawn) {
                u.withdrawn = std::move(*withdrawn);
                // The withdrawals ride on the FIRST UPDATE of the batch only.
                withdrawn.reset();
            }
            out.push_back(std::move(u));
            ++conn.num_updates_sent;
        }
        list.clear();
    } else if (withdrawn) {
        // A withdrawal-only UPDATE: no NLRI and no path attributes at all.
        UpdateOut u;
        u.withdrawn = std::move(*withdrawn);
        out.push_back(std::move(u));
        ++conn.num_updates_sent;
    }
    conn.adj_rib_out.num_new_routes = 0;
    return out;
}

std::optional<UpdateOut> rte_entry_advertise(LocalSystemInfo& local, ConnInfo& conn, const RteEntryPtr& rte,
                                            std::vector<RteEntryPtr>* defer_rib_out) {
    const SendPreprocessResult r = route_send_preprocess(local, conn, rte, defer_rib_out);
    if (!r.route) return std::nullopt;
    UpdateOut u;
    u.nlri.push_back(r.route->dest_prefix);
    if (r.route->path_attrs) u.attrs = *r.route->path_attrs;
    ++conn.num_updates_sent;
    return u;
}

std::vector<UpdateOut> local_tbl_advertise(LocalSystemInfo& local, ConnInfo& conn) {
    std::vector<UpdateOut> out;
    // Walked from the END backwards, so directly connected BGP networks -- which sort to the
    // bottom of the prefix-sorted table -- are advertised before routes whose NEXT_HOP lies in
    // them. Synchronisation is always on, so the receiver would reject those otherwise (12.2).
    const std::vector<RteEntryPtr>& routes = local.loc_rib.routes();
    // Every route of a descending walk sorts BELOW everything already in the Adj-RIB-Out, so each
    // insert would move the whole array: the dump of an n-prefix table costs n^2/2 element moves.
    // When the table starts empty -- a session coming up, which is when this runs -- the exported
    // entries are collected instead and installed once, in the same order. A non-empty table
    // (nothing in the model gets here with one) takes the per-route path.
    std::vector<RteEntryPtr> exported;
    const bool bulk = conn.adj_rib_out.empty();
    if (bulk) exported.reserve(routes.size());
    out.reserve(routes.size());
    for (std::size_t i = routes.size(); i-- > 0;) {
        if (auto u = rte_entry_advertise(local, conn, routes[i], bulk ? &exported : nullptr)) {
            out.push_back(std::move(*u));
        }
    }
    if (bulk) {
        std::reverse(exported.begin(), exported.end());
        conn.adj_rib_out.assign_sorted(std::move(exported));
    }
    // 14.4: default-information-originate runs after the table dump.
    for (std::size_t f = 0; f < BgpC_Addr_Family_Count; ++f) {
        const auto family = static_cast<AddrFamily>(f);
        if (!conn.default_originate(family)) continue;
        if (auto u = default_route_advertise(local, conn, family)) out.push_back(std::move(*u));
    }
    return out;
}

std::optional<UpdateOut> default_route_advertise(LocalSystemInfo& local, ConnInfo& conn, AddrFamily family) {
    // The reference implements this for IPv4 only, and says so.
    if (family != AddrFamily::Ipv4) return std::nullopt;
    auto attrs = std::make_shared<PathAttrs>(default_path_attrs_create(PathOrigin::Igp));
    auto rte = rte_entry_create(MpPrefix::of(netaddr::Ipv4Prefix::default_route()), std::move(attrs),
                                BGPC_NETWORK_REACHABILITY_PEER_ID, 0);
    return rte_entry_advertise(local, conn, rte);
}

std::size_t mrai_delayed_process(ConnInfo& conn, SimTime now) {
    std::size_t moved = 0;
    for (std::size_t f = 0; f < BgpC_Addr_Family_Count; ++f) {
        ConnAddrFamilyInfo* af = conn.af_info_array[f].get();
        if (af == nullptr) continue;
        MraiStore::Env env;
        env.now = now;
        env.mrai_seconds = af->mrai_timer_value;
        if (conn.local_info != nullptr && conn.local_info->uniform) {
            LocalSystemInfo* li = conn.local_info;
            env.jitter = [li] { return li->uniform(BGPC_MRAI_TIMER_JITTER); };
        }
        for (const RteEntryPtr& rte : af->mrai.take_due(env)) {
            std::size_t pos = 0;
            if (conn.adj_rib_out.find(rte->dest_prefix, &pos) != nullptr) {
                conn.adj_rib_out.ith_entry_replace(pos, rte);
            } else {
                conn.adj_rib_out.ith_place_insert(pos, rte);
            }
            conn.adj_rib_out.new_routes().push_back(rte);
            ++conn.adj_rib_out.num_new_routes;
            ++moved;
        }
    }
    return moved;
}

// ---- 14.3 the external-AS route list ----------------------------------------------------------

std::vector<UpdateOut> route_list_advertise(LocalSystemInfo& local, ConnInfo& conn,
                                            std::span<const RouteFileEntry> entries,
                                            std::optional<netaddr::Ipv4Address> first_loopback) {
    std::vector<UpdateOut> out;
    bool loopback_advertised = false;
    for (const RouteFileEntry& e : entries) {
        auto attrs = std::make_shared<PathAttrs>(e.path_attrs);
        auto rte = rte_entry_create(e.dest_prefix, std::move(attrs), BGPC_NETWORK_REACHABILITY_PEER_ID, 0);
        if (first_loopback && e.dest_prefix.family == AddrFamily::Ipv4 && e.dest_prefix.is_host() &&
            e.dest_prefix.v4 == *first_loopback) {
            loopback_advertised = true;
        }
        if (auto u = rte_entry_advertise(local, conn, rte)) out.push_back(std::move(*u));
    }
    // The node's first loopback address must be reachable from the peer, because an
    // AS-aggregated traffic flow is sourced there.
    if (first_loopback && !loopback_advertised) {
        auto attrs = std::make_shared<PathAttrs>(default_path_attrs_create(PathOrigin::Igp));
        auto rte = rte_entry_create(MpPrefix::of(netaddr::Ipv4Prefix::host(*first_loopback)), std::move(attrs),
                                    BGPC_NETWORK_REACHABILITY_PEER_ID, 0);
        if (auto u = rte_entry_advertise(local, conn, rte)) out.push_back(std::move(*u));
    }
    return out;
}

}  // namespace netlab::bgp
