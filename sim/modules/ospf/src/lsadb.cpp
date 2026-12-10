// The link-state database: lookup, installation, flushing, the MaxAge purge, the SPF schedule
// and the origination of the router-LSA and the network-LSA
// (spec-ospf.md sections 8.7, 8.8, 8.14, 8.17, 8.18, 9.6).
#include <algorithm>
#include <array>
#include <utility>

#include "netlab/ospf/processes.hpp"

namespace netlab::ospf {

using namespace netlab::process;
using namespace netlab::process::kp;

namespace {

Ipv4Address mask_of(unsigned len) {
    return Ipv4Address{len == 0 ? 0u : static_cast<std::uint32_t>(0xFFFFFFFFull << (32u - len))};
}

netaddr::Ipv4Prefix prefix_of(Ipv4Address addr, Ipv4Address mask) {
    unsigned len = 0;
    std::uint32_t m = mask.value();
    while (len < 32 && (m & 0x80000000u) != 0) {
        ++len;
        m <<= 1;
    }
    return netaddr::Ipv4Prefix{addr, len};
}

LsaRef find_in(const std::vector<LsaRef>& list, LsaType type, Ipv4Address lsid, Ipv4Address adv) {
    for (const LsaRef& l : list) {
        if (l && l->header.type == type && l->header.link_state_id == lsid && l->header.router_id == adv) return l;
    }
    return nullptr;
}

}  // namespace

LsaRef lsa_lookup(OspfArea& area, LsaType type, Ipv4Address link_state_id, Ipv4Address adv_router) {
    const std::vector<LsaRef>* list = area.list_for(type);
    LsaIndex* index = area.index_for(type);
    if (list == nullptr) return nullptr;
    // The index is a cache over the list and validates every hit against it, so a wrong answer
    // is not possible; without one, `lsa_list_process` makes receiving a database of N LSAs cost
    // O(N^2) because it looks each arriving LSA up in the whole per-type list.
    if (index != nullptr) {
        return index->find(*list, LsaIndex::Key{static_cast<std::uint8_t>(type), link_state_id.value(),
                                                adv_router.value()});
    }
    return find_in(*list, type, link_state_id, adv_router);
}

LsaRef lsa_lookup(const OspfRouter& router, const OspfArea* area, LsaType type, Ipv4Address link_state_id,
                  Ipv4Address adv_router) {
    if (type == LsaType::AsExternalLinks) {
        return const_cast<OspfRouter&>(router).as_external_lsa_index.find(
            router.as_external_lsas,
            LsaIndex::Key{static_cast<std::uint8_t>(type), link_state_id.value(), adv_router.value()});
    }
    if (area == nullptr) return nullptr;
    return lsa_lookup(const_cast<OspfArea&>(*area), type, link_state_id, adv_router);
}

void lsa_neighbor_rxmt_list_purge(OspfRouter& router, const Lsa& lsa) {
    for (const auto& intf : router.interfaces) {
        for (const auto& nbr : intf->neighbors) {
            for (std::size_t i = nbr->ls_transmit_list.size(); i > 0; --i) {
                const LsaRef& e = nbr->ls_transmit_list[i - 1];
                if (!e || !e->header.same_lsa(lsa.header)) continue;
                if (lsa_compare(lsa.header, e->header) >= 0) {
                    if (e->rxmt_count > 0) --e->rxmt_count;
                    nbr->ls_transmit_list.erase(nbr->ls_transmit_list.begin() +
                                                static_cast<std::ptrdiff_t>(i - 1));
                }
            }
        }
    }
}

void lsa_install(OspfArea& area, LsaRef lsa) {
    if (!lsa) return;
    OspfRouter& router = *area.router;
    OspfModuleData& md = *router.module_data;
    std::vector<LsaRef>* list = area.list_for(lsa->header.type);
    if (list == nullptr) return;
    lsa->timestamp = op_sim_time().value_or(SimTime{});
    if (lsa->header.type == LsaType::AsExternalLinks) lsa->external.area_id = area.area_id;
    bool replaced = false;
    for (LsaRef& e : *list) {
        if (e && e->header.same_lsa(lsa->header)) {
            e = lsa;
            replaced = true;
            break;
        }
    }
    if (!replaced) list->push_back(lsa);
    ++router.lsas_installed;
    if (area.area_index < kMaxAreaStat) write_rate(md.stats.lsa_installation[area.area_index], 1.0);
    lsa_neighbor_rxmt_list_purge(router, *lsa);
    // Spec 8.17: only a router-LSA or a network-LSA changes the shortest-path tree, and only
    // those two arms of the installation dirty the routing table and re-arm the SPF timer. The
    // reference model answers a summary or AS-external installation with a single-LSA
    // incremental route add instead; we have no incremental pass, so an installation of one of
    // those three types that did NOT come from this router dirties the table and a full
    // calculation picks the route up. A self-originated summary must not, or an ABR would
    // re-originate its own summaries on every run and never settle (sim/docs/ospf.md).
    const bool topological =
        lsa->header.type == LsaType::RouterLinks || lsa->header.type == LsaType::NetworkLinks;
    if (topological || lsa->header.router_id != router.router_id) {
        router.table.dirty_flag = true;
        lsa_spf_calc_schedule(router);
    }
    // Spec 14.5: every installation is one convergence-activity event, and the time it carries is
    // the routing table's NEXT SCHEDULED calculation - read after the reschedule above, exactly
    // as the reference model reads it. So a cycle closes `tau` after the SPF run the arrivals
    // caused, not `tau` after the last arrival.
    convergence_trigger(md, router.table.next_sched_time);
}

void lsa_flush(OspfArea& area, const LsaRef& lsa) {
    if (!lsa) return;
    OspfModuleData& md = *area.router->module_data;
    lsa->header.age = kMaxAge;
    if (ospf_tracing(md, trace_tag::flush)) {
        ospf_trace(md, trace_tag::flush, msg::lsa_flushed(lsa->header.sequence_num, area.area_id.to_string()));
    }
    FloodContext ctx;
    ctx.self_orig = lsa->header.router_id == area.router->router_id;
    area_flood(area, {lsa}, ctx);
}

void lsa_max_age_purge(OspfRouter& router) {
    for (const auto& area : router.areas) {
        // Spec 8.14: exactly these three lists are walked.
        const std::array<std::pair<std::vector<LsaRef>*, LsaIndex*>, 3> lists = {{
            {&area->router_lsas, &area->router_lsa_index},
            {&area->network_lsas, &area->network_lsa_index},
            {&area->summary_lsas, &area->summary_lsa_index},
        }};
        for (const auto& [list, index] : lists) {
            for (std::size_t i = list->size(); i > 0; --i) {
                const LsaRef& l = (*list)[i - 1];
                if (l && l->header.age == kMaxAge && l->rxmt_count == 0) {
                    list->erase(list->begin() + static_cast<std::ptrdiff_t>(i - 1));
                    index->invalidate();
                }
            }
        }
    }
    // Spec 8.14: the table is dirtied and the SPF run armed whether or not anything was actually
    // removed. The purge's main caller is the hand-over a neighbour schedules on reaching Full
    // (spec 6.9), where there is usually no MaxAge LSA to remove at all -- and it is exactly
    // there that the SPF run this arms is what turns the finished exchange into routes. Guarding
    // it on "something was removed" delayed convergence by up to one SPF delay or hold interval.
    router.table.dirty_flag = true;
    if (router.spf_calc_delay != -1) lsa_spf_calc_schedule(router);
}

void lsa_spf_calc_schedule(OspfRouter& router) {
    if (router.spf_calc_delay == -1) return;  // periodic style: nothing to schedule
    const double now = op_sim_time_sec().value_or(0.0);
    const double pending = router.table.next_sched_time.seconds();
    if (pending > now) return;  // a calculation is already scheduled
    double next = now + router.spf_calc_delay;
    const double elapsed = now - router.table.last_calc_time.seconds();
    // The deliberate 1 ms slack of spec 9.6.
    if (router.spf_hold_time > elapsed + kSpfHoldSlack) {
        next = router.table.last_calc_time.seconds() + router.spf_hold_time;
    }
    if (!router.proc_handle.valid()) return;
    auto h = op_intrpt_schedule_process(router.proc_handle, next, kSpfCalcCode);
    if (!h) return;
    router.table.next_sched_time = SimTime::from_seconds(next);
}

// ---- the router-LSA (spec 8.7) ----------------------------------------------------------------
namespace {

void add_stub(RouterLsa& body, Ipv4Address link_id, Ipv4Address link_data, int cost) {
    RouterLink k;
    k.link_id = link_id;
    k.link_data = link_data;
    k.link_type = RouterLinkType::StubNet;
    k.link_cost = cost;
    body.links.push_back(k);
}

void add_secondaries(RouterLsa& body, const OspfInterface& intf, int cost) {
    for (const netaddr::Ipv4Prefix& p : intf.secondary) {
        add_stub(body, p.network(), mask_of(p.length()), cost);
    }
}

// The MinLSInterval guard of spec 8.7: when an instance was installed less than
// OSPFC_MIN_LS_INTERVAL ago, mark it for replacement, schedule the regeneration and originate
// nothing now.
bool min_ls_interval_blocks(OspfArea& area, const LsaRef& installed, process::Evhandle& handle,
                            void (*regen)(void*), void* arg) {
    if (!installed) return false;
    const double now = op_sim_time_sec().value_or(0.0);
    if (now - installed->timestamp.seconds() >= kMinLsInterval) return false;
    if (!installed->replace) {
        installed->replace = true;
        (void)op_ev_cancel_if_pending(handle);
        auto h = op_intrpt_schedule_call(installed->timestamp.seconds() + kMinLsInterval, 0, regen, arg);
        handle = h.value_or(Evhandle{});
    }
    (void)area;
    return true;
}

void router_lsa_regenerate(void* arg) {
    auto* area = static_cast<OspfArea*>(arg);
    if (area == nullptr) return;
    area->router_lsa_regen = Evhandle{};
    std::vector<LsaRef> flood;
    if (area_router_links_lsa_originate(*area, flood, true) && !flood.empty()) {
        FloodContext ctx;
        ctx.self_orig = true;
        area_flood(*area, std::move(flood), ctx);
    }
}

void network_lsa_regenerate(void* arg) {
    auto* intf = static_cast<OspfInterface*>(arg);
    if (intf == nullptr || intf->parent_area == nullptr) return;
    intf->network_lsa_regen = Evhandle{};
    std::vector<LsaRef> flood;
    if (interface_network_links_originate(*intf, flood, true) && !flood.empty()) {
        FloodContext ctx;
        ctx.self_orig = true;
        area_flood(*intf->parent_area, std::move(flood), ctx);
    }
}

}  // namespace

LsaRef area_router_links_lsa_create(OspfArea& area, bool override_timer_check) {
    OspfRouter& router = *area.router;
    if (router.ospf_version != 2) return nullptr;
    if (!router.ospf_active) return nullptr;  // a stopped process originates nothing

    const LsaRef installed = lsa_lookup(area, LsaType::RouterLinks, router.router_id, router.router_id);
    if (!override_timer_check &&
        min_ls_interval_blocks(area, installed, area.router_lsa_regen, &router_lsa_regenerate, &area)) {
        return nullptr;
    }

    auto lsa = std::make_shared<Lsa>();
    lsa->header = lsa_header_create(LsaType::RouterLinks, router.router_id, router.router_id,
                                    router.next_lsa_seq());
    RouterLsa& body = lsa->router;
    body.router_options = 0;
    if (virtual_link_endpoint_check(area)) body.router_options |= router_lsa_flag::kVirtualEndpoint;
    if (router.is_abr()) body.router_options |= router_lsa_flag::kAbr;
    // The ASBR bit is suppressed in a stub or totally stub area (spec 8.7, 10.2).
    if (router.is_asbr() && !area.stubby()) body.router_options |= router_lsa_flag::kAsbr;

    const int loopback_cost = router.module_data->vendor_name == "Juniper Networks" ? 0 : 1;
    // 1: the loopback interfaces of this area, walked first.
    for (const OspfInterface* lb : area.loopbacks) {
        add_secondaries(body, *lb, loopback_cost);
        add_stub(body, lb->interface_address, lb->interface_mask, loopback_cost);
    }

    // 2: the physical interfaces of the area, in list order.
    for (const OspfInterface* ip_intf : area.interfaces) {
        const OspfInterface& intf = *ip_intf;
        if (intf.oper_state == InterfaceState::Down) continue;
        if (!intf.is_virtual()) add_secondaries(body, intf, intf.cost);
        const Ipv4Address net = prefix_of(intf.interface_address, intf.interface_mask).network();
        const std::size_t full = intf.count_state(NeighborState::Full);
        switch (intf.oper_state) {
            case InterfaceState::PtToPt: {
                if (intf.is_virtual()) {
                    if (intf.neighbors.size() == 1 && intf.neighbors.front()->state == NeighborState::Full) {
                        RouterLink k;
                        k.link_id = intf.neighbors.front()->nbr_id;
                        k.link_data = intf.interface_address;
                        k.link_type = RouterLinkType::VirtualLink;
                        k.link_cost = intf.cost;
                        body.links.push_back(k);
                    }
                    break;
                }
                if (intf.neighbors.empty()) {
                    if (!intf.intf_unnumbered) add_stub(body, net, intf.interface_mask, intf.cost);
                    break;
                }
                for (const auto& nbr : intf.neighbors) {
                    if (nbr->state != NeighborState::Full) continue;
                    RouterLink k;
                    k.link_id = nbr->nbr_id;
                    k.link_data = intf.interface_address;
                    k.link_type = RouterLinkType::PointToPoint;
                    k.link_cost = intf.cost;
                    body.links.push_back(k);
                }
                if (!intf.intf_unnumbered) {
                    if (intf.interface_type == InterfaceType::PtToMultiPt) {
                        add_stub(body, intf.interface_address, Ipv4Address{0xFFFFFFFFu}, 0);
                    } else {
                        add_stub(body, net, intf.interface_mask, intf.cost);
                    }
                }
                break;
            }
            case InterfaceState::Waiting: add_stub(body, net, intf.interface_mask, intf.cost); break;
            case InterfaceState::Dr:
            case InterfaceState::Backup:
            case InterfaceState::DrOther: {
                if (full > 0) {
                    RouterLink k;
                    k.link_id = intf.dr_intf_addr;
                    k.link_data = intf.interface_address;
                    k.link_type = RouterLinkType::TransitNet;
                    k.link_cost = intf.cost;
                    body.links.push_back(k);
                } else {
                    add_stub(body, net, intf.interface_mask, intf.cost);
                }
                break;
            }
            default: break;
        }
    }
    ++router.lsas_originated;
    return lsa;
}

bool area_router_links_lsa_originate(OspfArea& area, std::vector<LsaRef>& flood_list, bool override_timer_check) {
    LsaRef lsa = area_router_links_lsa_create(area, override_timer_check);
    if (!lsa) return false;
    (void)op_ev_cancel_if_pending(area.router_lsa_regen);
    area.router_lsa_regen = Evhandle{};
    lsa_install(area, lsa);
    flood_list.push_back(lsa);
    return true;
}

// ---- the network-LSA (spec 8.8) ---------------------------------------------------------------
LsaRef interface_network_links_lsa_create(OspfInterface& intf, bool override_timer_check) {
    OspfRouter& router = *intf.router;
    OspfArea* area = intf.parent_area;
    if (area == nullptr || !router.ospf_active) return nullptr;
    if (intf.oper_state != InterfaceState::Dr) return nullptr;
    if (intf.count_state(NeighborState::Full) == 0) return nullptr;

    const LsaRef installed =
        lsa_lookup(*area, LsaType::NetworkLinks, intf.interface_address, router.router_id);
    if (!override_timer_check &&
        min_ls_interval_blocks(*area, installed, intf.network_lsa_regen, &network_lsa_regenerate, &intf)) {
        if (ospf_tracing(*router.module_data, trace_tag::lsa)) {
            ospf_trace(*router.module_data, trace_tag::lsa, msg::network_lsa_suppressed());
        }
        return nullptr;
    }

    auto lsa = std::make_shared<Lsa>();
    lsa->header = lsa_header_create(LsaType::NetworkLinks, router.router_id, intf.interface_address,
                                    router.next_lsa_seq());
    lsa->network.network_mask = intf.interface_mask;
    for (const auto& nbr : intf.neighbors) {
        if (nbr->state == NeighborState::Full) lsa->network.router_list.push_back(nbr->nbr_id);
    }
    lsa->network.router_list.push_back(router.router_id);  // own router id last
    ++router.lsas_originated;
    if (ospf_tracing(*router.module_data, trace_tag::lsa)) {
        ospf_trace(*router.module_data, trace_tag::lsa,
                   msg::network_lsa_originated(router.router_id.to_string(), lsa->header.sequence_num,
                                               intf.interface_address.to_string()));
    }
    return lsa;
}

bool interface_network_links_originate(OspfInterface& intf, std::vector<LsaRef>& flood_list,
                                       bool override_timer_check) {
    LsaRef lsa = interface_network_links_lsa_create(intf, override_timer_check);
    if (!lsa) return false;
    (void)op_ev_cancel_if_pending(intf.network_lsa_regen);
    intf.network_lsa_regen = Evhandle{};
    lsa_install(*intf.parent_area, lsa);
    flood_list.push_back(lsa);
    return true;
}

// ---- the deferred origination (spec 8.18) -----------------------------------------------------
void lsa_lazy_generate(OspfInterface& intf, int code) {
    (void)code;
    OspfArea* area = intf.parent_area;
    if (area == nullptr) return;
    intf.lsa_generation_event = Evhandle{};
    std::vector<LsaRef> flood;
    (void)area_router_links_lsa_originate(*area, flood, false);
    if (intf.oper_state == InterfaceState::Dr) (void)interface_network_links_originate(intf, flood, false);
    if (flood.empty()) return;
    FloodContext ctx;
    ctx.self_orig = true;
    ctx.originated_intf = &intf;
    area_flood(*area, std::move(flood), ctx);
}

}  // namespace netlab::ospf
