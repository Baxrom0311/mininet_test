// The data model's accessors, the configuration seam, the DR/BDR election, the two state-change
// functions and the adjacency helpers (spec-ospf.md sections 1, 5.9 - 5.12, 6.3, 6.10 - 6.15).
#include "netlab/ospf/model.hpp"

#include <algorithm>
#include <map>
#include <mutex>
#include <utility>

#include "netlab/ospf/processes.hpp"

namespace netlab::ospf {

using namespace netlab::process;
using namespace netlab::process::kp;

// ---- the configuration seam -------------------------------------------------------------------
namespace {

std::mutex& setup_mutex() {
    static std::mutex m;
    return m;
}
std::map<ObjId, OspfSetup>& setups() {
    static std::map<ObjId, OspfSetup> m;
    return m;
}

}  // namespace

void set_ospf_setup(ObjId module, OspfSetup setup) {
    const std::lock_guard<std::mutex> lock(setup_mutex());
    setups()[module] = std::move(setup);
}

void clear_ospf_setups() {
    const std::lock_guard<std::mutex> lock(setup_mutex());
    setups().clear();
}

std::optional<OspfSetup> ospf_setup_of(ObjId module) {
    // The copy is made while the mutex is held. Returning a pointer into the process-wide map
    // instead would hand the caller an element it then reads unlocked -- and the caller reads it
    // inside `init_enter`, i.e. on a BeginSim interrupt, which in a partitioned run executes on
    // several worker threads at once. A concurrent `set_ospf_setup` or `clear_ospf_setups`
    // (`testing::Topology` calls the latter in both its constructor and its destructor) would be
    // a torn read or a use-after-free.
    const std::lock_guard<std::mutex> lock(setup_mutex());
    const auto it = setups().find(module);
    if (it == setups().end()) return std::nullopt;
    return it->second;
}

OspfModuleData* module_data_of(ObjId module) {
    ProcessorModule* m = op_kp_module();
    ProcessorModule* target = nullptr;
    if (m != nullptr && m->objid() == module) {
        target = m;
    } else if (m != nullptr) {
        auto r = op_kp_module_of(module);
        if (r) target = *r;
    }
    if (target == nullptr) return nullptr;
    return static_cast<OspfModuleData*>(target->modmem());
}

bool efficiency_blocks(const OspfModuleData& md, double at_seconds) {
    return md.sim_efficiency && at_seconds >= md.stop_time;
}

// ---- trace / warning --------------------------------------------------------------------------
bool ospf_tracing(const OspfModuleData& md, std::string_view tag) { return md.journal.trace_active(tag); }

void ospf_trace(OspfModuleData& md, std::string_view tag, std::string text) {
    (void)md.journal.trace(op_sim_time().value_or(SimTime{}), tag, std::move(text));
}

void ospf_warn(OspfModuleData& md, std::string_view name, std::string text) {
    (void)md.journal.log(op_sim_time().value_or(SimTime{}), LogSub::ProtocolWarning, name, std::move(text));
}

void ospf_config_warn(OspfModuleData& md, std::string_view name, std::string text) {
    (void)md.journal.log(op_sim_time().value_or(SimTime{}), LogSub::ModelConfigurationWarning, name,
                         std::move(text));
}

// ---- accessors --------------------------------------------------------------------------------
OspfNeighbor* OspfInterface::find_neighbor_by_address(Ipv4Address a) const {
    for (const auto& n : neighbors) {
        if (n->ip_address == a) return n.get();
    }
    return nullptr;
}

OspfNeighbor* OspfInterface::find_neighbor_by_router_id(Ipv4Address id) const {
    for (const auto& n : neighbors) {
        if (n->nbr_id == id) return n.get();
    }
    return nullptr;
}

OspfNeighbor* OspfInterface::find_neighbor_by_dr_address(Ipv4Address a) const {
    // Spec 6.17: a v2 Hello carries the DR/BDR as interface addresses, which are mapped back to
    // router ids by searching this interface's neighbour list.
    for (const auto& n : neighbors) {
        if (n->ip_address == a) return n.get();
    }
    return nullptr;
}

std::size_t OspfInterface::count_state(NeighborState s) const {
    return static_cast<std::size_t>(
        std::count_if(neighbors.begin(), neighbors.end(), [s](const auto& n) { return n->state == s; }));
}

std::size_t OspfInterface::count_at_least(NeighborState s) const {
    return static_cast<std::size_t>(
        std::count_if(neighbors.begin(), neighbors.end(), [s](const auto& n) { return n->state >= s; }));
}

void LsaIndex::rebuild(const std::vector<LsaRef>& list) {
    pos_.clear();
    indexed_ = 0;
    sync(list);
}

void LsaIndex::sync(const std::vector<LsaRef>& list) {
    if (indexed_ > list.size()) {
        // The list shrank, so every position past the erase moved: start again.
        rebuild(list);
        return;
    }
    for (std::size_t i = indexed_; i < list.size(); ++i) {
        if (list[i]) pos_[key_of(list[i]->header)] = i;
    }
    indexed_ = list.size();
}

LsaRef LsaIndex::find(const std::vector<LsaRef>& list, const Key& k) {
    sync(list);
    auto it = pos_.find(k);
    if (it != pos_.end() && it->second < list.size()) {
        const LsaRef& candidate = list[it->second];
        if (candidate && key_of(candidate->header) == k) return candidate;
    }
    if (it == pos_.end() && pos_.size() >= list.size()) return nullptr;
    // Either the position was stale (an erase and an append cancelled out in the size) or the
    // index has fewer keys than the list has elements, which only a replace-with-a-new-key or a
    // forgotten mutation can cause. Rebuild once and answer from the list itself.
    rebuild(list);
    it = pos_.find(k);
    if (it == pos_.end() || it->second >= list.size()) return nullptr;
    const LsaRef& again = list[it->second];
    if (again && key_of(again->header) == k) return again;
    return nullptr;
}

LsaIndex* OspfArea::index_for(LsaType t) {
    switch (t) {
        case LsaType::RouterLinks: return &router_lsa_index;
        case LsaType::NetworkLinks: return &network_lsa_index;
        case LsaType::NetworkSummaryLinks: return &summary_lsa_index;
        case LsaType::AsbrSummaryLinks: return &asbr_summary_lsa_index;
        case LsaType::AsExternalLinks: return router != nullptr ? &router->as_external_lsa_index : nullptr;
    }
    return nullptr;
}

std::vector<LsaRef>* OspfArea::list_for(LsaType t) {
    switch (t) {
        case LsaType::RouterLinks: return &router_lsas;
        case LsaType::NetworkLinks: return &network_lsas;
        case LsaType::NetworkSummaryLinks: return &summary_lsas;
        case LsaType::AsbrSummaryLinks: return &asbr_summary_lsas;
        case LsaType::AsExternalLinks: return router != nullptr ? &router->as_external_lsas : nullptr;
    }
    return nullptr;
}

const std::vector<LsaRef>* OspfArea::list_for(LsaType t) const {
    return const_cast<OspfArea*>(this)->list_for(t);
}

const RteEntry* OspfRteTable::find(const netaddr::Ipv4Prefix& p, RouteDestType t) const {
    for (const RteEntry& e : current) {
        if (e.dest_prefix == p && (e.route_dest_type == t || e.additional_route_dest_type == t)) return &e;
    }
    return nullptr;
}

RteEntry* OspfRteTable::find_mut(const netaddr::Ipv4Prefix& p, RouteDestType t) {
    for (RteEntry& e : current) {
        if (e.dest_prefix == p && (e.route_dest_type == t || e.additional_route_dest_type == t)) return &e;
    }
    return nullptr;
}

const RteEntry* OspfRteTable::find_next(const netaddr::Ipv4Prefix& p, RouteDestType t) const {
    for (const RteEntry& e : next) {
        if (e.dest_prefix == p && (e.route_dest_type == t || e.additional_route_dest_type == t)) return &e;
    }
    return nullptr;
}

RteEntry* OspfRteTable::find_next_mut(const netaddr::Ipv4Prefix& p, RouteDestType t) {
    for (RteEntry& e : next) {
        if (e.dest_prefix == p && (e.route_dest_type == t || e.additional_route_dest_type == t)) return &e;
    }
    return nullptr;
}

std::int64_t OspfRteTable::admin_for(PathType t) const {
    switch (t) {
        case PathType::IntraArea: return admin_intra_area;
        case PathType::InterArea: return admin_inter_area;
        case PathType::Type1External:
        case PathType::Type2External: return admin_external;
    }
    return admin_intra_area;
}

OspfArea* OspfRouter::find_area(Ipv4Address id) {
    for (const auto& a : areas) {
        if (a->area_id == id) return a.get();
    }
    return nullptr;
}

const OspfArea* OspfRouter::find_area(Ipv4Address id) const { return const_cast<OspfRouter*>(this)->find_area(id); }

OspfArea* OspfRouter::ensure_area(Ipv4Address id, AreaType type, int default_cost) {
    if (OspfArea* a = find_area(id); a != nullptr) return a;
    auto area = std::make_unique<OspfArea>();
    area->router = this;
    area->area_id = id;
    area->area_type = type;
    area->default_cost = default_cost;
    area->area_index = areas.size() < kMaxAreaStat ? areas.size() : kMaxAreaStat - 1;
    OspfArea* raw = area.get();
    areas.push_back(std::move(area));
    if (id == area_id_backbone()) backbone_area = raw;
    return raw;
}

OspfInterface* OspfRouter::find_interface_by_address(Ipv4Address a) {
    for (const auto& i : interfaces) {
        if (i->interface_address == a) return i.get();
    }
    return nullptr;
}

OspfInterface* OspfRouter::find_interface_by_index(std::int32_t iface) {
    for (const auto& i : interfaces) {
        if (i->interface_num == iface) return i.get();
    }
    return nullptr;
}

bool OspfRouter::is_abr() const {
    // Spec 8.7: an area border router is attached to more than one area. Only areas that hold at
    // least one non-loopback interface count, so a loopback-only area does not make an ABR.
    std::size_t with_interfaces = 0;
    for (const auto& a : areas) {
        if (!a->interfaces.empty()) ++with_interfaces;
    }
    return with_interfaces > 1;
}

bool OspfRouter::is_asbr() const {
    if (!static_as_external_lsas.empty()) return true;
    return (options & router_lsa_flag::kAsbr) != 0;
}

std::size_t OspfRouter::neighbors_in_exchange_or_loading() const {
    std::size_t n = 0;
    for (const auto& i : interfaces) {
        for (const auto& nb : i->neighbors) {
            if (nb->state == NeighborState::Exchange || nb->state == NeighborState::Loading) ++n;
        }
    }
    return n;
}

OspfRouter* OspfModuleData::router_of_tag(std::int32_t tag) {
    for (const auto& r : routers) {
        if (r->tag == tag) return r.get();
    }
    return nullptr;
}

OspfRouter* OspfModuleData::router_at(std::size_t index) {
    return index < routers.size() ? routers[index].get() : nullptr;
}

// ---- interface initialisation (spec 5.11, 5.12) -----------------------------------------------
void interface_sv_init(OspfInterface& intf, const ip::Iface& f, double reference_bandwidth) {
    intf.interface_type = intf.cfg.type;
    intf.hello_interval = intf.cfg.hello_interval;
    intf.router_dead_interval = intf.cfg.router_dead_interval;
    intf.transmit_delay = intf.cfg.transmit_delay;
    intf.retransmit_interval = intf.cfg.retransmit_interval;
    intf.router_priority = intf.cfg.router_priority;
    intf.passive_mode = intf.cfg.passive_mode;
    intf.interface_address = f.primary.addr;
    intf.interface_mask = netaddr::Ipv4Address{f.primary.prefix.length() == 0
                                                   ? 0u
                                                   : (0xFFFFFFFFu << (32u - f.primary.prefix.length()))};
    intf.secondary.clear();
    for (const ip::AddressRange& r : f.secondary) intf.secondary.push_back(r.prefix);
    intf.interface_num = f.addr_index;
    intf.mtu = f.mtu;
    intf.intf_unnumbered = f.unnumbered;
    intf.connected = f.status != ip::IfaceStatus::Unconnected;
    intf.oper_state = InterfaceState::Down;
    intf.dr_id = Ipv4Address{};
    intf.backup_dr_id = Ipv4Address{};
    intf.prev_dr_id = Ipv4Address{};
    intf.dr_intf_addr = Ipv4Address{};
    intf.backup_dr_intf_addr = Ipv4Address{};
    intf.dr_intf_id = -1;
    intf.backup_dr_intf_id = -1;
    intf.previous_num_adj_nbr = 0;
    intf.delay_seconds = 1e-4;  // the model's 10 x 10 us default

    // The auto cost of spec 5.11 / 9.10. The IP interface carries its bandwidth in bit/s, where
    // the reference model reads a kbit/s user metric and multiplies by 1000; the quantity is the
    // same (spec correction, sim/docs/ospf.md).
    if (intf.cfg.cost == kCostAutoCalculate) {
        intf.cost = auto_cost(reference_bandwidth, f.link_bandwidth);
    } else {
        intf.cost = intf.cfg.cost;  // never clamped
    }

    // Statically configured neighbours of an NBMA / point-to-multipoint interface (spec 12.4).
    if (intf.interface_type == InterfaceType::NonBroadcast ||
        intf.interface_type == InterfaceType::PtToMultiPt) {
        for (const InterfaceConfig::StaticNeighbor& sn : intf.cfg.neighbors) {
            if (intf.find_neighbor_by_address(sn.address) != nullptr) continue;
            auto nbr = std::make_unique<OspfNeighbor>();
            nbr->interface = &intf;
            nbr->ip_address = sn.address;
            // The reference model reads only `Neighbor Address` from the row and hard-codes the
            // router priority of a static neighbour to 1; `StaticNeighbor::priority` is carried
            // for the attribute tree's sake and is deliberately not read (spec 12.4).
            nbr->priority = 1;
            OspfNeighbor& added = interface_neighbor_add(intf, std::move(nbr));
            // A configured row is a real neighbour process, invoked with `Start` so that it
            // reaches `Attempt` and the polling the NBMA election relies on begins. Without
            // this the row has no process, every invocation is a silent no-op and the whole
            // `Attempt` row of the dispatch table is unreachable from configuration.
            if (!neighbor_process_create(added)) continue;
            neighbor_invoke(added, NeighborEvent::Start);
        }
    }
}

// ---- DR/BDR election (spec 5.9) ---------------------------------------------------------------
namespace {

bool dr_candidate(const OspfNeighbor& n, Ipv4Address exclude, bool want_backup) {
    if (n.state < NeighborState::TwoWay) return false;
    if (n.priority <= 0) return false;
    if (want_backup) {
        if (n.nbr_id == n.dr_id) return false;  // declares itself DR
        if (!exclude.is_unspecified() && n.nbr_id == exclude) return false;
    }
    return true;
}

// True when `a` beats `b` by priority, then by the numerically larger router id.
bool better(int prio_a, Ipv4Address id_a, int prio_b, Ipv4Address id_b) {
    if (prio_a > prio_b) return true;
    if (prio_a < prio_b) return false;
    return id_a.value() > id_b.value();
}

struct Candidate {
    Ipv4Address id{};
    Ipv4Address addr{};
    std::int32_t intf_id = -1;
};

}  // namespace

const OspfNeighbor* interface_dr_choose(const OspfInterface& intf, Ipv4Address exclude, bool want_backup) {
    bool must_declare = !want_backup;  // for the DR we initially require self-declaration
    int best_prio = 0;
    const OspfNeighbor* best = nullptr;
    for (const auto& up : intf.neighbors) {
        const OspfNeighbor& n = *up;
        if (!dr_candidate(n, exclude, want_backup)) continue;
        const bool declared = want_backup ? (n.backup_dr_id == n.nbr_id) : (n.dr_id == n.nbr_id);
        if (declared) {
            if (!must_declare) {
                best_prio = n.priority;
                best = &n;
            }
            must_declare = true;
        } else if (must_declare) {
            continue;
        }
        if (best == nullptr || better(n.priority, n.nbr_id, best_prio, best->nbr_id)) {
            best_prio = n.priority;
            best = &n;
        }
    }
    return best;
}

DrStatus interface_dr_status(const OspfInterface& intf) {
    const Ipv4Address self = intf.router != nullptr ? intf.router->router_id : Ipv4Address{};
    if (intf.dr_id == self && !self.is_unspecified()) return DrStatus::Dr;
    if (intf.backup_dr_id == self && !self.is_unspecified()) return DrStatus::Backup;
    return DrStatus::Other;
}

bool interface_dr_elect(OspfInterface& intf) {
    ++intf.elections;
    const Ipv4Address self_id = intf.router->router_id;
    const int self_prio = intf.router_priority;
    const Candidate self{self_id, intf.interface_address, intf.interface_num};
    const Ipv4Address old_dr = intf.dr_id;
    const Ipv4Address old_backup = intf.backup_dr_id;

    // ---- step 2: the Backup DR
    bool self_declares = (intf.backup_dr_id == self_id) && !self_id.is_unspecified();
    const OspfNeighbor* cand = interface_dr_choose(intf, Ipv4Address{}, true);
    if (cand == nullptr && self_prio == 0) return false;  // the election is abandoned entirely
    Candidate best_backup{};
    if (cand == nullptr) {
        best_backup = self;
    } else {
        const bool cand_declares = (cand->nbr_id == cand->backup_dr_id);
        if (cand_declares == self_declares) {
            best_backup = better(self_prio, self_id, cand->priority, cand->nbr_id)
                              ? self
                              : Candidate{cand->nbr_id, cand->ip_address,
                                          cand->interface != nullptr ? cand->interface->interface_num : -1};
        } else {
            best_backup = (self_declares && self_prio > 0)
                              ? self
                              : Candidate{cand->nbr_id, cand->ip_address,
                                          cand->interface != nullptr ? cand->interface->interface_num : -1};
        }
    }

    // ---- step 3: the DR
    auto choose_dr = [&](const Candidate& backup, Ipv4Address declares_as) {
        const bool declares = (declares_as == self_id) && !self_id.is_unspecified();
        const OspfNeighbor* c = interface_dr_choose(intf, Ipv4Address{}, false);
        if (c == nullptr && !declares) return backup;  // promote the Backup DR
        if (c == nullptr) return self;
        const Candidate cc{c->nbr_id, c->ip_address, c->interface != nullptr ? c->interface->interface_num : -1};
        if (!declares || self_prio < c->priority) return cc;
        return better(self_prio, self_id, c->priority, c->nbr_id) ? self : cc;
    };
    Candidate best_dr = choose_dr(best_backup, intf.dr_id);

    // ---- step 4: one re-run when this router's own role changed
    const bool dr_role_changed = (best_dr.id != old_dr) && (self_id == old_dr || self_id == best_dr.id);
    const bool backup_role_changed =
        (best_backup.id != old_backup) && (self_id == old_backup || self_id == best_backup.id);
    if (dr_role_changed || backup_role_changed) {
        const OspfNeighbor* c = interface_dr_choose(intf, Ipv4Address{}, true);
        if (c != nullptr && best_dr.id == self_id) {
            best_backup = Candidate{c->nbr_id, c->ip_address,
                                    c->interface != nullptr ? c->interface->interface_num : -1};
        } else if (c != nullptr) {
            self_declares = (best_backup.id == self_id) && !self_id.is_unspecified();
            const bool cand_declares = (c->nbr_id == c->backup_dr_id);
            const Candidate cc{c->nbr_id, c->ip_address,
                               c->interface != nullptr ? c->interface->interface_num : -1};
            if (cand_declares == self_declares) {
                best_backup = better(self_prio, self_id, c->priority, c->nbr_id) ? self : cc;
            } else {
                best_backup = (self_declares && self_prio > 0) ? self : cc;
            }
        } else {
            best_backup = self_prio > 0 ? self : Candidate{Ipv4Address{}, Ipv4Address{}, -1};
        }
        best_dr = choose_dr(best_backup, best_dr.id);
    }

    // ---- the tie collapse
    if (best_dr.id == best_backup.id) best_backup = Candidate{Ipv4Address{}, Ipv4Address{}, -1};

    intf.dr_id = best_dr.id;
    intf.dr_intf_addr = best_dr.addr;
    intf.dr_intf_id = best_dr.intf_id;
    intf.backup_dr_id = best_backup.id;
    intf.backup_dr_intf_addr = best_backup.addr;
    intf.backup_dr_intf_id = best_backup.intf_id;

    // ---- steps 6 and 7, one pass over the neighbours
    const bool changed = (best_dr.id != old_dr) || (best_backup.id != old_backup);
    for (const auto& up : intf.neighbors) {
        OspfNeighbor& n = *up;
        if (n.priority == 0 && intf.interface_type == InterfaceType::NonBroadcast) {
            neighbor_invoke(n, NeighborEvent::Start);
        }
        if (n.state >= NeighborState::TwoWay && changed) neighbor_invoke(n, NeighborEvent::AdjOk);
    }
    intf.prev_dr_id = old_dr;
    return true;
}

// ---- adjacency helpers ------------------------------------------------------------------------
bool neighbor_adj_eval(const OspfNeighbor& nbr) {
    const OspfInterface& intf = *nbr.interface;
    switch (intf.interface_type) {
        case InterfaceType::PtToPt:
        case InterfaceType::PtToMultiPt:
        case InterfaceType::VirtualLink: return true;
        case InterfaceType::Manet: return nbr.state == NeighborState::TwoWay;
        default: break;
    }
    const Ipv4Address self = intf.router->router_id;
    if (self == intf.dr_id || self == intf.backup_dr_id) return true;
    if (nbr.nbr_id == intf.dr_id || nbr.nbr_id == intf.backup_dr_id) return true;
    return false;
}

void neighbor_dbase_summary_list(OspfNeighbor& nbr) {
    OspfInterface& intf = *nbr.interface;
    OspfArea* area = intf.parent_area;
    if (area == nullptr) return;
    auto offer = [&nbr](const std::vector<LsaRef>& list) {
        for (const LsaRef& lsa : list) {
            if (!lsa) continue;
            if (lsa->header.age == kMaxAge) {
                neighbor_lsa_rxmt_add(nbr, lsa);
            } else {
                nbr.dbase_sum_list.push_back(lsa->header);
            }
        }
    };
    offer(area->router_lsas);
    offer(area->network_lsas);
    offer(area->summary_lsas);
    offer(area->asbr_summary_lsas);
    // Spec 6.6: the AS-external pass is skipped entirely in a stub or totally stub area.
    if (!area->stubby()) offer(area->router->as_external_lsas);
}

// Spec 6.17: an interface's neighbour list is kept in ascending neighbour-router-id order, not
// in Hello-arrival order. The order is observable -- a Hello lists its neighbour ids in list
// order, and flooding, the LoadDone test and the NBMA successive-unicast loop all walk the list
// -- so appending would make the packets and the intra-timestamp event sequence depend on the
// jitter draws instead of on the ids. Rows whose id is not known yet (a statically configured
// NBMA neighbour, whose id arrives with its first Hello) all compare equal and so keep their
// configured order, which is what the reference model's sorted insert does with them too.
OspfNeighbor& interface_neighbor_add(OspfInterface& intf, std::unique_ptr<OspfNeighbor> nbr) {
    const Ipv4Address id = nbr->nbr_id;
    auto at = std::lower_bound(intf.neighbors.begin(), intf.neighbors.end(), id,
                               [](const std::unique_ptr<OspfNeighbor>& e, Ipv4Address key) {
                                   return e->nbr_id < key;
                               });
    OspfNeighbor* raw = nbr.get();
    intf.neighbors.insert(at, std::move(nbr));
    return *raw;
}

void neighbor_rxmt_list_release(OspfNeighbor& nbr) {
    // Spec 8.11: `rxmt_count` counts the neighbour retransmission lists an LSA sits on, and a
    // MaxAge LSA leaves the database only when that count reaches zero. Every site that empties
    // a retransmission list must therefore give the count back, which is why all four of them
    // go through this one function. The reference model's own list-clear does not decrement
    // (`ospf_neighbor_ls_list_clear`, used by the teardown and by adj_tear alike), so a torn
    // adjacency pins every LSA it was still retransmitting in the database for the rest of the
    // run -- recorded as a deliberate deviation in spec 20.9 and sim/docs/ospf.md.
    for (const LsaRef& l : nbr.ls_transmit_list) {
        if (l && l->rxmt_count > 0) --l->rxmt_count;
    }
    nbr.ls_transmit_list.clear();
}

void neighbor_adj_tear(OspfNeighbor& nbr) {
    neighbor_rxmt_list_release(nbr);
    nbr.dbase_sum_list.clear();
    nbr.ls_request_list.clear();
    nbr.pending_req.clear();
    (void)op_ev_cancel_if_pending(nbr.rxmt_timer);
    nbr.rxmt_timer = Evhandle{};
}

void neighbor_lsa_rxmt_add(OspfNeighbor& nbr, const LsaRef& lsa) {
    if (!lsa) return;
    for (const LsaRef& e : nbr.ls_transmit_list) {
        if (e.get() == lsa.get()) return;
    }
    nbr.ls_transmit_list.push_back(lsa);
    ++lsa->rxmt_count;
}

LsaRef neighbor_lsa_rxmt_find(const OspfNeighbor& nbr, const LsaHeader& h) {
    for (const LsaRef& e : nbr.ls_transmit_list) {
        if (e && e->header.same_lsa(h)) return e;
    }
    return nullptr;
}

bool neighbor_lsa_rxmt_remove(OspfNeighbor& nbr, const LsaHeader& h) {
    for (std::size_t i = 0; i < nbr.ls_transmit_list.size(); ++i) {
        const LsaRef& e = nbr.ls_transmit_list[i];
        if (e && e->header.same_lsa(h)) {
            if (e->rxmt_count > 0) --e->rxmt_count;
            nbr.ls_transmit_list.erase(nbr.ls_transmit_list.begin() + static_cast<std::ptrdiff_t>(i));
            return true;
        }
    }
    return false;
}

// ---- virtual links ----------------------------------------------------------------------------
bool virtual_link_endpoint_check(const OspfArea& area) {
    for (const VirtualLink* vl : area.virtual_links) {
        if (vl == nullptr || !vl->virtual_interface_up || vl->virtual_intf == nullptr) continue;
        if (vl->virtual_intf->neighbors.size() == 1 &&
            vl->virtual_intf->neighbors.front()->state == NeighborState::Full) {
            return true;
        }
    }
    return false;
}

VirtualLink* virtual_link_find(OspfRouter& router, const OspfArea& transit_area, Ipv4Address nbr_router_id) {
    for (const auto& vl : router.vlinks) {
        if (vl->transit_area_id == transit_area.area_id && vl->neighbor_router_id == nbr_router_id) return vl.get();
    }
    return nullptr;
}

}  // namespace netlab::ospf
