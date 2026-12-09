// Temporary diagnostic driver (not part of the test suite).
#include <cstdio>

#include "isisnet.hpp"

using namespace netlab::isis;
using namespace netlab::isis::testing;

namespace {

void dump(IsisNet& t, const std::vector<const char*>& names, double until) {
    (void)t.run(sec(until));
    std::printf("--- t = %.3f ---\n", until);
    for (const char* name : names) {
        System* sys = t.system(name);
        if (sys == nullptr) continue;
        std::printf("%s: type=%s areas=%zu spf=%llu gen=%llu\n", name,
                    std::string(to_string(sys->system_type)).c_str(), sys->areas.size(),
                    static_cast<unsigned long long>(sys->counters.spf_runs),
                    static_cast<unsigned long long>(sys->counters.lsp_generated));
        for (std::size_t k = 0; k < sys->intf_table.size(); ++k) {
            Interface* intf = sys->interface(static_cast<std::int32_t>(k));
            if (intf == nullptr) continue;
            for (const Level l : {Level::L1, Level::L2}) {
                IntfFsm* f = intf->fsm_of(l);
                if (f == nullptr) continue;
                std::printf("  if%zu/%s: state=%s nbrs=%zu up=%zu metric=%u\n", k,
                            std::string(to_string(l)).c_str(), std::string(to_string(f->state)).c_str(),
                            f->neighbors.size(), f->num_up_neighbors, f->metric);
            }
        }
        for (const Level l : {Level::L1, Level::L2}) {
            const AreaLspDb* db = lsp_dbase_find(*sys, l);
            if (db == nullptr) continue;
            std::printf("  db %s: %zu lsps last_update=%.3f\n", std::string(to_string(l)).c_str(),
                        db->lsps.size(), secs(db->last_update[0]));
            for (const auto& lsp : db->lsps) {
                std::printf("    lsp %s seq=%u support=%u tlvs=%zu\n", lsp->lsp_id.dotted().c_str(),
                            lsp->sequence_num, static_cast<unsigned>(raw(lsp->ip_support)), lsp->tlvs.size());
                if (const Tlv* n = lsp->find(TlvType::IsNeighbors); n != nullptr && n->neighbors() != nullptr) {
                    for (const SystemNeighbor& e : *n->neighbors()) {
                        std::printf("      nbr %s metric=%u\n", e.nbr_id.dotted().c_str(), e.metric);
                    }
                }
                if (const Tlv* r = lsp->find(TlvType::IpIntReachability); r != nullptr && r->reach() != nullptr) {
                    for (const IpReach& e : *r->reach()) {
                        std::printf("      reach %s metric=%u\n", e.prefix.to_string().c_str(), e.metric);
                    }
                }
            }
        }
        std::printf("  intf_table size=%zu\n", sys->intf_table.size());
        for (std::size_t k = 0; k < sys->intf_table.size(); ++k) {
            std::printf("    slot %zu: %s\n", k,
                        sys->intf_table[k] == nullptr ? "(absent)" : sys->intf_table[k]->name.c_str());
        }
        for (const LogEntry& e : sys->log.entries()) std::printf("  log: %s\n", e.text.c_str());
        for (const auto& e : sys->rte_table.entries) {
            std::printf("    route %s cost=%llu type=%d hops=%zu touched=%.3f\n", e->dest.to_string().c_str(),
                        static_cast<unsigned long long>(e->cost), static_cast<int>(e->rte_type),
                        e->next_hops.size(), secs(e->last_update_time));
        }
    }
}

}  // namespace

int main() {
    IsisNet t;
    t.add("L1", router("1111.1111.1111", {p2p("10.0.0.1", "255.255.255.252", Level::L1L2)}, Level::L1,
                       "49.0001"));
    RouterSpec l12 = router("2222.2222.2222",
                            {p2p("10.0.0.2", "255.255.255.252", Level::L1L2),
                             p2p("10.0.1.1", "255.255.255.252", Level::L1L2)},
                            Level::L1L2, "49.0001");
    l12.extra_nets.push_back("49.0002.2222.2222.2222.00");
    t.add("L12", l12);
    t.add("L2", router("3333.3333.3333",
                       {p2p("10.0.1.2", "255.255.255.252", Level::L1L2), bcast("10.9.0.1")},
                       Level::L2, "49.0002"));
    t.connect("L1", 0, "L12", 0);
    t.connect("L12", 1, "L2", 0);
    for (const double until : {10.2, 11.0, 25.0}) dump(t, {"L12", "L2"}, until);
    for (const std::string& e : t.errors()) std::printf("ERR: %s\n", e.c_str());
    return 0;
}
