#include "netlab/mpls/exp_phb.hpp"

namespace netlab::mpls {

std::int32_t std_phb_from_exp_table_get(std::int32_t exp) {
    if (exp < 0) exp = 0;
    return phb_from_psc_and_drop_class(exp & 0x7, 0);
}

std::int32_t std_drop_class_from_exp_table_get(std::int32_t exp) {
    (void)exp;
    return 0;
}

std::int32_t std_exp_from_phb_get(std::int32_t phb) { return phb_to_psc_convert(phb) & 0x7; }

ExpPhbMap::ExpPhbMap(std::vector<PhbToExp> rows) : rows_(std::move(rows)) {
    for (const PhbToExp& r : rows_) {
        by_phb_.emplace(r.phb, r.exp);
        by_exp_.emplace(r.exp, r.phb);
    }
}

std::int32_t ExpPhbMap::exp_from_phb(std::int32_t phb) const {
    if (rows_.empty()) return std_exp_from_phb_get(phb);
    auto it = by_phb_.find(phb);
    if (it != by_phb_.end()) return it->second;
    // A configured map that does not mention this PHB answers EXP 0; it does not fall back on
    // the standard projection, or the next hop would recover a class the map never promised.
    return 0;
}

std::int32_t ExpPhbMap::phb_from_exp(std::int32_t exp) const {
    // Valid EXP values are 0..7; anything outside the three-bit range is AF11, decided before
    // the map is consulted at all.
    if (exp > 7) return kPhbAf11;
    if (rows_.empty()) return std_phb_from_exp_table_get(exp);
    auto it = by_exp_.find(exp);
    if (it != by_exp_.end()) return it->second;
    return 0;
}

}  // namespace netlab::mpls
