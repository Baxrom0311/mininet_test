#include "netlab/isis/system.hpp"

#include <algorithm>
#include <format>

#include "netlab/isis/log.hpp"

namespace netlab::isis {

using namespace netlab::process;
using namespace netlab::process::kp;

// ---- IntfFsm / AreaLspDb / LspDatabase / RteTable members --------------------------------------

Neighbor* IntfFsm::find_neighbor(const Id& system_id) {
    for (const std::unique_ptr<Neighbor>& n : neighbors) {
        // The model searches with a prefix comparison over the neighbour's id length (spec 7.2).
        if (Id::compare(n->system_id, system_id, static_cast<int>(n->system_id.len())) == 0) return n.get();
    }
    return nullptr;
}

const Neighbor* IntfFsm::find_neighbor(const Id& system_id) const {
    for (const std::unique_ptr<Neighbor>& n : neighbors) {
        if (Id::compare(n->system_id, system_id, static_cast<int>(n->system_id.len())) == 0) return n.get();
    }
    return nullptr;
}

std::size_t AreaLspDb::find(const Id& lsp_id) const {
    for (std::size_t i = 0; i < lsps.size(); ++i) {
        if (Id::compare(lsps[i]->lsp_id, lsp_id, kDefaultIdLen) == 0) return i;
    }
    return npos;
}

AreaLspDb* LspDatabase::find(Level level, const std::vector<Id>& areas) const {
    for (const std::unique_ptr<AreaLspDb>& db : dbs) {
        if (db->level != level) continue;
        // Level 2 is one database per system; level 1 is one per area address set, matched by
        // any shared area id (spec 11.1).
        if (level == Level::L2 || area_lists_compare(db->areas, areas)) return db.get();
    }
    return nullptr;
}

AreaLspDb* LspDatabase::get(Level level, const std::vector<Id>& areas) {
    if (AreaLspDb* found = find(level, areas)) return found;
    auto db = std::make_unique<AreaLspDb>();
    db->level = level;
    db->areas = areas;
    dbs.push_back(std::move(db));
    return dbs.back().get();
}

RteEntry* RteTable::find(const netaddr::Ipv4Prefix& p) {
    for (const std::unique_ptr<RteEntry>& e : entries) {
        if (e->dest == p) return e.get();
    }
    return nullptr;
}

const RteEntry* RteTable::find(const netaddr::Ipv4Prefix& p) const {
    for (const std::unique_ptr<RteEntry>& e : entries) {
        if (e->dest == p) return e.get();
    }
    return nullptr;
}

// ---- the LSP database --------------------------------------------------------------------------

AreaLspDb* lsp_dbase_get(System& sys, Level level) { return sys.db.get(level, sys.areas); }
const AreaLspDb* lsp_dbase_find(const System& sys, Level level) { return sys.db.find(level, sys.areas); }

namespace {

// Dropping the cached graphs the moment the database changes is a deliberate difference from
// OPNET's lazy invalidation: the graph's vertex and edge client states point into the stored
// PDUs, so a cached graph must never outlive a PDU it refers to. The result is identical,
// because `area_graph_get` rebuilds whenever the dirty flag is set anyway (spec 14.1).
void invalidate(AreaLspDb& db) {
    for (std::size_t t = 0; t < kNumTopology; ++t) {
        db.dirty[t] = true;
        db.graphs[t].reset();
    }
}

}  // namespace

Pdu* lsp_lookup(System& sys, Level level, const Id& lsp_id) {
    AreaLspDb* db = lsp_dbase_get(sys, level);
    if (db == nullptr) return nullptr;
    const std::size_t i = db->find(lsp_id);
    if (i == AreaLspDb::npos) return nullptr;
    // The model marks the area database dirty on a lookup, not only on a change (spec 11.2).
    for (std::size_t t = 0; t < kNumTopology; ++t) db->dirty[t] = true;
    return db->lsps[i].get();
}

const Pdu* lsp_lookup_const(const System& sys, Level level, const Id& lsp_id) {
    const AreaLspDb* db = lsp_dbase_find(sys, level);
    if (db == nullptr) return nullptr;
    const std::size_t i = db->find(lsp_id);
    return i == AreaLspDb::npos ? nullptr : db->lsps[i].get();
}

std::unique_ptr<Pdu> lsp_remove(System& sys, Level level, const Id& lsp_id) {
    AreaLspDb* db = lsp_dbase_get(sys, level);
    if (db == nullptr) return nullptr;
    const std::size_t i = db->find(lsp_id);
    if (i == AreaLspDb::npos) return nullptr;
    std::unique_ptr<Pdu> out = std::move(db->lsps[i]);
    db->lsps.erase(db->lsps.begin() + static_cast<std::ptrdiff_t>(i));
    invalidate(*db);
    return out;
}

std::unique_ptr<Pdu> lsp_install(System& sys, Level level, std::unique_ptr<Pdu> lsp) {
    AreaLspDb* db = lsp_dbase_get(sys, level);
    if (db == nullptr || lsp == nullptr) return nullptr;
    std::unique_ptr<Pdu> old = lsp_remove(sys, level, lsp->lsp_id);
    lsp->flags_resize(sys.num_interfaces());
    // Insert in (id length, id) order, which is what makes the CSNP range and the merge walk of
    // spec 12.4 well defined.
    const Id id = lsp->lsp_id;
    auto pos = std::lower_bound(db->lsps.begin(), db->lsps.end(), id,
                                [](const std::unique_ptr<Pdu>& a, const Id& b) {
                                    return Id::compare_with_length(a->lsp_id, b) < 0;
                                });
    const SimTime now = op_sim_time().value_or(SimTime{});
    const IpSupport support = lsp->ip_support;
    const std::uint32_t seq = lsp->sequence_num;
    db->lsps.insert(pos, std::move(lsp));
    invalidate(*db);
    // `last_update_time` advances only for the topologies the LSP's own support covers, so
    // installing a header-only placeholder (whose support is None) advances nothing (spec 14.1).
    for (std::size_t t = 0; t < kNumTopology; ++t) {
        if (supports(support, support_of(static_cast<Topology>(t)))) db->last_update[t] = now;
    }
    // Spec 18.2 trigger 2: "something disturbed the database", with no time of its own.
    if (seq > 0) sys.stats.convergence_trigger(std::nullopt);
    return old;
}

std::vector<Pdu*> area_lsp_all(System& sys, Level level) {
    std::vector<Pdu*> out;
    AreaLspDb* db = lsp_dbase_get(sys, level);
    if (db == nullptr) return out;
    out.reserve(db->lsps.size());
    for (const std::unique_ptr<Pdu>& p : db->lsps) out.push_back(p.get());
    return out;
}

std::size_t lsp_count(const System& sys, Level level) {
    const AreaLspDb* db = lsp_dbase_find(sys, level);
    return db == nullptr ? 0 : db->lsps.size();
}

// ---- the IS-IS route table ---------------------------------------------------------------------

namespace {

// The table is sorted in DESCENDING prefix order, because the model's comparator swaps its
// arguments (spec 14.4).
bool prefix_greater(const netaddr::Ipv4Prefix& a, const netaddr::Ipv4Prefix& b) {
    if (a.network() != b.network()) return a.network().value() > b.network().value();
    return a.length() > b.length();
}

void hops_merge(std::vector<RteNextHop>& into, const std::vector<RteNextHop>& add) {
    for (const RteNextHop& h : add) {
        if (std::find(into.begin(), into.end(), h) == into.end()) into.push_back(h);
    }
}

bool belongs_to(RteType t, Level level) {
    if (level == Level::L1) return t == RteType::L1Internal;
    return t == RteType::L2Internal || t == RteType::External;
}

}  // namespace

bool route_install(System& sys, RteType type, const netaddr::Ipv4Prefix& dest, std::uint64_t cost,
                   const std::vector<RteNextHop>& next_hops, SimTime now) {
    RteTable& table = sys.rte_table;
    bool existed_before = false;
    std::uint64_t cost_before = 0;
    RteType type_before = type;
    std::vector<RteNextHop> hops_before;

    for (std::size_t i = 0; i < table.entries.size(); ++i) {
        RteEntry& found = *table.entries[i];
        if (found.dest != dest) continue;
        // A numerically smaller route type is better and simply wins (spec 14.4).
        if (static_cast<std::uint8_t>(found.rte_type) < static_cast<std::uint8_t>(type)) {
            found.last_update_time = now;
            return false;
        }
        if (found.last_update_time == now) {
            // Both computed in this same run: compare type, then cost.
            const bool new_wins = static_cast<std::uint8_t>(found.rte_type) > static_cast<std::uint8_t>(type) ||
                                  (found.rte_type == type && found.cost > cost);
            if (found.rte_type == type && found.cost == cost) {
                hops_merge(found.next_hops, next_hops);
                return true;
            }
            if (!new_wins) return false;
            // The new route replaces it and inherits what the previous run's entry recorded.
            existed_before = found.existed_before;
            cost_before = found.cost_before;
            type_before = found.type_before;
            hops_before = found.hops_before;
        } else {
            // The first time this prefix is touched in this run: remember the previous run's
            // contents so that the IP update can tell an add from a change.
            existed_before = true;
            cost_before = found.cost;
            type_before = found.rte_type;
            hops_before = found.next_hops;
        }
        table.entries.erase(table.entries.begin() + static_cast<std::ptrdiff_t>(i));
        break;
    }

    auto entry = std::make_unique<RteEntry>();
    entry->dest = dest;
    entry->cost = cost;
    entry->rte_type = type;
    entry->last_update_time = now;
    entry->next_hops = next_hops;
    entry->existed_before = existed_before;
    entry->cost_before = cost_before;
    entry->type_before = type_before;
    entry->hops_before = std::move(hops_before);
    auto pos = std::lower_bound(table.entries.begin(), table.entries.end(), dest,
                                [](const std::unique_ptr<RteEntry>& a, const netaddr::Ipv4Prefix& b) {
                                    return prefix_greater(a->dest, b);
                                });
    table.entries.insert(pos, std::move(entry));
    return true;
}

std::size_t route_table_prune(System& sys, Level level, SimTime now) {
    RteTable& table = sys.rte_table;
    std::size_t removed = 0;
    for (std::size_t i = table.entries.size(); i-- > 0;) {
        const RteEntry& e = *table.entries[i];
        if (!belongs_to(e.rte_type, level)) continue;
        if (e.last_update_time == now) continue;
        table.entries.erase(table.entries.begin() + static_cast<std::ptrdiff_t>(i));
        ++removed;
    }
    return removed;
}

std::int64_t admin_weight_for(const System& sys, const netaddr::Ipv4Prefix& dest) {
    for (const ProcessConfig::PrefixWeight& w : sys.cfg.process.prefix_weights) {
        const auto addr = netaddr::Ipv4Address::parse(w.address);
        const auto wild = netaddr::Ipv4Address::parse(w.wildcard);
        if (!addr) continue;
        const std::uint32_t mask = wild ? ~wild->value() : 0xFFFFFFFFu;
        if ((dest.network().value() & mask) == (addr->value() & mask)) return w.admin_weight;
    }
    return sys.rte_table.admin_weight;
}

PushCounts routes_push_to_ip(System& sys) {
    PushCounts counts;
    if (!sys.ip.attached()) return counts;
    // Everything IS-IS currently has in the IP table, so that a prefix that disappeared from the
    // IS-IS table can be withdrawn.
    std::vector<netaddr::Ipv4Prefix> still_present;
    still_present.reserve(sys.rte_table.entries.size());
    for (const std::unique_ptr<RteEntry>& e : sys.rte_table.entries) {
        still_present.push_back(e->dest);
        const bool changed = !e->existed_before || e->cost_before != e->cost || e->type_before != e->rte_type ||
                             e->hops_before != e->next_hops;
        if (!changed) continue;
        if (e->existed_before) {
            // A cost or next-hop change is pushed as a withdrawal and a fresh installation, so
            // that a next hop that disappeared cannot survive in the FIB. Spec 23.1 records that
            // OPNET's own choice here is unverified.
            (void)sys.ip.withdraw(e->dest, ip::RouteProto::Isis, 0);
            ++counts.changed;
        } else {
            ++counts.added;
        }
        for (const RteNextHop& h : e->next_hops) {
            ip::RouteSpec spec;
            spec.prefix = e->dest;
            spec.next_hop = h.address;
            spec.out_iface = h.intf_index;
            spec.metric = static_cast<double>(e->cost);
            spec.proto = ip::RouteProto::Isis;
            spec.source_id = 0;
            spec.admin_distance = static_cast<std::uint32_t>(admin_weight_for(sys, e->dest));
            spec.indirect_next_hop = false;
            (void)sys.ip.install(spec);
        }
        // The entry has now been pushed: its "before" image becomes its current contents.
        e->existed_before = true;
        e->cost_before = e->cost;
        e->type_before = e->rte_type;
        e->hops_before = e->next_hops;
    }
    for (const netaddr::Ipv4Prefix& p : sys.pushed_prefixes) {
        if (std::find(still_present.begin(), still_present.end(), p) != still_present.end()) continue;
        (void)sys.ip.withdraw(p, ip::RouteProto::Isis, 0);
        ++counts.deleted;
    }
    sys.pushed_prefixes = std::move(still_present);
    return counts;
}

std::size_t routes_delete_from_ip(System& sys) {
    if (!sys.ip.attached()) return 0;
    std::size_t n = 0;
    for (const netaddr::Ipv4Prefix& p : sys.pushed_prefixes) {
        (void)sys.ip.withdraw(p, ip::RouteProto::Isis, 0);
        ++n;
    }
    sys.pushed_prefixes.clear();
    for (const std::unique_ptr<RteEntry>& e : sys.rte_table.entries) {
        e->existed_before = false;
        e->hops_before.clear();
    }
    return n;
}

// ---- interfaces and neighbours -----------------------------------------------------------------

IntfFsm* interface_fsm_create(System& sys, Interface& intf, IntfLevel level) {
    const std::size_t k = index_of(level);
    if (intf.fsm[k] != nullptr) return intf.fsm[k].get();
    auto fsm = std::make_unique<IntfFsm>();
    fsm->level = level;
    fsm->intf = &intf;
    fsm->system = &sys;
    const IfaceLevelConfig* cfg = nullptr;
    for (const IfaceInfoConfig& row : sys.cfg.interfaces) {
        if (row.name == intf.name) {
            cfg = &row.levels[k];
            break;
        }
    }
    if (cfg != nullptr) {
        fsm->priority = cfg->priority;
        fsm->hello_multiplier = cfg->hello_multiplier == 0 ? 1 : cfg->hello_multiplier;
        fsm->lan_iih_interval = cfg->hello_interval;
        fsm->lan_iih_send_interval = cfg->hello_interval;
        fsm->lan_dis_iih_interval = cfg->hello_interval / static_cast<double>(fsm->hello_multiplier);
        fsm->wait_interval = cfg->hello_interval * kWaitMultiplier;
        fsm->csnp_interval = cfg->csnp_interval;
        // The configured metric, clamped to this level's link limit and logged when it is too
        // large (spec 14.3). The model's level-2 call site passes level 1's values to the
        // logger; our message names the real level, which is a cosmetic correction.
        const Level l = level_of(level);
        const std::uint32_t max = sys.max_link_metric(l);
        if (cfg->metric > max) {
            isisnl_intf_metric_too_large(sys.log, sys.node_name, intf.name, l, cfg->metric, max);
            fsm->metric = max;
        } else {
            fsm->metric = cfg->metric;
        }
    }
    fsm->dis_sysid = Id{};  // the placeholder of spec 5.1 is installed by the FSM's own init
    intf.fsm[k] = std::move(fsm);
    IntfFsm* out = intf.fsm[k].get();
    auto h = op_pro_create(name::kIntfModel, &sys);
    if (h) {
        out->proc = *h;
        InvokeInfo info{code::kInit, out};
        (void)op_pro_invoke(*h, &info);
    }
    return out;
}

Neighbor* neighbor_create(IntfFsm& fsm, const Id& system_id) {
    auto nbr = std::make_unique<Neighbor>();
    nbr->system_id = system_id;
    // `isis_neighbor_create` pre-sets the state, which is why the child's first state change
    // notifies nobody (spec 6.8).
    nbr->state = NbrState::Initializing;
    nbr->prev_state = NbrState::Initializing;
    nbr->priority = 0;
    nbr->ip_support = IpSupport::None;
    nbr->fsm = &fsm;
    // The head of the list, as the model does (spec 7.1, 7.2).
    fsm.neighbors.insert(fsm.neighbors.begin(), std::move(nbr));
    Neighbor* out = fsm.neighbors.front().get();
    auto h = op_pro_create(name::kNbrModel, fsm.system);
    if (h) {
        out->proc = *h;
        InvokeInfo info{code::kInit, out};
        (void)op_pro_invoke(*h, &info);
    }
    return out;
}

void neighbor_destroy(IntfFsm& fsm, Neighbor* nbr) {
    if (nbr == nullptr) return;
    if (op_ev_valid(nbr->hold_timer) && op_ev_pending(nbr->hold_timer).value_or(false)) {
        (void)op_ev_cancel(nbr->hold_timer);
    }
    if (nbr->proc.valid()) {
        InvokeInfo info{code::kKillNbr, nbr};
        (void)op_pro_invoke(nbr->proc, &info);
    }
    for (std::size_t i = 0; i < fsm.neighbors.size(); ++i) {
        if (fsm.neighbors[i].get() != nbr) continue;
        if (fsm.dis_nbr == nbr) fsm.dis_nbr = nullptr;
        fsm.neighbors.erase(fsm.neighbors.begin() + static_cast<std::ptrdiff_t>(i));
        break;
    }
}

void interface_seek_and_destroy_neighbor(IntfFsm& fsm, Neighbor* nbr) { neighbor_destroy(fsm, nbr); }

void hold_timer_reset(Neighbor& nbr, std::uint32_t holding_time) {
    if (op_ev_valid(nbr.hold_timer) && op_ev_pending(nbr.hold_timer).value_or(false)) {
        (void)op_ev_cancel(nbr.hold_timer);
    }
    nbr.hold_timer = Evhandle{};
    if (nbr.fsm == nullptr || nbr.fsm->system == nullptr) return;
    // The same simulation-efficiency test as the hello timers, spelled out inline in the model.
    if (!sim_efficiency_check(*nbr.fsm->system, static_cast<double>(holding_time))) return;
    const SimTime at = op_sim_time().value_or(SimTime{}) + SimTime::from_seconds(static_cast<double>(holding_time));
    auto ev = op_intrpt_schedule_call(at, 0, [](void* arg) { hold_timer_expired(arg); }, &nbr);
    if (ev) nbr.hold_timer = *ev;
}

void hold_timer_expired(void* arg) {
    auto* nbr = static_cast<Neighbor*>(arg);
    if (nbr == nullptr || nbr->fsm == nullptr) return;
    interface_seek_and_destroy_neighbor(*nbr->fsm, nbr);
}

bool sim_efficiency_check(const System& sys, double interval) {
    if (!sys.sim.sim_efficiency) return true;
    const double now = op_sim_time_sec().value_or(0.0);
    return now + interval < sys.sim.stop_time;
}

Interface* intf_from_index(System& sys, std::int32_t index) { return sys.interface(index); }

void system_shutdown(System& sys) {
    for (const std::unique_ptr<Interface>& intf : sys.intf_table) {
        if (intf == nullptr) continue;
        for (std::size_t k = 0; k < kIntfLevelMax; ++k) {
            IntfFsm* fsm = intf->fsm[k].get();
            if (fsm == nullptr) continue;
            while (!fsm->neighbors.empty()) neighbor_destroy(*fsm, fsm->neighbors.front().get());
        }
    }
}

}  // namespace netlab::isis
