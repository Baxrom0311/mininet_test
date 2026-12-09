// Temporary diagnostic driver (not part of the test suite): prints what happens on a LAN.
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
        std::printf("%s: lsps(L1)=%zu psn_seq_next=%u lsp_seq_next=%u\n", name,
                    t.lsp_count(name, Level::L1), sys->control(Level::L1).next_psn_seq_num,
                    sys->control(Level::L1).next_lsp_seq_num);
        for (std::size_t k = 0; k < sys->intf_table.size(); ++k) {
            Interface* intf = sys->interface(static_cast<std::int32_t>(k));
            if (intf == nullptr) continue;
            IntfFsm* f = intf->fsm_of(Level::L1);
            if (f == nullptr) continue;
            std::printf("  if%zu: state=%s nbrs=%zu up=%zu lan_id=%s interval=%.4f\n", k,
                        std::string(to_string(f->state)).c_str(), f->neighbors.size(), f->num_up_neighbors,
                        f->lan_id.dotted().c_str(), f->lan_iih_send_interval);
        }
        const AreaLspDb* db = lsp_dbase_find(*sys, Level::L1);
        if (db == nullptr) continue;
        for (const auto& lsp : db->lsps) {
            std::printf("    lsp %s seq=%u bits=%#x tlvs=%zu len=%zu\n", lsp->lsp_id.dotted().c_str(),
                        lsp->sequence_num, lsp->lsp_bit_fields, lsp->tlvs.size(), lsp->pdu_len);
        }
        for (const auto& e : sys->rte_table.entries) {
            std::printf("    route %s cost=%llu type=%d hops=%zu\n", e->dest.to_string().c_str(),
                        static_cast<unsigned long long>(e->cost), static_cast<int>(e->rte_type),
                        e->next_hops.size());
        }
    }
}

}  // namespace

int main() {
    IsisNet t;
    t.add("A", router("1111.1111.1111", {bcast("10.0.0.1")}));
    t.add("B", router("2222.2222.2222", {bcast("10.0.0.2"), bcast("10.2.0.1")}));
    t.lan({{"A", 0}, {"B", 0}});
    for (const double until : {10.0, 20.0, 25.0, 25.1, 25.6, 30.0, 40.0}) dump(t, {"A", "B"}, until);
    for (const std::string& line : t.net().logs()) std::printf("log: %s\n", line.c_str());
    for (const std::string& e : t.errors()) std::printf("ERR: %s\n", e.c_str());
    return 0;
}
