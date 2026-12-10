#include "netlab/mpls/forward.hpp"

#include <algorithm>

#include "netlab/ip/types.hpp"

namespace netlab::mpls {

namespace {

// The map a hop uses: the NHLFE's own one when it has one, otherwise the node-wide map.
const ExpPhbMap& map_for(const NodeData& nd, const Nhlfe* n) {
    if (n != nullptr && n->exp_to_phb.has_value()) return *n->exp_to_phb;
    return nd.exp_to_phb;
}

// The per-packet forwarding state. The label operation lives here, not in the shared NHLFE.
struct State {
    std::int32_t nhlfe_index = NHLFE_INDEX_NOT_SET;
    LabelOperation operation = LabelOperation::Label_Operation_Push;
    LabelStack stack;
    bool arrival_labelled = false;
    std::int32_t traffic_class = 0;
    std::int32_t in_iface = kNoOutgoingInterface;
    std::int32_t instrm = -1;
    bool bypass_used = false;
};

// `mpls_mgr_packet_forward`: push, pop or swap, then the one TTL check and the hand-off.
ForwardResult packet_forward(NodeData& nd, ForwardHost& host, packet::Packet pk, State& st, DgramView& dg,
                             LabelSpace* ls) {
    ForwardResult r;
    r.nhlfe_index = st.nhlfe_index;
    r.traffic_class = st.traffic_class;
    r.bypass_used = st.bypass_used;
    r.operation = st.operation;

    Nhlfe* n = (ls != nullptr) ? ls->nhlfe(st.nhlfe_index) : nullptr;
    if (n == nullptr) {
        ++nd.delivered_to_ip;
        r.outcome = Outcome::DeliveredToIp;
        host.deliver_to_ip(std::move(pk), st.instrm);
        return r;
    }
    r.operation_chosen = true;
    r.out_iface = n->outgoing_interface;
    r.next_hop = n->next_hop_address;

    bool forward_to_iface = false;
    bool dropped = false;
    // The null label, not "invalid": the value only survives initialisation when a POP runs on a
    // packet whose stack is already empty -- an unlabelled arrival whose NHLFE carries label 3 --
    // and the VPN lookup must then be asked with the same key the reference model asks with
    // (spec 3.4).
    std::int32_t bottom_label = MPLSC_NULL_LABEL;

    switch (st.operation) {
        case LabelOperation::Label_Operation_Push: {
            // In place: `st.stack` already holds the arriving stack, so neither the 6PE bottom
            // entry nor the pushed entry needs a second LabelStack to be built and copied back.
            if (!st.arrival_labelled) {
                st.stack.clear();
                if (dg.ipv6_payload) {
                    LabelStackEntry bottom;
                    bottom.label = MPLSC_IPV6_LABEL;
                    bottom.ttl = dg.ttl;
                    st.stack.push_back(bottom);
                }
            }
            LabelStackEntry e;
            e.label = n->outgoing_label;
            e.exp = map_for(nd, n).exp_from_phb(st.traffic_class);
            e.ttl = st.stack.empty() ? dg.ttl : st.stack.front().ttl;
            e.ttl -= 1;
            if (e.ttl <= 0) {
                dropped = true;
                break;
            }
            st.stack.insert(st.stack.begin(), e);
            shim_set(pk, st.stack);
            mpls_info_set(pk, host.now());
            host.stats_in(*n, pk.size_bits());
            ++nd.pushed;
            forward_to_iface = true;
            break;
        }
        case LabelOperation::Label_Operation_Pop: {
            std::size_t depth = st.stack.size();
            std::int32_t temp_ttl = -1;
            if (depth > 0) {
                LabelStackEntry e = st.stack.front();
                st.stack.erase(st.stack.begin());
                bottom_label = e.label;
                temp_ttl = e.ttl;
                e.ttl -= 1;
                if (e.ttl <= 0) {
                    dropped = true;
                    break;
                }
                --depth;
                SimTime delay{};
                if (auto tx = mpls_info_get(pk)) delay = host.now() - *tx;
                host.stats_out(*n, pk.size_bits(), delay);
            }
            if (depth == 0) {
                // The emptying pop writes the *undecremented* TTL into the IP header and
                // decrements nothing (spec 3.4 rule 2, deviation 23 item 4).
                if (temp_ttl > -1) dg.ttl = temp_ttl;
                shim_remove(pk);
                ++nd.popped;
                if (n->outgoing_interface == kNoOutgoingInterface) {
                    ++nd.delivered_to_ip;
                    r.outcome = Outcome::DeliveredToIp;
                    host.deliver_to_ip(std::move(pk), st.instrm);
                    return r;
                }
                if (host.egress_pe_lookup(pk, bottom_label)) {
                    r.outcome = Outcome::VpnHandled;
                    return r;
                }
                forward_to_iface = true;
            } else {
                LabelStackEntry& new_top = st.stack.front();
                new_top.ttl = temp_ttl;
                new_top.ttl -= 1;
                if (new_top.ttl <= 0) {
                    dropped = true;
                    break;
                }
                shim_set(pk, st.stack);
                ++nd.popped;
                forward_to_iface = true;
            }
            break;
        }
        case LabelOperation::Label_Operation_Swap: {
            if (st.stack.empty()) {
                dropped = true;
                break;
            }
            LabelStackEntry& e = st.stack.front();
            e.label = n->outgoing_label;
            e.exp = map_for(nd, n).exp_from_phb(st.traffic_class);
            e.ttl -= 1;
            if (e.ttl <= 0) {
                dropped = true;
                break;
            }
            shim_set(pk, st.stack);
            ++nd.swapped;
            forward_to_iface = true;
            break;
        }
    }

    // One TTL check for all three paths. The reference model re-reads the entry it has just
    // freed here; our port reaches the same decision by construction (spec 3.4 rule 6).
    const bool top_expired = !st.stack.empty() && st.stack.front().ttl <= 0;
    if (dropped || dg.ttl <= 0 || top_expired) {
        ++nd.ttl_drops;
        r.outcome = Outcome::Dropped;
        r.drop_reason = kDropRoutingLoop;
        host.discard(std::move(pk), kDropRoutingLoop);
        return r;
    }
    if (!forward_to_iface) {
        r.outcome = Outcome::None;
        return r;
    }
    if (n->outgoing_interface == ip::kIfaceNull0) {
        ++nd.null0_drops;
        r.outcome = Outcome::Dropped;
        r.drop_reason = kDropNull0;
        host.discard(std::move(pk), kDropNull0);
        return r;
    }
    ++nd.forwarded;
    r.outcome = Outcome::ForwardedToInterface;
    host.forward_on_interface(std::move(pk), n->outgoing_interface, n->next_hop_address, st.traffic_class);
    return r;
}

}  // namespace

std::int32_t nhlfe_for_bypass_tunnel_get(NodeData& nd, const Nhlfe& original, LabelStack& stack,
                                         std::int32_t traffic_class) {
    if (original.bypass_tunnel_name.empty() || nd.paths == nullptr) return NHLFE_INDEX_NOT_SET;
    const PathObject* bypass = nd.paths->by_name(original.bypass_tunnel_name);
    if (bypass == nullptr) return NHLFE_INDEX_NOT_SET;
    if (!nd.lsp_is_active(bypass->objid)) return NHLFE_INDEX_NOT_SET;  // the bypass itself is down
    const std::int32_t nhlfe_index = original.bypass_nhlfe_index;
    if (!bypass->hops.empty() && !stack.empty() && nd.paths != nullptr) {
        const std::string& merge_node = bypass->hops.back().node_name;
        const PathObject* protected_lsp = nd.paths->by_name(original.lsp_name);
        if (protected_lsp != nullptr) {
            // Unconditional: a hop list that records no label for the merge node yields the null
            // label, and that is what goes on the wire -- the reference model writes the result
            // of the walk and its EXP bits without testing either (spec 22.3).
            stack.front().label = label_from_lsp_hop_get(*protected_lsp, merge_node);
            // The rewrite uses the NODE-wide map, never the NHLFE's own one (spec 22.3).
            stack.front().exp = nd.exp_to_phb.exp_from_phb(traffic_class);
        }
    }
    return nhlfe_index;
}

ForwardResult packet_process(NodeData& nd, ForwardHost& host, packet::Packet pk, const Invocation& inv,
                             DgramView& dg) {
    ForwardResult r;
    State st;
    st.in_iface = inv.intf_recvd_index;
    st.instrm = inv.instrm;

    if (!shim_present(pk)) {
        // ---- unlabelled arrival ----------------------------------------------------------
        LabelSpace* ls = nd.spaces.find(st.in_iface);
        if (!inv.mpls_fec_name.empty() && ls != nullptr) {
            LookupResult look = ls->nhlfe_from_fec_find(inv.mpls_fec_name, [&host] { return host.uniform(); });
            if (!look.found()) {
                ++nd.no_nhlfe_drops;
                r.outcome = Outcome::Dropped;
                r.drop_reason = kDropNoNhlfe;
                host.discard(std::move(pk), kDropNoNhlfe);
                return r;
            }
            TcAction action = TcAction::MplsC_TC_Action_Transmit;
            if (look.entry != nullptr && look.entry->trunk.has_value()) {
                action = traffic_conformance_check(*look.entry->trunk, pk.size_bits(), host.now());
            }
            if (action == TcAction::MplsC_TC_Action_Discard) {
                ++nd.trunk_drops;
                r.outcome = Outcome::Dropped;
                r.drop_reason = kDropNoNhlfe;
                host.discard(std::move(pk), kDropNoNhlfe);
                return r;
            }
            // Shape falls through to transmit: shaping is not implemented (spec 23).
            Nhlfe* n = ls->nhlfe(look.nhlfe_index);
            st.nhlfe_index = look.nhlfe_index;
            // An ingress FEC whose NHLFE already carries label 3 produces a POP on an
            // unlabelled packet: the ingress is also the penultimate hop (spec 3.3).
            st.operation = (n != nullptr && n->outgoing_label != MPLSC_NULL_LABEL)
                               ? LabelOperation::Label_Operation_Push
                               : LabelOperation::Label_Operation_Pop;
            st.traffic_class = (look.entry != nullptr && look.entry->trunk.has_value())
                                   ? look.entry->trunk->pkt_traffic_class
                                   : dg.tos;
            st.arrival_labelled = false;
            return packet_forward(nd, host, std::move(pk), st, dg, ls);
        }
        if (nd.pe_router && !inv.pe_vrf_name.empty() && host.vpn_packet_process(pk, inv.pe_vrf_name)) {
            r.outcome = Outcome::VpnHandled;
            return r;
        }
        ++nd.delivered_to_ip;
        r.outcome = Outcome::DeliveredToIp;
        host.deliver_to_ip(std::move(pk), st.instrm);
        return r;
    }

    // ---- labelled arrival ----------------------------------------------------------------
    st.arrival_labelled = true;
    st.stack = shim_get(pk);
    LabelSpace* ls = nd.spaces.find(st.in_iface);
    std::int32_t label = st.stack.front().label;
    std::int32_t nhlfe_index = NHLFE_INDEX_NOT_SET;
    if (ls != nullptr && label != MPLSC_NULL_LABEL && label != MPLSC_IPV6_LABEL) {
        nhlfe_index = ls->nhlfe_from_label_find(label).nhlfe_index;
    }
    // An unknown top label is popped, not dropped, as long as at least two entries remain.
    while (nhlfe_index == NHLFE_INDEX_NOT_SET && st.stack.size() > 1) {
        st.stack.erase(st.stack.begin());
        ++r.unknown_labels_popped;
        ++nd.unknown_labels_popped;
        label = st.stack.front().label;
        if (ls != nullptr && label != MPLSC_NULL_LABEL) {
            nhlfe_index = ls->nhlfe_from_label_find(label).nhlfe_index;
        }
    }
    if (r.unknown_labels_popped > 0) shim_set(pk, st.stack);

    Nhlfe* n = (ls != nullptr) ? ls->nhlfe(nhlfe_index) : nullptr;
    st.traffic_class = map_for(nd, n).phb_from_exp(st.stack.front().exp);

    if (n != nullptr && !n->lsp_status) {
        // The LSP is dead beyond this hop: try the bypass tunnel.
        const std::int32_t bypass = nhlfe_for_bypass_tunnel_get(nd, *n, st.stack, st.traffic_class);
        if (bypass != NHLFE_INDEX_NOT_SET) {
            nhlfe_index = bypass;
            st.bypass_used = true;
            ++nd.bypass_switches;
            n = ls->nhlfe(nhlfe_index);
            shim_set(pk, st.stack);  // the rewritten top label
        } else {
            nhlfe_index = NHLFE_INDEX_NOT_SET;
            n = nullptr;
        }
    }
    st.nhlfe_index = nhlfe_index;
    if (n != nullptr) {
        if (n->outgoing_label == MPLSC_NULL_LABEL) {
            st.operation = LabelOperation::Label_Operation_Pop;
        } else if (st.bypass_used) {
            st.operation = LabelOperation::Label_Operation_Push;
        } else {
            st.operation = LabelOperation::Label_Operation_Swap;
        }
    }
    ForwardResult fr = packet_forward(nd, host, std::move(pk), st, dg, ls);
    fr.unknown_labels_popped = r.unknown_labels_popped;
    return fr;
}

}  // namespace netlab::mpls
