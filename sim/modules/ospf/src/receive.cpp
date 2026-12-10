// The five receive handlers and the common header check
// (spec-ospf.md sections 6.16 - 6.21).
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

// Spec 6.17/6.18: a point-to-point or virtual-link neighbour is found by ROUTER ID, every other
// kind by the source address.
OspfNeighbor* find_neighbor(OspfInterface& intf, Ipv4Address router_id, Ipv4Address src) {
    if (intf.interface_type == InterfaceType::PtToPt || intf.interface_type == InterfaceType::VirtualLink) {
        return intf.find_neighbor_by_router_id(router_id);
    }
    OspfNeighbor* n = intf.find_neighbor_by_address(src);
    if (n != nullptr) n->nbr_id = router_id;
    return n;
}

void send_ls_update_to(OspfNeighbor& nbr, std::vector<Lsa> lsas) {
    if (lsas.empty()) return;
    LsUpdateFields f;
    f.hdr = header_for(*nbr.interface);
    f.lsas = std::move(lsas);
    auto pk = build_ls_update(f);
    if (!pk) return;
    neighbor_message_send(nbr, std::move(*pk), false);
}

}  // namespace

OspfInterface* rcvd_pkt_header_check(OspfRouter& router, const PktHeader& hdr, Ipv4Address rcv_intf_addr,
                                     Ipv4Address src_addr) {
    OspfModuleData& md = *router.module_data;
    OspfInterface* intf = router.find_interface_by_address(rcv_intf_addr);
    if (intf == nullptr) {
        (void)md.journal.log(op_sim_time().value_or(SimTime{}), LogSub::ProtocolWarning,
                             "ospfnl_pkt_header_mismatch",
                             msg::pkt_header_mismatch(rcv_intf_addr.to_string(), src_addr.to_string()));
        return nullptr;
    }
    if (intf->ospf_version != hdr.ospf_version) return nullptr;  // the only silent drop
    OspfArea* area = router.find_area(hdr.area_id);
    if (area == intf->parent_area) return intf;  // an ordinary intra-area packet
    if (area != nullptr && area == router.backbone_area) {
        if (router.areas.size() < 2) {
            (void)md.journal.log(op_sim_time().value_or(SimTime{}), LogSub::ProtocolWarning,
                                 "ospfnl_pkt_header_mismatch",
                                 msg::pkt_header_mismatch(rcv_intf_addr.to_string(), src_addr.to_string()));
            return nullptr;
        }
        VirtualLink* vl = intf->parent_area != nullptr
                              ? virtual_link_find(router, *intf->parent_area, hdr.router_id)
                              : nullptr;
        if (vl == nullptr || vl->virtual_intf == nullptr) {
            (void)md.journal.log(op_sim_time().value_or(SimTime{}), LogSub::ProtocolWarning,
                                 "ospfnl_pkt_header_mismatch",
                                 msg::pkt_header_mismatch(rcv_intf_addr.to_string(), src_addr.to_string()));
            return nullptr;
        }
        return vl->virtual_intf;
    }
    (void)md.journal.log(op_sim_time().value_or(SimTime{}), LogSub::ProtocolWarning,
                         "ospfnl_pkt_header_mismatch",
                         msg::pkt_header_mismatch(rcv_intf_addr.to_string(), src_addr.to_string()));
    return nullptr;
}

// ---- Hello (spec 6.17) ------------------------------------------------------------------------
void hello_message_rcvd(OspfRouter& router, packet::Packet& pk, Ipv4Address rcv_intf_addr, Ipv4Address src_addr) {
    OspfModuleData& md = *router.module_data;
    auto fields = parse_hello(pk);
    if (!fields) {
        // The decoder is strict: a malformed field block, or an LSA header whose type is
        // outside 1..5, fails the whole packet rather than one LSA (sim/docs/ospf.md
        // section 4). The drop is at least written down, instead of being silent.
        ospf_warn(md, "packet_decode_failed", msg::packet_decode_failed("hello"));
        return;
    }
    OspfInterface* intf_ptr = rcvd_pkt_header_check(router, fields->hdr, rcv_intf_addr, src_addr);
    // The LLS / MANET gate of spec 6.17.
    if ((fields->options & msg_option::kLls) != 0) {
        if (intf_ptr != nullptr && intf_ptr->interface_type != InterfaceType::Manet) {
            ospf_warn(md, "hello_lls", msg::hello_lls_on_non_manet());
            return;
        }
    } else if (intf_ptr != nullptr && intf_ptr->interface_type == InterfaceType::Manet) {
        ospf_warn(md, "hello_lls", msg::hello_lls_missing_on_manet());
        return;
    }
    if (intf_ptr == nullptr) {
        ospf_warn(md, "hello_inconsistent_header", msg::hello_inconsistent_header());
        return;
    }
    OspfInterface& intf = *intf_ptr;

    // ---- the consistency checks, each dropping the packet with its own warning
    if (!intf.intf_unnumbered && intf.ospf_version == 2 &&
        intf.interface_type != InterfaceType::PtToPt && intf.interface_type != InterfaceType::VirtualLink) {
        if (fields->network_mask != intf.interface_mask) {
            ospf_warn(md, "hello_inconsistent_mask",
                      msg::hello_inconsistent_mask(fields->network_mask.to_string(),
                                                   intf.interface_mask.to_string()));
            return;
        }
        const std::uint32_t mine = rcv_intf_addr.value() & intf.interface_mask.value();
        const std::uint32_t theirs = src_addr.value() & fields->network_mask.value();
        if (mine != theirs) {
            ospf_warn(md, "hello_inconsistent_address",
                      msg::hello_inconsistent_address(src_addr.to_string(), rcv_intf_addr.to_string()));
            return;
        }
    }
    if (fields->hello_interval != intf.hello_interval) {
        ospf_warn(md, "hello_inconsistent_hello_interval",
                  msg::hello_inconsistent_hello_interval(fields->hello_interval, intf.hello_interval));
        return;
    }
    if (fields->dead_interval != intf.router_dead_interval) {
        ospf_warn(md, "hello_inconsistent_dead_interval",
                  msg::hello_inconsistent_dead_interval(fields->dead_interval, intf.router_dead_interval));
        return;
    }
    const bool e_bit = (fields->options & msg_option::kExt) != 0;
    const bool area_normal = intf.parent_area != nullptr && intf.parent_area->normal();
    if (e_bit != area_normal) {
        ospf_warn(md, "hello_inconsistent_ext_capability", msg::hello_inconsistent_ext_capability());
        return;
    }

    // ---- find or create the neighbour
    OspfNeighbor* nbr = find_neighbor(intf, fields->hdr.router_id, src_addr);
    if (nbr == nullptr) {
        auto fresh = std::make_unique<OspfNeighbor>();
        fresh->interface = &intf;
        fresh->ip_address = src_addr;
        fresh->priority = fields->router_priority;
        // The id is set before the insert, because the list is ordered by it (spec 6.17).
        fresh->nbr_id = fields->hdr.router_id;
        nbr = &interface_neighbor_add(intf, std::move(fresh));
        if (!neighbor_process_create(*nbr)) return;
        nbr->nbr_id = fields->hdr.router_id;
        nbr->ip_address = src_addr;
        nbr->priority = fields->router_priority;
    }
    nbr->nbr_id = fields->hdr.router_id;
    neighbor_invoke(*nbr, NeighborEvent::HelloRcvd);

    // ---- the two-way test
    const bool two_way = std::find(fields->neighbors.begin(), fields->neighbors.end(), router.router_id) !=
                         fields->neighbors.end();
    if (!two_way) {
        neighbor_invoke(*nbr, NeighborEvent::OneWayRcvd);
        return;  // the one-way case returns early (spec 6.17)
    }
    neighbor_invoke(*nbr, NeighborEvent::TwoWayRcvd);

    bool neighbour_change = false;
    if (nbr->priority != fields->router_priority) {
        nbr->priority = fields->router_priority;
        neighbour_change = true;
    }

    // ---- DR / BDR, translated from interface addresses to router ids (v2)
    Ipv4Address msg_dr = fields->designated_router;
    Ipv4Address msg_bdr = fields->backup_designated_router;
    if (intf.ospf_version == 2) {
        if (const OspfNeighbor* d = intf.find_neighbor_by_dr_address(msg_dr); d != nullptr) msg_dr = d->nbr_id;
        if (const OspfNeighbor* b = intf.find_neighbor_by_dr_address(msg_bdr); b != nullptr) {
            msg_bdr = b->nbr_id;
        }
    }
    bool backup_seen = false;
    if (nbr->nbr_id == msg_dr && msg_bdr.is_unspecified() && intf.oper_state == InterfaceState::Waiting) {
        backup_seen = true;
    } else if ((nbr->nbr_id == msg_dr) != (nbr->dr_id == nbr->nbr_id)) {
        neighbour_change = true;
    }
    if (nbr->dr_id != msg_dr) nbr->dr_id = msg_dr;

    if (nbr->nbr_id == msg_bdr && intf.oper_state == InterfaceState::Waiting) {
        backup_seen = true;
    } else if ((nbr->nbr_id == msg_bdr) != (nbr->backup_dr_id == nbr->nbr_id)) {
        neighbour_change = true;
    }
    if (nbr->backup_dr_id != msg_bdr) nbr->backup_dr_id = msg_bdr;

    // At most one interface event per Hello, and Bkup_Seen wins.
    if (backup_seen) {
        interface_invoke(intf, InterfaceEvent::BkupSeen);
    } else if (neighbour_change) {
        interface_invoke(intf, InterfaceEvent::NbrChange);
    }
}

// ---- Database Description (spec 6.18) ---------------------------------------------------------
void dbase_desc_message_rcvd(OspfRouter& router, packet::Packet& pk, Ipv4Address rcv_intf_addr,
                             Ipv4Address src_addr) {
    OspfModuleData& md = *router.module_data;
    auto fields = parse_dbase_desc(pk);
    if (!fields) {
        // The decoder is strict: a malformed field block, or an LSA header whose type is
        // outside 1..5, fails the whole packet rather than one LSA (sim/docs/ospf.md
        // section 4). The drop is at least written down, instead of being silent.
        ospf_warn(md, "packet_decode_failed", msg::packet_decode_failed("dbase_desc"));
        return;
    }
    OspfInterface* intf_ptr = rcvd_pkt_header_check(router, fields->hdr, rcv_intf_addr, src_addr);
    if (intf_ptr == nullptr) {
        ospf_warn(md, "dd_inconsistent_header", msg::dd_inconsistent_header());
        return;
    }
    OspfInterface& intf = *intf_ptr;
    const auto mtu_bits = static_cast<std::int64_t>(intf.mtu) * 8;
    OspfNeighbor* nbr_ptr = find_neighbor(intf, fields->hdr.router_id, src_addr);
    if (nbr_ptr == nullptr) {
        ospf_warn(md, "dd_neighbor_not_found", msg::dd_neighbor_not_found(rcv_intf_addr.to_string()));
        return;
    }
    OspfNeighbor& nbr = *nbr_ptr;
    if (nbr.state < NeighborState::Init) return;
    if (nbr.state == NeighborState::Init) neighbor_invoke(nbr, NeighborEvent::TwoWayRcvd);
    if (nbr.state == NeighborState::TwoWay) return;  // dropped silently, not an error

    const bool i_set = (fields->ims_bits & dd_flag::kInit) != 0;
    const bool m_set = (fields->ims_bits & dd_flag::kMore) != 0;
    const bool ms_set = (fields->ims_bits & dd_flag::kMaster) != 0;
    const std::uint32_t their_id = fields->hdr.router_id.value();
    const std::uint32_t our_id = router.router_id.value();

    // The state is read ONCE here, after the Init handling, and the three blocks below test that
    // snapshot: `Neg_Done` moves the neighbour to Exchange, and the Exchange validation must not
    // then re-test the very packet that caused the negotiation to finish (spec 6.18).
    const NeighborState st = nbr.state;

    // ---- ExStart: negotiate
    if (st == NeighborState::ExStart) {
        if (i_set && m_set && ms_set && their_id > our_id) {
            nbr.master_status = false;  // we are the slave
            nbr.sequence_num = fields->sequence_number;
            nbr.options = fields->options;
            (void)op_ev_cancel_if_pending(nbr.rxmt_timer);
            nbr.rxmt_timer = Evhandle{};
            if (nbr.last_message) {
                (void)op_pk_destroy(*nbr.last_message);
                nbr.last_message.reset();
            }
            nbr.last_dd_lsa_header_index = 0;
            neighbor_invoke(nbr, NeighborEvent::NegDone);
        } else if (!i_set && !ms_set && fields->sequence_number == nbr.sequence_num && their_id < our_id) {
            nbr.master_status = true;  // we are the master
            nbr.options = fields->options;
            (void)op_ev_cancel_if_pending(nbr.rxmt_timer);
            nbr.rxmt_timer = Evhandle{};
            if (nbr.last_message) {
                (void)op_pk_destroy(*nbr.last_message);
                nbr.last_message.reset();
            }
            nbr.last_dd_lsa_header_index = 0;
            neighbor_invoke(nbr, NeighborEvent::NegDone);
        } else {
            return;  // neither pattern matched: dropped silently
        }
    }

    // ---- Exchange: validate
    if (st == NeighborState::Exchange) {
        if (i_set) {
            neighbor_invoke(nbr, NeighborEvent::SeqNumMismatch);
            return;
        }
        if (fields->options != nbr.options) {
            neighbor_invoke(nbr, NeighborEvent::SeqNumMismatch);
            return;
        }
        bool accept = false;
        if (nbr.master_status) {
            if (fields->sequence_number == nbr.sequence_num) {
                accept = true;
            } else if (fields->sequence_number == nbr.sequence_num - 1) {
                return;  // a duplicate: dropped silently
            }
        } else {
            if (fields->sequence_number == nbr.sequence_num + 1) {
                accept = true;
            } else if (fields->sequence_number == nbr.sequence_num) {
                // Repeat our last DD: the M bit is set unless the summary list is exhausted.
                std::vector<LsaHeader> repeat;
                const std::size_t n = std::min(nbr.last_dd_lsa_header_index, nbr.dbase_sum_list.size());
                repeat.assign(nbr.dbase_sum_list.begin(),
                              nbr.dbase_sum_list.begin() + static_cast<std::ptrdiff_t>(n));
                const int flags = nbr.dbase_sum_list.size() > n ? dd_flag::kMore : 0;
                neighbor_send_dd(nbr, flags, repeat, false);
                return;
            }
        }
        if (!accept) {
            neighbor_invoke(nbr, NeighborEvent::SeqNumMismatch);
            return;
        }
        // Accepted: this is the implied acknowledgement of our last DD.
        const std::size_t ack = std::min(nbr.last_dd_lsa_header_index, nbr.dbase_sum_list.size());
        nbr.dbase_sum_list.erase(nbr.dbase_sum_list.begin(),
                                 nbr.dbase_sum_list.begin() + static_cast<std::ptrdiff_t>(ack));
        if (nbr.master_status) {
            (void)op_ev_cancel_if_pending(nbr.rxmt_timer);
            nbr.rxmt_timer = Evhandle{};
            if (nbr.last_message) {
                (void)op_pk_destroy(*nbr.last_message);
                nbr.last_message.reset();
            }
        }
    } else if (st == NeighborState::Loading || st == NeighborState::Full) {
        // ---- Loading / Full: only duplicates are tolerated
        if (fields->options != nbr.options || i_set) {
            neighbor_invoke(nbr, NeighborEvent::SeqNumMismatch);
            return;
        }
        if (nbr.master_status && fields->sequence_number == nbr.sequence_num - 1) return;
        if (!nbr.master_status && fields->sequence_number == nbr.sequence_num) {
            if (nbr.dbase_sum_list.empty()) {
                neighbor_invoke(nbr, NeighborEvent::SeqNumMismatch);
                return;
            }
            neighbor_send_dd(nbr, 0, nbr.dbase_sum_list, false);
            return;
        }
        neighbor_invoke(nbr, NeighborEvent::SeqNumMismatch);
        return;
    }

    // ---- process the carried LSA headers
    // `num_dbase_sum` is sampled BEFORE the headers are processed and never re-sampled, which is
    // what makes the master send one more empty DD when the headers empty the list (spec 6.18).
    const std::size_t num_dbase_sum = nbr.dbase_sum_list.size();
    OspfArea* area = intf.parent_area;
    for (const LsaHeader& h : fields->headers) {
        if (!lsa_type_valid_v2(static_cast<int>(h.type))) {
            (void)op_sim_error(OPC_SIM_ERROR_ABORT, msg::unknown_lsa_type_in_dd(), "");
            return;
        }
        LsaRef db = lsa_lookup(router, area, h.type, h.link_state_id, h.router_id);
        const int cmp = db ? lsa_compare(h, db->header) : 1;
        auto drop_matching_summary = [&nbr, &h] {
            for (std::size_t i = 0; i < nbr.dbase_sum_list.size(); ++i) {
                if (!nbr.dbase_sum_list[i].same_lsa(h)) continue;
                nbr.dbase_sum_list.erase(nbr.dbase_sum_list.begin() + static_cast<std::ptrdiff_t>(i));
                return;
            }
        };
        if (!db || cmp == 1) {
            drop_matching_summary();
            nbr.ls_request_list.push_back(h);
        } else if (cmp == 0) {
            drop_matching_summary();
        }
        // When OUR copy is newer the summary list is deliberately NOT touched: the newer
        // instance still has to be offered to the neighbour.
    }

    // ---- reply
    if (nbr.master_status) {
        nbr.sequence_num = nbr.sequence_num + 1;
        nbr.last_dd_lsa_header_index = 0;
        if (num_dbase_sum == 0 && !m_set) {
            neighbor_invoke(nbr, NeighborEvent::ExchgDone);
            return;
        }
        if (num_dbase_sum == 0) {
            neighbor_send_dd(nbr, 0, {}, true);
            return;
        }
        const auto have = static_cast<std::int64_t>(nbr.dbase_sum_list.size());
        int flags = 0;
        std::size_t index = 0;
        if (mtu_bits > static_cast<std::int64_t>(kDdHeaderBits) + 160 * have) {
            flags = 0;
            index = nbr.dbase_sum_list.size();
        } else {
            flags = dd_flag::kMore;
            index = max_dd_headers(intf.mtu);
        }
        if (index > nbr.dbase_sum_list.size()) index = nbr.dbase_sum_list.size();
        nbr.last_dd_lsa_header_index = index;
        std::vector<LsaHeader> body(nbr.dbase_sum_list.begin(),
                                    nbr.dbase_sum_list.begin() + static_cast<std::ptrdiff_t>(index));
        neighbor_send_dd(nbr, flags, body, true);
        return;
    }
    // we are the slave
    nbr.sequence_num = fields->sequence_number;
    nbr.last_dd_lsa_header_index = 0;
    const std::size_t per_packet = max_dd_headers(intf.mtu);
    // Spec 6.18, exactly: |list| * 160 / (mtu_bits - 256) + 1. Note this is NOT
    // |list| / per_packet + 1 -- the division is done before the floor, so a list that fits in
    // one packet gives 1 and not 2.
    const std::size_t packets_to_send =
        mtu_bits > static_cast<std::int64_t>(kDdHeaderBits)
            ? static_cast<std::size_t>((static_cast<std::int64_t>(nbr.dbase_sum_list.size()) * 160) /
                                       (mtu_bits - static_cast<std::int64_t>(kDdHeaderBits))) +
                  1
            : 1;
    // The second disjunct reads the STALE count sampled before the headers were processed, as
    // the reference model does; the branch is the same either way, because a list the header
    // processing emptied also makes `packets_to_send` 1.
    if (packets_to_send == 1 || num_dbase_sum == 0) {
        const std::size_t index = nbr.dbase_sum_list.size();
        nbr.last_dd_lsa_header_index = index;
        neighbor_send_dd(nbr, 0, nbr.dbase_sum_list, false);
        if (!m_set) {
            const double at = op_sim_time_sec().value_or(0.0) + intf.router_dead_interval;
            (void)op_ev_cancel_if_pending(nbr.dbase_sum_free_timer);
            auto h = op_intrpt_schedule_call(
                at, 0, [](void* arg) { neighbor_dbase_sum_free(*static_cast<OspfNeighbor*>(arg)); }, &nbr);
            nbr.dbase_sum_free_timer = h.value_or(Evhandle{});
            neighbor_invoke(nbr, NeighborEvent::ExchgDone);
        }
        return;
    }
    nbr.last_dd_lsa_header_index = per_packet;
    std::vector<LsaHeader> body(nbr.dbase_sum_list.begin(),
                                nbr.dbase_sum_list.begin() + static_cast<std::ptrdiff_t>(per_packet));
    neighbor_send_dd(nbr, dd_flag::kMore, body, false);
}

// ---- LS Request (spec 6.19) -------------------------------------------------------------------
void link_state_request_message_rcvd(OspfRouter& router, packet::Packet& pk, Ipv4Address rcv_intf_addr,
                                     Ipv4Address src_addr) {
    OspfModuleData& md = *router.module_data;
    auto fields = parse_ls_request(pk);
    if (!fields) {
        // The decoder is strict: a malformed field block, or an LSA header whose type is
        // outside 1..5, fails the whole packet rather than one LSA (sim/docs/ospf.md
        // section 4). The drop is at least written down, instead of being silent.
        ospf_warn(md, "packet_decode_failed", msg::packet_decode_failed("ls_request"));
        return;
    }
    OspfInterface* intf_ptr = rcvd_pkt_header_check(router, fields->hdr, rcv_intf_addr, src_addr);
    if (intf_ptr == nullptr) {
        ospf_warn(md, "lsr_inconsistent_header", msg::lsr_inconsistent_header());
        return;
    }
    OspfInterface& intf = *intf_ptr;
    OspfNeighbor* nbr_ptr = find_neighbor(intf, fields->hdr.router_id, src_addr);
    if (nbr_ptr == nullptr || nbr_ptr->state < NeighborState::Exchange) return;
    OspfNeighbor& nbr = *nbr_ptr;
    OspfArea* area = intf.parent_area;

    std::vector<Lsa> reply;  // inserted at the HEAD, so the replies are in reverse request order
    for (const LsaHeader& h : fields->headers) {
        LsaRef lsa = lsa_lookup(router, area, h.type, h.link_state_id, h.router_id);
        if (!lsa) {
            neighbor_invoke(nbr, NeighborEvent::BadLsReq);
            return;  // the rest of the request is abandoned
        }
        reply.insert(reply.begin(), *lsa);
    }
    std::size_t idx = 0;
    while (idx < reply.size()) {
        std::vector<Lsa> batch;
        while (idx < reply.size()) {
            batch.push_back(reply[idx]);
            ++idx;
            if (idx < reply.size()) {
                const auto mtu_bits = static_cast<std::int64_t>(intf.mtu) * 8;
                const auto have = static_cast<std::int64_t>(ls_update_size_bits(batch));
                const auto need = static_cast<std::int64_t>(reply[idx].size_bits());
                if (have > mtu_bits - need) break;
            }
        }
        send_ls_update_to(nbr, std::move(batch));
    }
}

// ---- LS Update (spec 6.20) --------------------------------------------------------------------
void link_state_update_message_rcvd(OspfRouter& router, packet::Packet& pk, Ipv4Address rcv_intf_addr,
                                    Ipv4Address src_addr, bool is_dest_multicast) {
    OspfModuleData& md = *router.module_data;
    auto fields = parse_ls_update(pk);
    if (!fields) {
        // The decoder is strict: a malformed field block, or an LSA header whose type is
        // outside 1..5, fails the whole packet rather than one LSA (sim/docs/ospf.md
        // section 4). The drop is at least written down, instead of being silent.
        ospf_warn(md, "packet_decode_failed", msg::packet_decode_failed("ls_update"));
        return;
    }
    OspfInterface* intf_ptr = rcvd_pkt_header_check(router, fields->hdr, rcv_intf_addr, src_addr);
    if (intf_ptr == nullptr) {
        ospf_warn(md, "lsu_inconsistent_header", msg::lsu_inconsistent_header());
        return;
    }
    OspfInterface& intf = *intf_ptr;
    OspfNeighbor* nbr = find_neighbor(intf, fields->hdr.router_id, src_addr);
    if (nbr == nullptr) return;
    const NeighborState floor = intf.interface_type == InterfaceType::Manet ? NeighborState::TwoWay
                                                                           : NeighborState::Exchange;
    if (nbr->state < floor) return;
    if (intf.parent_area == nullptr) return;
    lsa_list_process(std::move(fields->lsas), *intf.parent_area, *nbr, is_dest_multicast);
}

// ---- LS Acknowledgement (spec 6.21) -----------------------------------------------------------
void link_state_ack_message_rcvd(OspfRouter& router, packet::Packet& pk, Ipv4Address rcv_intf_addr,
                                 Ipv4Address src_addr) {
    OspfModuleData& md = *router.module_data;
    auto fields = parse_ls_ack(pk);
    if (!fields) {
        // The decoder is strict: a malformed field block, or an LSA header whose type is
        // outside 1..5, fails the whole packet rather than one LSA (sim/docs/ospf.md
        // section 4). The drop is at least written down, instead of being silent.
        ospf_warn(md, "packet_decode_failed", msg::packet_decode_failed("ls_ack"));
        return;
    }
    OspfInterface* intf_ptr = rcvd_pkt_header_check(router, fields->hdr, rcv_intf_addr, src_addr);
    if (intf_ptr == nullptr) {
        ospf_warn(md, "lsack_inconsistent_header", msg::lsack_inconsistent_header());
        return;
    }
    OspfInterface& intf = *intf_ptr;
    OspfNeighbor* nbr = find_neighbor(intf, fields->hdr.router_id, src_addr);
    if (nbr == nullptr || nbr->state < NeighborState::Exchange) return;
    for (const LsaHeader& h : fields->headers) {
        LsaRef lsa = neighbor_lsa_rxmt_find(*nbr, h);
        if (lsa && lsa_compare(h, lsa->header) == 0) {
            (void)neighbor_lsa_rxmt_remove(*nbr, h);
            if (ospf_tracing(md, trace_tag::message_ls_ack)) {
                ospf_trace(md, trace_tag::message_ls_ack,
                           msg::lsa_acknowledged(h.sequence_num, h.router_id.to_string(),
                                                 nbr->nbr_id.to_string()));
            }
        }
        // An acknowledgement for an instance that is not identical is silently ignored.
    }
}

}  // namespace netlab::ospf
