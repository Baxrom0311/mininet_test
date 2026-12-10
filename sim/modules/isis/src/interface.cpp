#include "netlab/isis/interface.hpp"

#include <algorithm>
#include <format>

#include "netlab/ip/formats.hpp"
#include "netlab/isis/formats.hpp"
#include "netlab/isis/ls.hpp"
#include "netlab/isis/system.hpp"

namespace netlab::isis {

using namespace netlab::process;
using namespace netlab::process::kp;

// ---- transmission ------------------------------------------------------------------------------
namespace {

// Spec 10.2: one `ip_encap_req_v4` ICI per send, addressed to the directed broadcast of the
// outgoing interface's subnet with `out_intf_index` set so that IP bypasses its lookup. OPNET
// caches one ICI for the whole node; we build it per send, which is observably identical and
// avoids a shared mutable object across partitions (spec 21.4).
void send_over_ip(System& sys, Interface& intf, packet::Packet pk) {
    auto ici = op_ici_create(ip::fmt_name::encap_req_v4);
    if (!ici) {
        (void)op_pk_destroy(pk);
        return;
    }
    const netaddr::Ipv4Address dest = intf.prefix.broadcast();
    (void)op_ici_attr_set_int64(*ici, "dest_addr", static_cast<std::int64_t>(dest.value()));
    (void)op_ici_attr_set_int64(*ici, "src_addr", static_cast<std::int64_t>(intf.ip_address.value()));
    (void)op_ici_attr_set_int32(*ici, "out_intf_index", intf.index);
    (void)op_ici_attr_set_int32(*ici, "version", 4);
    (void)op_ici_attr_set_int32(*ici, "TTL", 1);
    (void)op_ici_attr_set_int32(*ici, "Type of Service", 0);
    (void)op_ici_attr_set_int32(*ici, "ECN", 0);
    (void)op_ici_attr_set_int32(*ici, "DF", 0);
    (void)op_ici_install(std::move(*ici));
    sys.stats.count_sent(pk.size_bits());
    // A forced send, so the IP layer runs nested inside the IS-IS event (spec 10.2).
    (void)op_pk_send_forced(std::move(pk), sys.ip_outstrm);
    (void)op_ici_install(std::nullopt);
}

}  // namespace

void interface_pdu_send(System& sys, Interface& intf, const Pdu& pdu) {
    if (!intf.is_up()) return;  // the coarse Up/Down test of spec 9.1
    auto pk = pdu_to_packet(pdu);
    if (!pk) return;
    const std::uint64_t bits = pk->size_bits();
    ++sys.counters.pdus_sent;
    switch (pdu.header.pdu_type) {
        case PduType::P2PIsh: ++sys.counters.ish_sent; break;
        case PduType::L1LanIih:
        case PduType::L2LanIih:
        case PduType::P2PIih: ++sys.counters.iih_sent; break;
        case PduType::L1Lsp:
        case PduType::L2Lsp: ++sys.counters.lsp_sent; break;
        case PduType::L1Csnp:
        case PduType::L2Csnp: ++sys.counters.csnp_sent; break;
        case PduType::L1Psnp:
        case PduType::L2Psnp: ++sys.counters.psnp_sent; break;
        default: break;
    }
    if (sys.cfg.record_history) {
        sys.pdu_trace.push_back(PduTraceEntry{op_sim_time().value_or(SimTime{}), pdu.header.pdu_type, intf.index,
                                              bits, true, pdu.sequence_num});
    }
    send_over_ip(sys, intf, std::move(*pk));
}

// ---- the hello PDUs ----------------------------------------------------------------------------

void interface_ish_pdu_send(System& sys, Interface& intf) {
    Pdu pdu = pdu_create(PduType::P2PIsh, sys.system_id_len, sys.max_area_addrs);
    pdu.source_id = sys.system_id;
    interface_pdu_send(sys, intf, pdu);
}

std::vector<SystemNeighbor> iih_nbr_list_get(const IntfFsm& fsm, IpSupport family) {
    std::vector<SystemNeighbor> out;
    for (const std::unique_ptr<Neighbor>& n : fsm.neighbors) {
        if (n->state != NbrState::Initializing && n->state != NbrState::Up) continue;
        if (!supports(n->ip_support, family)) continue;
        SystemNeighbor e;
        e.nbr_id = Id::nbr_id(n->system_id);
        // The metric, address and interface index of an IIH's neighbour entries are deliberately
        // not filled in: the receive side reads only the id (spec 7.2).
        e.metric = kInvalidMetric;
        out.push_back(e);
    }
    return out;
}

void interface_iih_pdu_send(System& sys, IntfFsm& fsm) {
    Interface& intf = *fsm.intf;
    const bool p2p = intf.type == IntfType::P2P;
    const PduType type = p2p ? PduType::P2PIih : lan_iih_of(fsm.isis_level());
    Pdu pdu = pdu_create(type, sys.system_id_len, sys.max_area_addrs);
    pdu.source_id = sys.system_id;
    pdu.circuit_type = intf.circuit_type;
    // Both circuit types take the holding time from this level's LAN interval variable, even on
    // a point-to-point circuit, where the send chain uses a different one (spec 9.3).
    // Clamped to the field width before the cast: the interval and the multiplier are both
    // unvalidated attributes, and a double outside the destination's range makes the conversion
    // itself undefined (spec 24.19).
    pdu.holding_time = static_cast<std::uint32_t>(
        std::clamp(fsm.lan_iih_send_interval * static_cast<double>(fsm.hello_multiplier), 0.0,
                   static_cast<double>(kMaxHoldingTime)));
    if (p2p) {
        pdu.circuit_id = intf.circuit_id();
    } else {
        pdu.priority = fsm.priority;
        pdu.lan_id = fsm.lan_id;
    }
    // The TLVs, in the order the model appends them (spec 9.5).
    pdu.append(TlvType::IihMt, MtInfo{intf.ip_support, IpSupport::None});
    if (supports(intf.ip_support, IpSupport::Ipv6)) {
        pdu.append(TlvType::IihIpv6IntfAddresses, netaddr::Ipv6Address{});
    }
    pdu.append(TlvType::AreaAddresses, sys.areas);
    if (!p2p) {
        // On a broadcast interface both neighbour TLVs are always present (spec 9.5).
        pdu.append(TlvType::IsNeighbors, iih_nbr_list_get(fsm, IpSupport::Ipv4));
        pdu.append(TlvType::IsIpv6Neighbors, iih_nbr_list_get(fsm, IpSupport::Ipv6));
    }
    if (supports(intf.ip_support, IpSupport::Ipv4)) {
        // Exactly one address: the interface's primary (spec 9.5).
        pdu.append(TlvType::IpIntfAddresses, std::vector<netaddr::Ipv4Address>{intf.ip_address});
    }
    interface_pdu_send(sys, intf, pdu);
}

// ---- acceptance --------------------------------------------------------------------------------

bool iih_is_two_way(const System& sys, const Interface& intf, const Pdu& pdu) {
    const auto id_len = static_cast<int>(sys.system_id_len);
    const auto scan = [&](TlvType t) {
        const Tlv* tlv = pdu.find(t);
        if (tlv == nullptr) return false;
        const std::vector<SystemNeighbor>* list = tlv->neighbors();
        if (list == nullptr) return false;
        for (const SystemNeighbor& e : *list) {
            if (Id::compare(e.nbr_id, sys.system_id, id_len) == 0) return true;
        }
        return false;
    };
    if (supports(intf.ip_support, IpSupport::Ipv4) && scan(TlvType::IsNeighbors)) return true;
    if (supports(intf.ip_support, IpSupport::Ipv6) && scan(TlvType::IsIpv6Neighbors)) return true;
    return false;
}

bool iih_pdu_check(const System& sys, const Interface& intf, const Pdu& pdu, bool& force_to_l2) {
    force_to_l2 = false;
    // A level-2 LAN IIH is accepted with no area check at all (spec 7.3).
    if (pdu.header.pdu_type == PduType::L2LanIih) return true;
    std::vector<Id> pdu_areas;
    if (const Tlv* tlv = pdu.find(TlvType::AreaAddresses); tlv != nullptr) {
        if (const std::vector<Id>* v = tlv->areas(); v != nullptr) pdu_areas = *v;
    }
    const bool area_match = area_lists_compare(sys.areas, pdu_areas);
    if (area_match) return true;
    if (intf.circuit_type == Level::L1 || pdu.circuit_type == Level::L1) return false;
    force_to_l2 = true;
    return true;
}

// ---- the DIS election --------------------------------------------------------------------------

DisStatus dis_elect(IntfFsm& fsm) {
    System& sys = *fsm.system;
    Interface& intf = *fsm.intf;
    fsm.lan_id = Id::lan_id(sys.system_id, intf.circuit_id());  // provisional: assume we win
    Id dis_sys_id = sys.system_id;
    std::uint32_t dis_priority = fsm.priority;
    Id dis_lan_id{};
    DisStatus local_status = DisStatus::Dis;
    fsm.dis_nbr = nullptr;
    for (const std::unique_ptr<Neighbor>& n : fsm.neighbors) {
        if (n->state != NbrState::Up) continue;  // only `Up` neighbours take part (spec 8.1)
        const bool better = n->priority > dis_priority ||
                            (n->priority == dis_priority &&
                             Id::compare(n->system_id, dis_sys_id, kDefaultIdLen) > 0);
        if (!better) continue;
        dis_priority = n->priority;
        dis_sys_id = n->system_id;
        dis_lan_id = n->lan_id;
        fsm.dis_nbr = n.get();
        local_status = DisStatus::DisOther;
    }
    fsm.dis_sysid = dis_sys_id;
    if (local_status == DisStatus::DisOther) fsm.lan_id = dis_lan_id;
    return local_status;
}

// ---- receive-side helpers ----------------------------------------------------------------------

void neighbor_absorb_iih(Neighbor& nbr, const Pdu& pdu) {
    // A missing MT TLV is read as IPv4-only (spec 6.5, 7.2).
    IpSupport support = IpSupport::Ipv4;
    IpSupport attach = IpSupport::None;
    if (const Tlv* tlv = pdu.find(TlvType::IihMt); tlv != nullptr) {
        if (const MtInfo* mt = tlv->mt(); mt != nullptr) {
            support = mt->ip_ver_support;
            attach = mt->mt_attach_status;
        }
    }
    nbr.ip_support = support;
    nbr.mt_attach_status = attach;
    if (supports(support, IpSupport::Ipv4) && !nbr.address_valid()) {
        if (const Tlv* tlv = pdu.find(TlvType::IpIntfAddresses); tlv != nullptr) {
            if (const auto* v = tlv->addresses(); v != nullptr && !v->empty()) nbr.address = v->front();
        }
    }
}

bool ish_pdu_rcvd(IntfFsm& fsm, const Pdu& pdu) {
    System& sys = *fsm.system;
    // More than one neighbour on a point-to-point interface: one minor diagnostic, and the ISH
    // is ignored (spec 7.1; one of the two unconditional diagnostics of spec 20.3).
    if (fsm.neighbors.size() > 1) {
        Logger::diagnostic_minor(std::format(
            "IS-IS: an ISH arrived on point-to-point interface {} ({}), which already has {} neighbours",
            fsm.intf->name, fsm.intf->ip_address.to_string(), fsm.neighbors.size()));
        return false;
    }
    if (fsm.neighbors.size() == 1) {
        Neighbor* existing = fsm.neighbors.front().get();
        if (Id::compare(existing->system_id, pdu.source_id, kDefaultIdLen) == 0) return true;  // nothing to do
        neighbor_destroy(fsm, existing);
    }
    (void)neighbor_create(fsm, pdu.source_id);
    (void)sys;
    return true;
}

void lan_iih_pdu_rcvd(IntfFsm& fsm, std::unique_ptr<Pdu> pdu) {
    System& sys = *fsm.system;
    const Id nbr_id = pdu->source_id;
    const int invoke_code = iih_is_two_way(sys, *fsm.intf, *pdu) ? code::kLanTwoWay : code::kLanOneWay;
    // Hands the PDU to the neighbour process, which takes ownership of it and clears `data`;
    // anything left over is ours to destroy.
    const auto hand_over = [&](Neighbor& nbr) {
        if (!nbr.proc.valid()) return;
        InvokeInfo info{invoke_code, pdu.release()};
        (void)op_pro_invoke(nbr.proc, &info);
        pdu.reset(static_cast<Pdu*>(info.data));
    };
    Neighbor* nbr = fsm.find_neighbor(nbr_id);
    if (nbr != nullptr) {
        hand_over(*nbr);
        return;
    }
    nbr = neighbor_create(fsm, nbr_id);
    if (invoke_code == code::kLanTwoWay) {
        // A brand-new neighbour whose first IIH already lists us goes straight to `Up`.
        hand_over(*nbr);
        return;
    }
    // The one-way branch absorbs the IIH's information here, because the FSM would discard it,
    // and it deliberately does NOT latch the priority or the LAN id (spec 7.2).
    neighbor_absorb_iih(*nbr, *pdu);
}

// ---- timers ------------------------------------------------------------------------------------
namespace {

bool timer_armed(const Evhandle& h) { return op_ev_valid(h) && op_ev_pending(h).value_or(false); }

void lan_iih_trampoline(void* arg) { lan_iih_timer_set(*static_cast<IntfFsm*>(arg)); }
void csnp_trampoline(void* arg) { csnp_timer_set(*static_cast<IntfFsm*>(arg)); }
void psnp_trampoline(void* arg) { psnp_timer_set(*static_cast<IntfFsm*>(arg)); }
void p2p_iih_trampoline(void* arg) { p2p_iih_timer_set(*static_cast<IntfFsm*>(arg)); }

void ish_trampoline(void* arg) {
    auto* intf = static_cast<Interface*>(arg);
    if (intf->system != nullptr) ish_timer_set(*intf, *intf->system);
}

}  // namespace

void lan_iih_timer_set(IntfFsm& fsm) {
    System& sys = *fsm.system;
    const double interval = fsm.lan_iih_send_interval;
    // The efficiency check gates the send as well as the re-arming, so the last IIH of a run
    // goes out one interval BEFORE the stop time, not at it.
    if (!sim_efficiency_check(sys, interval)) return;
    if (timer_armed(fsm.lan_iih_timer)) return;
    interface_iih_pdu_send(sys, fsm);
    const SimTime at = op_sim_time().value_or(SimTime{}) + SimTime::from_seconds(interval);
    auto ev = op_intrpt_schedule_call(at, 0, lan_iih_trampoline, &fsm);
    if (ev) fsm.lan_iih_timer = *ev;
}

void ish_timer_set(Interface& intf, System& sys) {
    const double interval = intf.ish_send_interval;
    if (!sim_efficiency_check(sys, interval)) return;
    if (timer_armed(intf.ish_timer)) return;
    interface_ish_pdu_send(sys, intf);
    const SimTime at = op_sim_time().value_or(SimTime{}) + SimTime::from_seconds(interval);
    auto ev = op_intrpt_schedule_call(at, 0, ish_trampoline, &intf);
    if (ev) intf.ish_timer = *ev;
}

// The chain is started from a neighbour process entering `Initializing` (spec 6.2), but its
// argument is the interface FSM: the model passes the neighbour, whose memory
// `isis_neighbor_destroy` frees while the chain is still armed -- the handle lives on the
// interface and is only cancelled when the interface goes down -- so the reference model reads
// freed memory there. Carrying the FSM reproduces the IIH content exactly (the PDU is built from
// the level FSM, not from the neighbour) without the dangling pointer, at the cost of one
// documented difference: after the last neighbour of a point-to-point circuit dies, our chain
// keeps sending IIHs until the interface goes down (sim/docs/isis.md).
void p2p_iih_timer_set(IntfFsm& fsm) {
    if (fsm.intf == nullptr || fsm.system == nullptr) return;
    Interface& intf = *fsm.intf;
    // The interval and the handle live on the shared parent interface, so whichever level's
    // child arms the chain first wins and the other finds it pending (spec 6.2).
    System& sys = *fsm.system;
    const double interval = intf.p2p_iih_send_interval;
    if (!sim_efficiency_check(sys, interval)) return;
    if (timer_armed(intf.p2p_iih_timer)) return;
    interface_iih_pdu_send(sys, fsm);
    const SimTime at = op_sim_time().value_or(SimTime{}) + SimTime::from_seconds(interval);
    auto ev = op_intrpt_schedule_call(at, 0, p2p_iih_trampoline, &fsm);
    if (ev) intf.p2p_iih_timer = *ev;
}

void wait_timer_set(IntfFsm& fsm) {
    // Single shot per visit to `Waiting`: the model arms it only when no handle is valid, and a
    // handle whose event has fired or been cancelled is invalid there. In our engine a handle
    // stays "valid" after its event fired, so the equivalent test is "valid and still pending".
    if (timer_armed(fsm.wait_timer)) return;
    const SimTime at = op_sim_time().value_or(SimTime{}) + SimTime::from_seconds(fsm.wait_interval);
    auto ev = op_intrpt_schedule_self(at, code::kWaitTimer);
    if (ev) fsm.wait_timer = *ev;
}

void csnp_timer_set(IntfFsm& fsm) {
    System& sys = *fsm.system;
    const double interval = fsm.csnp_interval;
    if (!sim_efficiency_check(sys, interval)) return;
    if (timer_armed(fsm.csnp_timer)) return;
    ls_csnp_pdu_send(sys, fsm);
    const SimTime at = op_sim_time().value_or(SimTime{}) + SimTime::from_seconds(interval);
    auto ev = op_intrpt_schedule_call(at, 0, csnp_trampoline, &fsm);
    if (ev) fsm.csnp_timer = *ev;
}

void psnp_timer_set(IntfFsm& fsm) {
    if (timer_armed(fsm.psnp_timer)) return;
    System& sys = *fsm.system;
    if (fsm.psnp_required) ls_psnp_pdu_send(sys, fsm);
    ++fsm.retrans_count;
    // A short compared against a double, so it behaves as "every ceil(Retransmit Interval)
    // seconds" (spec 5.8).
    if (static_cast<double>(fsm.retrans_count) >= fsm.retrans_interval) {
        ls_lsp_retransmit(sys, fsm);
        fsm.retrans_count = 0;
    }
    // The PSNP tick has no simulation-efficiency guard (spec 5.8, T-33).
    const SimTime at = op_sim_time().value_or(SimTime{}) + SimTime::from_seconds(kPsnpTickSeconds);
    auto ev = op_intrpt_schedule_call(at, 0, psnp_trampoline, &fsm);
    if (ev) fsm.psnp_timer = *ev;
}

void interface_timers_cancel(IntfFsm& fsm) {
    const auto cancel = [](Evhandle& h) {
        if (op_ev_valid(h) && op_ev_pending(h).value_or(false)) (void)op_ev_cancel(h);
        h = Evhandle{};
    };
    cancel(fsm.lan_iih_timer);
    cancel(fsm.wait_timer);
    cancel(fsm.csnp_timer);
    cancel(fsm.psnp_timer);
    // The ISH and point-to-point IIH handles are per interface, not per level, so either level
    // going down silences both chains (spec 5.2).
    if (fsm.intf != nullptr) {
        cancel(fsm.intf->ish_timer);
        cancel(fsm.intf->p2p_iih_timer);
    }
}

}  // namespace netlab::isis
