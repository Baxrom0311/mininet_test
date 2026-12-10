#pragma once
// The EXP <-> PHB and EXP <-> drop-precedence mappings (spec-mpls.md section 21.2).
//
// On a push or a swap the EXP bits of the new or changed top entry are computed from the
// packet's traffic class; on a labelled arrival the traffic class is computed back from the
// arriving top entry's EXP. Which map is used is decided per hop: the NHLFE's own map if it has
// one, otherwise the node-wide map. This is where E-LSP (class in the EXP bits) and L-LSP (class
// in the label) part company.
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace netlab::mpls {

// A PHB is a scheduling class (PSC) plus a drop class. The model builds and projects them with
// three helpers, so the encoding is ours but the three operations are the model's.
inline constexpr std::int32_t kPhbDropShift = 8;

constexpr std::int32_t phb_from_psc_and_drop_class(std::int32_t psc, std::int32_t drop_class) {
    return (drop_class << kPhbDropShift) | psc;
}
constexpr std::int32_t phb_to_psc_convert(std::int32_t phb) { return phb & 0xFF; }
constexpr std::int32_t phb_to_drop_precedence_convert(std::int32_t phb) { return (phb >> kPhbDropShift) & 0xFF; }

// The standard mappings, which is what both `MPLS_Config` attributes default to. EXP is three
// bits, so the standard table is the identity on the scheduling class with drop precedence 0 --
// the DiffServ convention that EXP carries the PSC of a class selector.
// The PHB a value outside the three-bit EXP range maps onto, which the reference model answers
// before it looks at any map at all (spec 21.2).
inline constexpr std::int32_t kPhbAf11 = 40;

std::int32_t std_phb_from_exp_table_get(std::int32_t exp);
std::int32_t std_drop_class_from_exp_table_get(std::int32_t exp);
std::int32_t std_exp_from_phb_get(std::int32_t phb);

// One row of a configured map (`MplsT_Phb_To_Exp_Info`).
struct PhbToExp {
    std::int32_t phb = 0;
    std::int32_t exp = 0;
};

// A configured map is a list of (phb, exp) pairs. An empty map means "Standard Mappings", so the
// two lookups fall back on the standard tables. A *configured* map that has no row for the value
// asked about answers 0 and never derives one: the reference model scans the eight EXP slots for
// the PHB and returns 0 when none of them holds it (spec 21.2).
class ExpPhbMap {
public:
    ExpPhbMap() = default;
    explicit ExpPhbMap(std::vector<PhbToExp> rows);

    bool standard() const { return rows_.empty(); }
    const std::vector<PhbToExp>& rows() const { return rows_; }

    std::int32_t exp_from_phb(std::int32_t phb) const;
    std::int32_t phb_from_exp(std::int32_t exp) const;

private:
    std::vector<PhbToExp> rows_;
    std::map<std::int32_t, std::int32_t> by_phb_;  // ordered: iteration never reaches a result
    std::map<std::int32_t, std::int32_t> by_exp_;
};

}  // namespace netlab::mpls
