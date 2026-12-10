// Flooding, the per-interface flood decision and the two kinds of acknowledgement
// (spec-ospf.md sections 8.15 and 8.16).
#include <algorithm>
#include <utility>

#include "netlab/ospf/processes.hpp"

namespace netlab::ospf {

using namespace netlab::process;
using namespace netlab::process::kp;

namespace {

PktHeader header_for(const OspfInterface& intf) {
    PktHeader h;
    h.router_id = intf.router->router_id;
    h.area_id = intf.parent_area != nullptr ? intf.parent_area->area_id : Ipv4Address{};
    h.ospf_version = intf.ospf_version;
    h.instance_id = intf.router->instance_id;
    return h;
}

// The MTU-fit test of spec 8.15/6.11: the already-built packet's size against
// mtu*8 - size(next LSA), applied AFTER the current LSA has been added, so one LSA may overshoot.
bool next_lsa_fits(const OspfInterface& intf, const std::vector<Lsa>& built, const Lsa& next) {
    const auto mtu_bits = static_cast<std::int64_t>(intf.mtu) * 8;
    const auto have = static_cast<std::int64_t>(ls_update_size_bits(built));
    const auto need = static_cast<std::int64_t>(next.size_bits());
    return have <= mtu_bits - need;
}

void send_ls_update(OspfInterface& intf, std::vector<Lsa> lsas) {
    if (lsas.empty()) return;
    LsUpdateFields f;
    f.hdr = header_for(intf);
    f.lsas = std::move(lsas);
    auto pk = build_ls_update(f);
    if (!pk) return;
    interface_message_adj_send(intf, std::move(*pk));
}

}  // namespace

void neighbor_send_ls_request(OspfNeighbor& nbr) {
    OspfInterface& intf = *nbr.interface;
    if (nbr.ls_request_list.empty()) return;
    std::size_t take = max_lsr_headers(intf.mtu);
    if (nbr.ls_request_list.size() < take) take = nbr.ls_request_list.size();
    LsRequestFields f;
    f.hdr = header_for(intf);
    for (std::size_t i = 0; i < take; ++i) {
        // The headers are READ, not removed, and are additionally tracked in pending_req.
        f.headers.push_back(nbr.ls_request_list[i]);
        nbr.pending_req.push_back(nbr.ls_request_list[i]);
    }
    auto pk = build_ls_request(f);
    if (!pk) return;
    neighbor_message_send(nbr, std::move(*pk), true);
}

void neighbor_max_age_lsa_handle(OspfNeighbor& nbr) {
    OspfRouter& router = *nbr.interface->router;
    // Spec 6.9: only when no neighbour anywhere on this router is in Exchange or Loading.
    if (router.neighbors_in_exchange_or_loading() > 0) return;
    lsa_max_age_purge(router);
}

void neighbor_dbase_sum_free(OspfNeighbor& nbr) {
    nbr.dbase_sum_list.clear();
    nbr.dbase_sum_free_timer = Evhandle{};
}

// ---- acknowledgement (spec 8.16) --------------------------------------------------------------
void lsa_ack_direct_send(OspfNeighbor& nbr, const LsaHeader& h) {
    OspfInterface& intf = *nbr.interface;
    OspfModuleData& md = *intf.router->module_data;
    LsAckFields f;
    f.hdr = header_for(intf);
    f.headers.push_back(h);
    auto pk = build_ls_ack(f);
    if (!pk) return;
    ++nbr.acks_direct;
    const OspfArea* area = intf.parent_area;
    if (area != nullptr && area->area_index < kMaxAreaStat) {
        write_rate(md.stats.lsa_ack[area->area_index], 1.0);
    }
    neighbor_message_send(nbr, std::move(*pk), false);
}

void lsa_ack_delay_timer_handler(OspfInterface& intf) {
    OspfModuleData& md = *intf.router->module_data;
    intf.delayed_ack_timer = Evhandle{};
    const std::size_t per_packet = max_lsack_headers(intf.mtu);
    if (per_packet == 0) {
        intf.delayed_ack_list.clear();
        return;
    }
    while (!intf.delayed_ack_list.empty()) {
        LsAckFields f;
        f.hdr = header_for(intf);
        const std::size_t take = std::min(per_packet, intf.delayed_ack_list.size());
        f.headers.assign(intf.delayed_ack_list.begin(),
                         intf.delayed_ack_list.begin() + static_cast<std::ptrdiff_t>(take));
        intf.delayed_ack_list.erase(intf.delayed_ack_list.begin(),
                                    intf.delayed_ack_list.begin() + static_cast<std::ptrdiff_t>(take));
        auto pk = build_ls_ack(f);
        if (!pk) continue;
        ++intf.acks_delayed_packets;
        const OspfArea* area = intf.parent_area;
        if (area != nullptr && area->area_index < kMaxAreaStat) {
            write_rate(md.stats.lsa_ack[area->area_index], 1.0);
        }
        // Delayed acks go out through the adjacency (multicast) path, not unicast.
        interface_message_adj_send(intf, std::move(*pk));
    }
}

void lsa_ack_delayed_send(OspfNeighbor& nbr, const LsaHeader& h) {
    OspfInterface& intf = *nbr.interface;
    // The delayed-ack list belongs to the INTERFACE, even though the API takes a neighbour.
    const bool was_empty = intf.delayed_ack_list.empty();
    intf.delayed_ack_list.push_back(h);
    if (!was_empty) return;
    const double now = op_sim_time_sec().value_or(0.0);
    const double at = now + ospf_uniform(intf.rng, 1.0) + intf.retransmit_interval / 2.0;
    auto handle = op_intrpt_schedule_call(
        at, 0, [](void* arg) { lsa_ack_delay_timer_handler(*static_cast<OspfInterface*>(arg)); }, &intf);
    intf.delayed_ack_timer = handle.value_or(Evhandle{});
}

// ---- the per-interface flood decision (spec 8.15) ---------------------------------------------
bool interface_flood(OspfArea& area, OspfInterface& intf, const LsaRef& lsa, const FloodContext& ctx) {
    (void)area;
    if (!lsa) return false;
    if (intf.oper_state == InterfaceState::Down) return false;

    bool rxmt_added = false;
    for (const auto& up : intf.neighbors) {
        OspfNeighbor& nbr = *up;
        if (nbr.state < NeighborState::Exchange) continue;
        // Spec 8.15: the request list is only consulted while the neighbour is still exchanging.
        int cmp_result = 2;  // "no request found"
        if (nbr.state == NeighborState::Exchange || nbr.state == NeighborState::Loading) {
            for (std::size_t i = 0; i < nbr.ls_request_list.size(); ++i) {
                if (!nbr.ls_request_list[i].same_lsa(lsa->header)) continue;
                const LsaHeader req = nbr.ls_request_list[i];
                cmp_result = lsa_compare(lsa->header, req);
                if (cmp_result == -1) break;  // ours is older than what it asked for
                nbr.ls_request_list.erase(nbr.ls_request_list.begin() + static_cast<std::ptrdiff_t>(i));
                // Was it on the pending list?
                for (std::size_t k = 0; k < nbr.pending_req.size(); ++k) {
                    if (!nbr.pending_req[k].same_lsa(req)) continue;
                    nbr.pending_req.erase(nbr.pending_req.begin() + static_cast<std::ptrdiff_t>(k));
                    if (nbr.pending_req.empty()) {
                        (void)op_ev_cancel_if_pending(nbr.rxmt_timer);
                        nbr.rxmt_timer = Evhandle{};
                        if (nbr.last_message) {
                            (void)op_pk_destroy(*nbr.last_message);
                            nbr.last_message.reset();
                        }
                        if (!nbr.ls_request_list.empty()) neighbor_send_ls_request(nbr);
                    }
                    break;
                }
                break;
            }
            if (cmp_result == -1) continue;
            if (cmp_result == 0) continue;  // the same instance: nothing more to do
        }
        if (!ctx.self_orig && ctx.rcvd_nbr == &nbr) continue;
        neighbor_lsa_rxmt_add(nbr, lsa);
        if (!op_ev_valid(nbr.lsa_rxmt_timer) || !op_ev_pending(nbr.lsa_rxmt_timer).value_or(false)) {
            // Note: no jitter on this path, unlike the Exchange-state arming (spec 13).
            const double at = op_sim_time_sec().value_or(0.0) + intf.retransmit_interval;
            auto h = op_intrpt_schedule_call(
                at, 0, [](void* arg) { neighbor_lsa_rxmt(*static_cast<OspfNeighbor*>(arg)); }, &nbr);
            nbr.lsa_rxmt_timer = h.value_or(Evhandle{});
        }
        rxmt_added = true;
    }

    for (const auto& up : intf.neighbors) {
        if (up->state == NeighborState::Loading && up->ls_request_list.empty()) {
            (void)op_ev_cancel_if_pending(up->rxmt_timer);
            up->rxmt_timer = Evhandle{};
            if (up->last_message) {
                (void)op_pk_destroy(*up->last_message);
                up->last_message.reset();
            }
            neighbor_invoke(*up, NeighborEvent::LoadDone);
        }
    }

    const bool receiving_interface = ctx.rcvd_nbr != nullptr && ctx.rcvd_nbr->interface == &intf;
    if (!rxmt_added) {
        if (!ctx.self_orig && receiving_interface) {
            if (intf.oper_state == InterfaceState::Backup) {
                if (ctx.received_from_dr) lsa_ack_delayed_send(*ctx.rcvd_nbr, lsa->header);
            } else {
                lsa_ack_delayed_send(*ctx.rcvd_nbr, lsa->header);
            }
        }
        return false;
    }
    if (!ctx.self_orig && receiving_interface) {
        const bool from_dr_or_bdr =
            ctx.received_from_dr || (ctx.rcvd_nbr->nbr_id == intf.backup_dr_id && !intf.backup_dr_id.is_unspecified());
        if (from_dr_or_bdr) {
            if (intf.oper_state == InterfaceState::Backup) {
                if (ctx.received_from_dr) lsa_ack_delayed_send(*ctx.rcvd_nbr, lsa->header);
            } else {
                lsa_ack_delayed_send(*ctx.rcvd_nbr, lsa->header);
            }
            return false;
        }
        // A Backup interface floods nothing and acknowledges nothing when the LSA came from a
        // router that is neither DR nor BDR: the DR is expected to take over (spec 8.15).
        if (intf.oper_state == InterfaceState::Backup) return false;
    }
    return true;
}

// ---- the flood itself (spec 8.15) -------------------------------------------------------------
void area_flood(OspfArea& area, std::vector<LsaRef> lsa_list, const FloodContext& ctx) {
    OspfRouter& router = *area.router;
    OspfModuleData& md = *router.module_data;
    for (OspfInterface* intf_ptr : area.interfaces) {
        OspfInterface& intf = *intf_ptr;
        std::vector<LsaRef> out;
        for (const LsaRef& lsa : lsa_list) {
            if (!lsa || lsa->replace) continue;
            if (interface_flood(area, intf, lsa, ctx)) out.push_back(lsa);
        }
        std::size_t idx = 0;
        while (idx < out.size()) {
            std::vector<Lsa> batch;
            while (idx < out.size()) {
                Lsa& l = *out[idx];
                if (l.header.age != kMaxAge) l.header.age += static_cast<int>(intf.transmit_delay);
                if (ctx.self_orig && area.area_index < kMaxAreaStat) {
                    write_rate(md.stats.lsa_origination[area.area_index], 1.0);
                }
                batch.push_back(l);
                if (ospf_tracing(md, trace_tag::flood)) {
                    ospf_trace(md, trace_tag::flood,
                               msg::lsa_flooded(l.header.sequence_num, intf.interface_address.to_string(),
                                                router.router_id.to_string()));
                }
                ++idx;
                if (idx < out.size() && !next_lsa_fits(intf, batch, *out[idx])) break;
            }
            send_ls_update(intf, std::move(batch));
        }
    }
    if (ctx.rcvd_nbr == nullptr) return;
    // Spec 8.14: a MaxAge LSA received from a neighbour leaves the database at the end of the
    // flood, and only when nothing is retransmitting it and no neighbour is exchanging.
    const bool exchanging = router.neighbors_in_exchange_or_loading() > 0;
    for (const LsaRef& lsa : lsa_list) {
        if (!lsa || lsa->header.age != kMaxAge || lsa->rxmt_count != 0 || exchanging) continue;
        std::vector<LsaRef>* list = area.list_for(lsa->header.type);
        if (list == nullptr) continue;
        const auto it = std::find(list->begin(), list->end(), lsa);
        if (it != list->end()) {
            list->erase(it);
            if (LsaIndex* ix = area.index_for(lsa->header.type); ix != nullptr) ix->invalidate();
        }
    }
}

}  // namespace netlab::ospf
