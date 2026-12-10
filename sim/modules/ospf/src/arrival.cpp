// The receive-side LSA rules and the self-originated-LSA rule
// (spec-ospf.md sections 8.12 and 8.13).
#include <algorithm>
#include <utility>

#include "netlab/ospf/processes.hpp"

namespace netlab::ospf {

using namespace netlab::process;
using namespace netlab::process::kp;

namespace {

// Removes from the neighbour's LS-request list every entry for this LSA that is not more recent
// than the arriving instance (spec 8.12 case A).
void purge_request_list(OspfNeighbor& nbr, const LsaHeader& h) {
    for (std::size_t i = nbr.ls_request_list.size(); i > 0; --i) {
        const LsaHeader& req = nbr.ls_request_list[i - 1];
        if (!req.same_lsa(h)) continue;
        if (lsa_compare(h, req) < 0) continue;
        nbr.ls_request_list.erase(nbr.ls_request_list.begin() + static_cast<std::ptrdiff_t>(i - 1));
    }
    for (std::size_t i = nbr.pending_req.size(); i > 0; --i) {
        const LsaHeader& req = nbr.pending_req[i - 1];
        if (!req.same_lsa(h)) continue;
        if (lsa_compare(h, req) < 0) continue;
        nbr.pending_req.erase(nbr.pending_req.begin() + static_cast<std::ptrdiff_t>(i - 1));
    }
}

bool on_request_list(const OspfNeighbor& nbr, const LsaHeader& h) {
    return std::any_of(nbr.ls_request_list.begin(), nbr.ls_request_list.end(),
                       [&h](const LsaHeader& r) { return r.same_lsa(h); });
}

void unicast_our_copy(OspfNeighbor& nbr, const LsaRef& db) {
    OspfInterface& intf = *nbr.interface;
    LsUpdateFields f;
    f.hdr.router_id = intf.router->router_id;
    f.hdr.area_id = intf.parent_area != nullptr ? intf.parent_area->area_id : Ipv4Address{};
    f.hdr.ospf_version = intf.ospf_version;
    f.hdr.instance_id = intf.router->instance_id;
    f.lsas.push_back(*db);
    auto pk = build_ls_update(f);
    if (!pk) return;
    neighbor_message_send(nbr, std::move(*pk), false);
}

}  // namespace

void lsa_self_orig_rcvd(OspfRouter& router, OspfArea& area, OspfInterface& intf, const Lsa& lsa) {
    OspfModuleData& md = *router.module_data;
    if (ospf_tracing(md, trace_tag::lsa)) {
        ospf_trace(md, trace_tag::lsa, msg::self_originated_received(intf.interface_address.to_string()));
    }
    LsaRef db = lsa_lookup(router, &area, lsa.header.type, lsa.header.link_state_id, lsa.header.router_id);
    if (!db) {
        auto copy = std::make_shared<Lsa>(lsa);
        lsa_flush(area, copy);
        if (copy->rxmt_count == 0 && copy->header.age == kMaxAge &&
            router.neighbors_in_exchange_or_loading() == 0) {
            std::vector<LsaRef>* list = area.list_for(copy->header.type);
            if (list != nullptr) {
                const auto it = std::find(list->begin(), list->end(), copy);
                if (it != list->end()) {
                    list->erase(it);
                    if (LsaIndex* ix = area.index_for(copy->header.type); ix != nullptr) ix->invalidate();
                }
            }
        }
        return;
    }
    if (lsa_compare(lsa.header, db->header) != 1) return;
    if (lsa.header.sequence_num > router.lsa_seq_counter) router.lsa_seq_counter = lsa.header.sequence_num + 1;
    std::vector<LsaRef> flood;
    switch (lsa.header.type) {
        case LsaType::RouterLinks: (void)area_router_links_lsa_originate(area, flood, true); break;
        case LsaType::NetworkLinks: (void)interface_network_links_originate(intf, flood, true); break;
        default:
            // Only types 1 and 2 are re-originated (spec 8.13).
            ospf_warn(md, "self_orig_unknown_type", msg::self_orig_unknown_type());
            return;
    }
    if (flood.empty()) return;
    FloodContext ctx;
    ctx.self_orig = true;
    ctx.originated_intf = &intf;
    area_flood(area, std::move(flood), ctx);
}

void lsa_list_process(std::vector<Lsa> arriving, OspfArea& area, OspfNeighbor& nbr, bool is_dest_multicast) {
    (void)is_dest_multicast;
    OspfInterface& intf = *nbr.interface;
    OspfRouter& router = *intf.router;
    OspfModuleData& md = *router.module_data;
    const double now = op_sim_time_sec().value_or(0.0);
    const bool from_dr = !intf.dr_id.is_unspecified() && nbr.nbr_id == intf.dr_id;

    std::vector<LsaRef> flood_list;
    for (Lsa& lsa : arriving) {
        if (lsa.replace) continue;
        if (!lsa_type_valid_v2(static_cast<int>(lsa.header.type))) {
            ospf_warn(md, "invalid_lsa_type", msg::invalid_lsa_type());
            continue;
        }
        if (ospf_tracing(md, trace_tag::lsa)) {
            ospf_trace(md, trace_tag::lsa,
                       msg::lsa_received(lsa.header.sequence_num, static_cast<int>(lsa.header.type),
                                         intf.interface_address.to_string(), nbr.nbr_id.to_string(),
                                         lsa.header.router_id.to_string()));
        }
        LsaRef db = lsa_lookup(router, &area, lsa.header.type, lsa.header.link_state_id, lsa.header.router_id);

        // ---- case A: a MaxAge LSA for something we do not have
        if (lsa.header.age == kMaxAge && !db) {
            lsa_ack_direct_send(nbr, lsa.header);
            purge_request_list(nbr, lsa.header);
            if (nbr.state == NeighborState::Exchange || nbr.state == NeighborState::Loading) {
                lsa_install(area, std::make_shared<Lsa>(lsa));
            }
            continue;
        }

        // ---- case B: new, or strictly more recent
        if (!db || lsa_compare(lsa.header, db->header) == 1) {
            if (db && (now - db->timestamp.seconds()) < kMinLsArrival) {
                continue;  // arrived too soon: silently dropped, and NOT acknowledged
            }
            auto copy = std::make_shared<Lsa>(lsa);
            flood_list.push_back(copy);
            if (lsa.header.router_id == router.router_id) lsa_self_orig_rcvd(router, area, intf, lsa);
            lsa_install(area, copy);
            continue;
        }

        // ---- case C: still on our LS-request list
        if (on_request_list(nbr, lsa.header)) {
            neighbor_invoke(nbr, NeighborEvent::BadLsReq);
            // The whole remainder of the update is discarded (spec 8.12 case C).
            return;
        }

        // ---- case D: the same instance as our database copy
        if (lsa_compare(lsa.header, db->header) == 0) {
            if (neighbor_lsa_rxmt_remove(nbr, lsa.header)) {
                if (intf.oper_state == InterfaceState::Backup && from_dr) {
                    lsa_ack_delayed_send(nbr, lsa.header);
                }
            } else {
                lsa_ack_direct_send(nbr, lsa.header);
            }
            continue;
        }

        // ---- case E: our database copy is more recent
        if (db->header.age < kMaxAge && (now - db->timestamp.seconds()) > kMinLsArrival) {
            unicast_our_copy(nbr, db);
        } else {
            ospf_warn(md, "lsa_older_than_database",
                      msg::lsa_older_than_database(lsa.header.sequence_num,
                                                   intf.interface_address.to_string()));
        }
    }

    if (flood_list.empty()) return;
    FloodContext ctx;
    ctx.rcvd_nbr = &nbr;
    ctx.received_from_dr = from_dr;
    area_flood(area, std::move(flood_list), ctx);
}

}  // namespace netlab::ospf
