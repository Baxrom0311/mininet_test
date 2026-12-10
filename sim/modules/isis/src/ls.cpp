#include "netlab/isis/ls.hpp"

#include <algorithm>
#include <format>

#include "netlab/isis/interface.hpp"
#include "netlab/isis/system.hpp"

namespace netlab::isis {

using namespace netlab::process;
using namespace netlab::process::kp;

// ---- flag helpers ------------------------------------------------------------------------------

void lsp_flag_set_all_in_level(const System& sys, Pdu& lsp, LspFlag flag, Level level) {
    for (std::size_t i = 0; i < sys.intf_table.size(); ++i) {
        const Interface* intf = sys.intf_table[i].get();
        if (intf == nullptr || !intf->runs_level(level)) continue;
        lsp.flag_set(flag, i);
    }
}

void lsp_flag_clear_all_in_level(const System& sys, Pdu& lsp, LspFlag flag, Level level) {
    for (std::size_t i = 0; i < sys.intf_table.size(); ++i) {
        const Interface* intf = sys.intf_table[i].get();
        if (intf == nullptr || !intf->runs_level(level)) continue;
        lsp.flag_clear(flag, i);
    }
}

// ---- scheduling helpers ------------------------------------------------------------------------

void post_to_root(System& sys, SimTime at, int code) {
    if (!sys.root.valid()) return;
    (void)op_intrpt_schedule_process(sys.root, at, code);
}

void schedule_route_calc(System& sys, IpSupport families, double delay) {
    const IpSupport both = support_and(families, sys.node_ip_support);
    const bool want4 = supports(both, IpSupport::Ipv4);
    const bool want6 = supports(both, IpSupport::Ipv6);
    if (!want4 && !want6) return;
    const auto pending = [](const Evhandle& h) { return op_ev_valid(h) && op_ev_pending(h).value_or(false); };
    const bool free4 = !pending(sys.rt_calc_ev[index_of(Topology::Ipv4)]);
    const bool free6 = !pending(sys.rt_calc_ev[index_of(Topology::Ipv6)]);
    int code = 0;
    bool claim4 = false;
    bool claim6 = false;
    if (want4 && want6) {
        if (free4 && free6) {
            code = code::kL1RteTableCalc;
            claim4 = claim6 = true;
        } else if (free4) {
            code = code::kL1Ipv4RteTableCalc;
            claim4 = true;
        } else if (free6) {
            // The model's quirk: an IPv6-only calculation also occupies the IPv4 slot and blocks
            // the next IPv4 scheduling until it fires (spec 5.6).
            code = code::kL1Ipv6RteTableCalc;
            claim4 = claim6 = true;
        } else {
            return;
        }
    } else if (want4) {
        if (!free4) return;
        code = code::kL1Ipv4RteTableCalc;
        claim4 = true;
    } else {
        if (!free6) return;
        code = code::kL1Ipv6RteTableCalc;
        claim6 = true;
    }
    if (!sys.root.valid()) return;
    const SimTime at = op_sim_time().value_or(SimTime{}) + SimTime::from_seconds(delay);
    auto ev = op_intrpt_schedule_process(sys.root, at, code);
    if (!ev) return;
    if (claim4) sys.rt_calc_ev[index_of(Topology::Ipv4)] = *ev;
    if (claim6) sys.rt_calc_ev[index_of(Topology::Ipv6)] = *ev;
}

// ---- flooding ----------------------------------------------------------------------------------

std::size_t ls_flood(System& sys, Pdu& lsp) {
    const Level level = lsp.level();
    std::size_t sent = 0;
    for (std::size_t i = 0; i < sys.intf_table.size(); ++i) {
        if (!lsp.flag(LspFlag::Srm, i)) continue;
        Interface* intf = sys.intf_table[i].get();
        if (intf == nullptr) continue;
        IntfFsm* fsm = intf->fsm_of(level);
        if (fsm == nullptr) continue;
        if (fsm->num_up_neighbors == 0) continue;
        interface_pdu_send(sys, *intf, lsp);
        ++sent;
        // On a broadcast circuit the flag is cleared at once: a LAN flood is not acknowledged
        // per neighbour and the periodic CSNP repairs losses. On a point-to-point circuit SRM
        // stays set until a PSNP or CSNP clears it (spec 12.2).
        if (intf->type == IntfType::Broadcast) lsp.flag_clear(LspFlag::Srm, i);
    }
    return sent;
}

// ---- receiving an LSP --------------------------------------------------------------------------

namespace {

// Spec 3.3 defines exactly one shape for an LSP id: the system id, the pseudonode byte and the
// LSP number. The reference model never validates it, because it hands PDUs around as structures
// and never decodes an id off a wire; ours does, so an id of any other length can arrive. One
// that does must not reach the database: `AreaLspDb::find` looks entries up with the model's
// prefix comparison, which answers `kIncomparable` for an empty id, so a database entry built
// from one can never be found, replaced or aged out again -- and it would be re-advertised in
// every CSNP this node sends, so each neighbour would materialise its own copy (spec 24.21).
bool lsp_id_well_formed(const System& sys, const Id& lsp_id) {
    return lsp_id.len() == sys.system_id_len + 2;
}

}  // namespace

void ls_lsp_pdu_rcvd(System& sys, IntfFsm& fsm, std::unique_ptr<Pdu> lsp) {
    if (lsp == nullptr || fsm.intf == nullptr) return;
    if (!lsp_id_well_formed(sys, lsp->lsp_id)) {
        isisnl_discard_packet(sys.log, sys.node_name, lsp->header, "malformed LSP id");
        return;
    }
    const Level level = lsp->level();
    const auto rcvd_ix = static_cast<std::size_t>(fsm.intf->index);
    const bool rcvd_p2p = fsm.intf->type == IntfType::P2P;
    Pdu* existing = lsp_lookup(sys, level, lsp->lsp_id);

    // Case A: the LSP claims to come from us. The test is a prefix comparison over the system-id
    // length, so it also catches our own pseudonode LSPs (spec 12.3).
    if (Id::compare(sys.system_id, lsp->lsp_id, static_cast<int>(sys.system_id_len)) == 0) {
        if (existing == nullptr) {
            Logger::diagnostic_major(std::format(
                "IS-IS on {}: received a copy of our own LSP {} but hold none ourselves",
                sys.node_name, lsp->lsp_id.dotted()));
            return;  // the received LSP is destroyed with `lsp`
        }
        if (lsp->sequence_num > existing->sequence_num) {
            // The sequence-number recovery mechanism: jump the counter past the copy we saw and
            // re-flood the stored LSP, without regenerating its content. The counter it jumps is
            // always the router-LSP counter, even for a pseudonode LSP (spec 12.3).
            // `existing->seq = next_lsp_seq_num = lsp->seq + 1`: both take the same value, so
            // the next LSP this router generates carries that number again (spec 12.3).
            existing->sequence_num = lsp->sequence_num + 1;
            sys.control(level).next_lsp_seq_num = lsp->sequence_num + 1;
            lsp_flag_set_all_in_level(sys, *existing, LspFlag::Srm, level);
            (void)ls_flood(sys, *existing);
            return;
        }
        // Otherwise fall through to the normal path.
    }

    const bool have = existing != nullptr;
    const std::uint32_t existing_seq = have ? existing->sequence_num : 0;
    const bool newer = !have || lsp->sequence_num > existing_seq;

    if (newer) {
        const Id id = lsp->lsp_id;
        const IpSupport support = lsp->ip_support;
        auto old = lsp_install(sys, level, std::move(lsp));
        old.reset();
        // The families both the LSP and we support, at the 0.5 s route-calculation damping.
        schedule_route_calc(sys, support, kRteCalcDelaySeconds);
        Pdu* installed = lsp_lookup(sys, level, id);
        if (installed == nullptr) return;
        lsp_flag_set_all_in_level(sys, *installed, LspFlag::Srm, level);
        installed->flag_clear(LspFlag::Srm, rcvd_ix);
        if (rcvd_p2p) {
            lsp_flag_clear_all_in_level(sys, *installed, LspFlag::Ssn, level);
            installed->flag_set(LspFlag::Ssn, rcvd_ix);
            fsm.psnp_required = true;
        }
        (void)ls_flood(sys, *installed);
        return;
    }

    if (lsp->sequence_num == existing_seq) {
        existing->flag_clear(LspFlag::Srm, rcvd_ix);
        existing->flag_set(LspFlag::Ssn, rcvd_ix);
        fsm.psnp_required = true;
    } else {
        // Ours is newer: push it back at the sender.
        existing->flag_set(LspFlag::Srm, rcvd_ix);
        existing->flag_clear(LspFlag::Ssn, rcvd_ix);
    }
    // `lsp` goes out of scope: the received PDU is destroyed.
}

// ---- receiving a CSNP or PSNP ------------------------------------------------------------------

void ls_snp_pdu_rcvd(System& sys, IntfFsm& fsm, const Pdu& snp) {
    if (fsm.intf == nullptr) return;
    const bool is_csnp = isis::is_csnp(snp.header.pdu_type);
    const Tlv* tlv = snp.find(TlvType::LspEntries);
    if (tlv == nullptr) return;
    const std::vector<LspEntry>* entries = tlv->entries();
    if (entries == nullptr || entries->empty()) return;

    const Level level = snp.level();
    const auto rcvd_ix = static_cast<std::size_t>(fsm.intf->index);
    const bool rcvd_p2p = fsm.intf->type == IntfType::P2P;
    AreaLspDb* db = lsp_dbase_get(sys, level);
    if (db == nullptr) return;

    // Every entry whose LSP id is not of the one shape spec 3.3 defines leaves the list before
    // the merge: such an id cannot name any LSP, and letting it take part would both create a
    // database entry nothing can ever find again and, through the "we have it, they do not"
    // branch, set SRM on LSPs the neighbour did in fact list. The reference model never sees
    // one, because it hands PDUs around as structures and decodes nothing (spec 24.21).
    std::vector<LspEntry> wire;
    wire.reserve(entries->size());
    for (const LspEntry& e : *entries) {
        if (lsp_id_well_formed(sys, e.lsp_id)) {
            wire.push_back(e);
        } else {
            isisnl_discard_packet(sys.log, sys.node_name, snp.header, "malformed LSP id in an SNP entry");
        }
    }
    if (wire.empty()) return;

    // The ordered merge of spec 12.4: both lists are sorted by LSP id.
    std::vector<LspEntry> new_lsps;
    std::size_t i = 0;
    std::size_t j = 0;
    const std::size_t n_entries = wire.size();
    while (i < n_entries || j < db->lsps.size()) {
        int cmp;
        if (j >= db->lsps.size()) {
            cmp = -1;
        } else if (i >= n_entries) {
            cmp = 1;
        } else {
            cmp = Id::compare_with_length(wire[i].lsp_id, db->lsps[j]->lsp_id);
        }
        if (cmp < 0) {
            // The neighbour has an LSP we do not: materialise a header-only placeholder with
            // sequence number 0 so that the next PSNP asks for it.
            new_lsps.push_back(wire[i]);
            fsm.psnp_required = true;
            ++i;
        } else if (cmp == 0) {
            Pdu& local = *db->lsps[j];
            const std::uint32_t remote_seq = wire[i].sequence_num;
            if (local.sequence_num == remote_seq) {
                local.flag_clear(LspFlag::Srm, rcvd_ix);
            } else if (local.sequence_num > remote_seq) {
                local.flag_clear(LspFlag::Ssn, rcvd_ix);
                local.flag_set(LspFlag::Srm, rcvd_ix);
            } else {
                local.flag_set(LspFlag::Ssn, rcvd_ix);
                fsm.psnp_required = true;
                if (rcvd_p2p) local.flag_clear(LspFlag::Srm, rcvd_ix);
            }
            ++i;
            ++j;
        } else {
            // We have an LSP the neighbour did not mention. A CSNP is a complete list, so push
            // it; a PSNP is partial, so ignore it.
            if (is_csnp) db->lsps[j]->flag_set(LspFlag::Srm, rcvd_ix);
            ++j;
        }
    }
    for (const LspEntry& e : new_lsps) {
        auto placeholder = std::make_unique<Pdu>(pdu_create(lsp_of(level), sys.system_id_len, sys.max_area_addrs));
        placeholder->lsp_id = e.lsp_id;
        placeholder->sequence_num = 0;
        placeholder->remaining_life = 0;
        // `isis_pdu_create` leaves the support at None, which is what keeps the placeholder out
        // of both topologies' SPF graphs and stops it advancing `last_update_time` (spec 14.1).
        placeholder->ip_support = IpSupport::None;
        auto old = lsp_install(sys, level, std::move(placeholder));
        old.reset();
        if (Pdu* p = lsp_lookup(sys, level, e.lsp_id); p != nullptr) p->flag_set(LspFlag::Ssn, rcvd_ix);
    }
}

// ---- sending CSNPs and PSNPs -------------------------------------------------------------------

std::vector<LspEntry> ls_lsp_entries_list_create(System& sys, IntfFsm& fsm, PduType type) {
    std::vector<LspEntry> out;
    if (fsm.intf == nullptr) return out;
    const Level level = level_of(type);
    const auto ix = static_cast<std::size_t>(fsm.intf->index);
    AreaLspDb* db = lsp_dbase_get(sys, level);
    if (db == nullptr) return out;
    const bool psnp = isis::is_psnp(type);
    for (const std::unique_ptr<Pdu>& lsp : db->lsps) {
        if (psnp) {
            if (!lsp->flag(LspFlag::Ssn, ix)) continue;
            lsp->flag_clear(LspFlag::Ssn, ix);  // cleared as the entry is taken (spec 12.5)
        }
        LspEntry e;
        e.lsp_id = lsp->lsp_id;
        e.sequence_num = lsp->sequence_num;
        e.remaining_life = 0;
        out.push_back(e);
    }
    return out;
}

void ls_snp_pdu_send(System& sys, IntfFsm& fsm, PduType type) {
    if (fsm.intf == nullptr) return;
    std::vector<LspEntry> entries = ls_lsp_entries_list_create(sys, fsm, type);
    if (entries.empty()) return;  // no PDU is sent at all (spec 9.5, 12.5)
    Pdu pdu = pdu_create(type, sys.system_id_len, sys.max_area_addrs);
    pdu.source_id = sys.system_id;
    if (isis::is_csnp(type)) {
        // Start and End describe the range actually present, not the full span (spec 9.3).
        pdu.start_lsp_id = entries.front().lsp_id;
        pdu.end_lsp_id = entries.back().lsp_id;
    }
    pdu.append(TlvType::LspEntries, std::move(entries));
    interface_pdu_send(sys, *fsm.intf, pdu);
}

void ls_csnp_pdu_send(System& sys, IntfFsm& fsm) { ls_snp_pdu_send(sys, fsm, csnp_of(fsm.isis_level())); }

void ls_psnp_pdu_send(System& sys, IntfFsm& fsm) {
    ls_snp_pdu_send(sys, fsm, psnp_of(fsm.isis_level()));
    fsm.psnp_required = false;
}

// ---- retransmission ----------------------------------------------------------------------------

std::size_t ls_lsp_retransmit(System& sys, IntfFsm& fsm) {
    if (fsm.intf == nullptr) return 0;
    const auto ix = static_cast<std::size_t>(fsm.intf->index);
    std::size_t sent = 0;
    // It neither clears SRM nor checks `num_up_neighbors` (spec 12.6).
    for (Pdu* lsp : area_lsp_all(sys, fsm.isis_level())) {
        if (!lsp->flag(LspFlag::Srm, ix)) continue;
        interface_pdu_send(sys, *fsm.intf, *lsp);
        ++sys.counters.lsp_retransmitted;
        ++sent;
    }
    return sent;
}

// ---- LSP generation ----------------------------------------------------------------------------
namespace {

// The address every LSP's TE Router ID carries. OPNET takes it from the IP/MPLS interface data;
// ours is the first loopback address of the node, falling back to the lowest interface address,
// which is deterministic and what a router would advertise.
netaddr::Ipv4Address te_router_id(const System& sys) {
    netaddr::Ipv4Address best{};
    for (const std::unique_ptr<Interface>& intf : sys.intf_table) {
        if (intf == nullptr) continue;
        if (intf->loopback) return intf->ip_address;
        if (best.is_unspecified() || intf->ip_address.value() < best.value()) best = intf->ip_address;
    }
    return best;
}

}  // namespace

bool ls_lsp_generate(System& sys, Level level) {
    // The three guards of spec 13.1.
    if (level != Level::L1 && level != Level::L2) return false;
    if (!has_level(sys.system_type, level)) return false;
    if (!sys.isis_active) return false;

    LevelControl& lc = sys.control(level);
    Pdu lsp = pdu_create(lsp_of(level), sys.system_id_len, sys.max_area_addrs);
    lsp.lsp_id = sys.own_lsp_id();
    lsp.sequence_num = lc.next_lsp_seq_num++;
    lsp.remaining_life = 0;
    lsp.ip_support = sys.node_ip_support;
    lsp.lsp_bit_fields = lsp_bits_of_system(sys.system_type);

    std::vector<SystemNeighbor> nbr_list;
    std::vector<IpReach> reach_list;
    std::vector<netaddr::Ipv4Address> addr_list;

    for (Interface* intf : lc.interfaces) {
        if (intf == nullptr) continue;
        if (intf->is_down()) continue;  // only `Down` is skipped (spec 13.3)
        IntfFsm* fsm = intf->fsm_of(level);
        const std::uint32_t metric = fsm != nullptr ? fsm->metric : kDefaultMetric;
        if (supports(sys.node_ip_support, IpSupport::Ipv4)) {
            // Every address of the interface goes into the IP Interface Addresses list; the
            // reachability entry is added only in a level-1 LSP, or for a level-2-only circuit
            // in a level-2 LSP, because otherwise the subnet is inherited from the level-1
            // route table instead (spec 13.3).
            const bool add_reach = level == Level::L1 || intf->circuit_type == Level::L2;
            addr_list.push_back(intf->ip_address);
            if (add_reach) {
                IpReach e;
                e.prefix = intf->prefix;
                e.metric = intf->loopback ? kLoopbackMetric : metric;
                e.intf_index = intf->index;
                reach_list.push_back(e);
            }
            for (std::size_t k = 0; k < intf->secondary_addresses.size(); ++k) {
                addr_list.push_back(intf->secondary_addresses[k]);
                if (!add_reach || k >= intf->secondary_prefixes.size()) continue;
                IpReach e;
                e.prefix = intf->secondary_prefixes[k];
                e.metric = intf->loopback ? kLoopbackMetric : metric;
                e.intf_index = intf->index;
                reach_list.push_back(e);
            }
        }
        // A loopback interface stops here: it has no neighbour entry and no FSM (spec 13.3, 16.2).
        if (intf->loopback || fsm == nullptr) continue;

        if (intf->type == IntfType::Broadcast) {
            IpSupport up_support = IpSupport::None;
            for (const std::unique_ptr<Neighbor>& n : fsm->neighbors) {
                if (n->state != NbrState::Up) continue;
                up_support = support_or(up_support, n->ip_support);
            }
            const IpSupport usable = support_and(intf->ip_support, up_support);
            if (supports(usable, IpSupport::Ipv4)) {
                SystemNeighbor e;
                // The pseudonode: our own LAN id when we are the DIS, the DIS's otherwise.
                // The model tests the interface STATE, not the election result, so a circuit that
                // is not (yet) in DIS-Other advertises its own LAN id.
                e.nbr_id = fsm->state == IntfState::DisOther && fsm->dis_nbr != nullptr
                               ? fsm->dis_nbr->lan_id
                               : fsm->lan_id;
                e.metric = fsm->metric;
                e.intf_index = intf->index;
                e.nbr_addr = intf->prefix.network();
                nbr_list.push_back(e);
            }
            continue;  // exactly one neighbour entry per family on a broadcast circuit
        }

        for (const std::unique_ptr<Neighbor>& n : fsm->neighbors) {
            if (n->state != NbrState::Up) continue;
            if (!supports(support_and(n->ip_support, intf->ip_support), IpSupport::Ipv4)) continue;
            SystemNeighbor e;
            e.nbr_id = Id::nbr_id(n->system_id);
            e.metric = fsm->metric;
            e.intf_index = intf->index;
            e.nbr_addr = n->address;
            // `TE_enabled` is hard-coded true, so this is unconditional (spec 13.3).
            if (intf->te_enabled) e.te = TeSubTlv{};
            nbr_list.push_back(e);
        }
    }

    std::vector<IpReach> ext_list;
    if (level == Level::L2) {
        // Level-1 routes are injected one entry per route, with the cost clamped to the level-2
        // link limit (spec 13.4).
        const std::uint32_t max_link = sys.max_link_metric(Level::L2);
        for (const std::unique_ptr<RteEntry>& r : sys.rte_table.entries) {
            if (r->rte_type != RteType::L1Internal) continue;
            IpReach e;
            e.prefix = r->dest;
            e.metric = static_cast<std::uint32_t>(std::min<std::uint64_t>(r->cost, max_link));
            e.intf_index = r->next_hops.empty() ? kIntfIndexInvalid : r->next_hops.front().intf_index;
            reach_list.push_back(e);
        }
        // External routes keep their redistributed metric, with no clamping (spec 13.4).
        ext_list = sys.ext_routes;
    }

    // The TLVs, in the order the model appends them (spec 9.5).
    lsp.append(TlvType::LspMt, MtInfo{sys.node_ip_support, IpSupport::None});
    lsp.append(TlvType::AreaAddresses, sys.areas);
    if (supports(sys.node_ip_support, IpSupport::Ipv4)) {
        lsp.append(TlvType::IsNeighbors, std::move(nbr_list));
        lsp.append(TlvType::IpIntReachability, std::move(reach_list));
        lsp.append(TlvType::IpIntfAddresses, std::move(addr_list));
        if (level == Level::L2 && !ext_list.empty()) {
            lsp.append(TlvType::IpExtReachability, std::move(ext_list));
        }
    }
    lsp.append(TlvType::TeRid, te_router_id(sys));

    ++sys.counters.lsp_generated;
    const Id id = lsp.lsp_id;
    auto old = lsp_install(sys, level, std::make_unique<Pdu>(std::move(lsp)));
    old.reset();
    Pdu* installed = lsp_lookup(sys, level, id);
    if (installed == nullptr) return false;
    lsp_flag_set_all_in_level(sys, *installed, LspFlag::Srm, level);
    (void)ls_flood(sys, *installed);
    return true;
}

bool ls_psn_lsp_generate(System& sys, IntfFsm& fsm) {
    if (fsm.intf == nullptr) return false;
    if (fsm.state != IntfState::Dis || fsm.intf->type != IntfType::Broadcast) return false;
    const Level level = fsm.isis_level();
    Interface& intf = *fsm.intf;
    const Id lsp_id = Id::lsp_id(sys.system_id, intf.circuit_id(), 0);
    if (Id::compare_with_length(sys.system_id, fsm.dis_sysid) != 0) {
        // Unreachable in practice, because the `DIS` enter executive sets the state first and
        // the DIS system id is ours whenever it does (spec 8.2).
        (void)lsp_remove(sys, level, lsp_id);
        return false;
    }
    LevelControl& lc = sys.control(level);
    Pdu lsp = pdu_create(lsp_of(level), sys.system_id_len, sys.max_area_addrs);
    lsp.lsp_id = lsp_id;
    lsp.sequence_num = lc.next_psn_seq_num++;  // a counter of its own (spec 8.2 fact 5)
    lsp.remaining_life = 0;
    // No default-metric bit, unlike a router's own LSP (spec 8.2 fact 4).
    lsp.lsp_bit_fields = psn_lsp_bits_of_system(sys.system_type);

    IpSupport mt = intf.ip_support;
    std::vector<SystemNeighbor> v4;
    // No `Up` check at all: a neighbour in `Initializing` is already in the pseudonode LSP
    // (spec 8.2 fact 3).
    for (const std::unique_ptr<Neighbor>& n : fsm.neighbors) {
        mt = support_or(mt, n->ip_support);
        if (!supports(n->ip_support, IpSupport::Ipv4)) continue;
        SystemNeighbor e;
        e.nbr_id = Id::nbr_id(n->system_id);
        e.metric = 0;  // every entry's metric is 0: the link cost is charged once (spec 8.2)
        e.nbr_addr = n->address;
        v4.push_back(e);
    }
    if (supports(mt, IpSupport::Ipv4)) {
        SystemNeighbor self;
        self.nbr_id = Id::nbr_id(sys.system_id);
        self.metric = 0;
        self.nbr_addr = intf.ip_address;
        self.intf_index = kIntfIndexInvalid;
        v4.insert(v4.begin(), self);  // the DIS lists itself, at the head (spec 8.2 fact 2)
    }
    lsp.ip_support = mt;
    lsp.append(TlvType::LspMt, MtInfo{mt, IpSupport::None});
    if (supports(mt, IpSupport::Ipv4)) lsp.append(TlvType::IsNeighbors, std::move(v4));

    ++sys.counters.psn_lsp_generated;
    auto old = lsp_install(sys, level, std::make_unique<Pdu>(std::move(lsp)));
    old.reset();
    Pdu* installed = lsp_lookup(sys, level, lsp_id);
    if (installed == nullptr) return false;
    lsp_flag_set_all_in_level(sys, *installed, LspFlag::Srm, level);
    (void)ls_flood(sys, *installed);
    return true;
}

}  // namespace netlab::isis
