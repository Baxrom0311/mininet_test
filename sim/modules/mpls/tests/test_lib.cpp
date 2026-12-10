// The label information base (spec-mpls.md section 4): allocation, the two selectors, the FTN
// build and the failure/recovery weight flip.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <vector>

#include "netlab/mpls/lib.hpp"
#include "netlab/rng/generator.hpp"

using namespace netlab;
using namespace netlab::mpls;
using Catch::Approx;

namespace {

NhlfeInfo info(std::int32_t index, double weight, std::string lsp = "lsp") {
    NhlfeInfo i;
    i.nhlfe_index = index;
    i.weight = weight;
    i.original_weight = weight;
    i.lsp_name = std::move(lsp);
    return i;
}

std::int32_t add_nhlfe(LabelSpace& ls, std::int32_t out_label, std::string lsp) {
    Nhlfe n;
    n.outgoing_label = out_label;
    n.outgoing_interface = 1;
    n.lsp_name = std::move(lsp);
    return ls.nhlfe_add(std::move(n));
}

}  // namespace

// Acceptance test 1.
TEST_CASE("acceptance 1: the first dynamic label is 16 and they then rise by one") {
    LabelSpace ls;
    CHECK(ls.allocate_new_label() == 16);
    CHECK(ls.allocate_new_label() == 17);
    CHECK(ls.allocate_new_label() == 18);
    CHECK(ls.allocate_new_label() == 19);
}

// Acceptance test 2.
TEST_CASE("acceptance 2: the reserved labels are pre-created") {
    const LabelSpace ls;
    CHECK(ls.ilm_size() == 16);
    CHECK(ls.next_available_max_label() == 16);
    for (std::int32_t l = 0; l <= MPLSC_MAX_RESERVED_LABEL; ++l) {
        REQUIRE(ls.ilm_entry(l) != nullptr);
        CHECK(ls.ilm_entry(l)->label == l);
    }
    CHECK(ls.ilm_entry(16) == nullptr);
}

// Acceptance test 3.
TEST_CASE("acceptance 3: freed labels come back FIFO with a usable binding list") {
    LabelSpace ls;
    REQUIRE(ls.allocate_new_label() == 16);
    REQUIRE(ls.allocate_new_label() == 17);
    REQUIRE(ls.allocate_new_label() == 18);

    const std::int32_t n16 = add_nhlfe(ls, 100, "a");
    ls.bind_nhlfe_to_label(17, info(n16, 0));
    REQUIRE(ls.ilm_entry(17)->nhlfes.size() == 1);

    ls.label_free(17);
    ls.label_free(18);
    CHECK(ls.freed_labels().size() == 2);
    // The free list is appended at the tail and consumed from the head.
    CHECK(ls.allocate_new_label() == 17);
    CHECK(ls.allocate_new_label() == 18);
    CHECK(ls.allocate_new_label() == 19);

    // The reused label's binding list is usable again, which is where the reference
    // implementation leaves a null list behind (spec 4.2).
    REQUIRE(ls.ilm_entry(17) != nullptr);
    CHECK(ls.ilm_entry(17)->nhlfes.empty());
    ls.bind_nhlfe_to_label(17, info(n16, 0));
    CHECK(ls.ilm_entry(17)->nhlfes.size() == 1);
}

TEST_CASE("a static label pads the ILM and advances the next-available counter per call") {
    LabelSpace ls;
    ls.allocate_static_label(100);
    CHECK(ls.ilm_size() == 101);
    REQUIRE(ls.ilm_entry(100) != nullptr);
    CHECK(ls.ilm_entry(50) == nullptr);  // padded with absent entries
    // Every call advances the counter, so the first dynamic label is not max(static) + 1.
    CHECK(ls.next_available_max_label() == 17);
    CHECK(ls.allocate_new_label() == 17);
}

// Acceptance test 14.
TEST_CASE("acceptance 14: simple selection takes the tail of the list") {
    std::vector<NhlfeInfo> list{info(0, 0), info(1, 0), info(2, 0)};
    for (int i = 0; i < 5; ++i) CHECK(LabelSpace::simple_selection_function(list) == 2);
    CHECK(LabelSpace::simple_selection_function({}) == NHLFE_INDEX_NOT_SET);
}

TEST_CASE("the ILM lookup uses the simple selector, the FTN lookup the weighted one") {
    LabelSpace ls;
    const std::int32_t a = add_nhlfe(ls, 20, "a");
    const std::int32_t b = add_nhlfe(ls, 21, "b");
    ls.bind_nhlfe_to_label(16, info(a, 0.5, "a"));
    ls.bind_nhlfe_to_label(16, info(b, 0.5, "b"));
    // A transit LSR always takes the tail: no draw, no load balancing.
    for (int i = 0; i < 4; ++i) CHECK(ls.nhlfe_from_label_find(16).nhlfe_index == b);

    ls.bind_nhlfe_to_fec("fec", info(a, 0.5, "a"));
    ls.bind_nhlfe_to_fec("fec", info(b, 0.5, "b"));
    CHECK(ls.nhlfe_from_fec_find("fec", [] { return 0.1; }).nhlfe_index == a);
    CHECK(ls.nhlfe_from_fec_find("fec", [] { return 0.9; }).nhlfe_index == b);
    CHECK_FALSE(ls.nhlfe_from_fec_find("other", [] { return 0.1; }).found());
}

// Acceptance test 13.
TEST_CASE("acceptance 13: weighted selection is a probability split, and a failure falls to the backup") {
    LabelSpace ls;
    const std::int32_t p1 = add_nhlfe(ls, 20, "p1");
    const std::int32_t p2 = add_nhlfe(ls, 21, "p2");
    const std::int32_t p3 = add_nhlfe(ls, 22, "p3");
    const std::int32_t bk = add_nhlfe(ls, 23, "bk");
    ls.bind_nhlfe_to_fec("f", info(p1, 0.5, "p1"));
    ls.bind_nhlfe_to_fec("f", info(p2, 0.3, "p2"));
    ls.bind_nhlfe_to_fec("f", info(p3, 0.2, "p3"));
    ls.bind_nhlfe_to_fec("f", info(bk, Backup_LSP_Weight, "bk"));

    rng::Rng r(12345, 1, 0);
    auto uniform = [&r] { return r.uniform01(); };
    constexpr int kN = 100000;
    std::vector<int> hits(4, 0);
    for (int i = 0; i < kN; ++i) {
        const std::int32_t idx = ls.nhlfe_from_fec_find("f", uniform).nhlfe_index;
        REQUIRE(idx >= 0);
        ++hits[static_cast<std::size_t>(idx)];
    }
    CHECK(hits[static_cast<std::size_t>(bk)] == 0);  // a backup never takes traffic while a primary lives
    CHECK(hits[static_cast<std::size_t>(p1)] > 49000);
    CHECK(hits[static_cast<std::size_t>(p1)] < 51000);
    CHECK(hits[static_cast<std::size_t>(p2)] > 29000);
    CHECK(hits[static_cast<std::size_t>(p2)] < 31000);
    CHECK(hits[static_cast<std::size_t>(p3)] > 19000);
    CHECK(hits[static_cast<std::size_t>(p3)] < 21000);

    // The first primary fails, through the path a failure notification really takes. The
    // surviving primaries are RENORMALISED over what is left of the split -- 0.3 and 0.2 become
    // 0.6 and 0.4 -- so the whole of the failed LSP's share goes to them and the backup still
    // takes nothing: a backup is reached only when no primary is left (spec 4.3, 22.4).
    lsp_weight_set(ls, "p1", MPLSC_LSP_FAILURE);
    const LabelInfo* e = ls.ftn_entry("f");
    REQUIRE(e != nullptr);
    CHECK(e->nhlfes[0].weight == Failed_LSP_Weight);
    CHECK(e->nhlfes[1].weight == Approx(0.6));
    CHECK(e->nhlfes[2].weight == Approx(0.4));
    CHECK(e->nhlfes[3].weight == Backup_LSP_Weight);
    std::vector<int> hits2(4, 0);
    for (int i = 0; i < kN; ++i) {
        const std::int32_t idx = ls.nhlfe_from_fec_find("f", uniform).nhlfe_index;
        REQUIRE(idx >= 0);
        ++hits2[static_cast<std::size_t>(idx)];
    }
    CHECK(hits2[static_cast<std::size_t>(p1)] == 0);
    CHECK(hits2[static_cast<std::size_t>(bk)] == 0);
    CHECK(hits2[static_cast<std::size_t>(p2)] > 59000);
    CHECK(hits2[static_cast<std::size_t>(p2)] < 61000);
    CHECK(hits2[static_cast<std::size_t>(p3)] > 39000);
    CHECK(hits2[static_cast<std::size_t>(p3)] < 41000);
}

TEST_CASE("a bind renormalises the entry's configured weights into a probability split") {
    // Two primaries each configured with weight 1.0 are a RATIO, so each gets half the traffic;
    // without the renormalisation the first entry whose running total reached the draw took
    // everything (spec 4.3).
    LabelSpace ls;
    const std::int32_t a = add_nhlfe(ls, 20, "a");
    const std::int32_t b2 = add_nhlfe(ls, 21, "b");
    ls.bind_nhlfe_to_fec("f", info(a, 1.0, "a"));
    CHECK(ls.ftn_entry("f")->nhlfes[0].weight == Approx(1.0));
    ls.bind_nhlfe_to_fec("f", info(b2, 1.0, "b"));
    const LabelInfo* e = ls.ftn_entry("f");
    REQUIRE(e != nullptr);
    CHECK(e->nhlfes[0].weight == Approx(0.5));
    CHECK(e->nhlfes[1].weight == Approx(0.5));
    // The configured weight is kept, so a recovery can restore it.
    CHECK(e->nhlfes[0].original_weight == Approx(1.0));
    CHECK(ls.nhlfe_from_fec_find("f", [] { return 0.25; }).nhlfe_index == a);
    CHECK(ls.nhlfe_from_fec_find("f", [] { return 0.75; }).nhlfe_index == b2);

    // The same on an ILM entry, and a backup is left out of the divisor.
    ls.bind_nhlfe_to_label(16, info(a, 1.0, "a"));
    ls.bind_nhlfe_to_label(16, info(b2, Backup_LSP_Weight, "b"));
    const LabelInfo* ilm = ls.ilm_entry(16);
    REQUIRE(ilm != nullptr);
    CHECK(ilm->nhlfes[0].weight == Approx(1.0));
    CHECK(ilm->nhlfes[1].weight == Backup_LSP_Weight);
}

TEST_CASE("a weighted list of only failed LSPs and no backup selects nothing") {
    std::vector<NhlfeInfo> list{info(0, Failed_LSP_Weight), info(1, Failed_LSP_Weight)};
    CHECK(LabelSpace::weighted_selection_function(list, [] { return 0.5; }) == NHLFE_INDEX_NOT_SET);
}

TEST_CASE("ftn_build installs one mapping per bound interface, keyed by the interface's own FEC name") {
    // The label SPACE depends on the allocation mode, but the FEC NAME always carries the bound
    // interface in its seventh field, because that is the name the forwarding path computes for
    // a packet arriving there. With three bound interfaces there are three mappings in both
    // modes -- all three in space 0 when the node allocates globally, one per space otherwise
    // (spec 5.1, 5.3).
    const FecInfo configured = fec_info_create(-1, -1, std::nullopt, std::nullopt, -1, -1, -1);
    TeBinding b;
    b.bound_ifaces = {1, 2, 3};
    b.bound_fecs = {configured};
    auto name_for = [&configured](std::int32_t iface) {
        FecInfo f = configured;
        f.in_iface = iface;
        return fec_compute(f);
    };

    LabelSpaceTable global(true);
    LabelSpace& gls = global.handle_get(0);
    const std::int32_t n = add_nhlfe(gls, 16, "L1");
    ftn_build(global, b, n, 1.0, process::kInvalidObjId, "L1");
    CHECK(global.size() == 1);
    CHECK(global.handle_get(0).ftn_size() == 3);
    for (std::int32_t i : {1, 2, 3}) {
        INFO("interface " << i);
        CHECK(global.handle_get(0).ftn_entry(name_for(i)) != nullptr);
    }
    // The configured name itself, with its unspecified interface, is never a key.
    CHECK(global.handle_get(0).ftn_entry(configured.fec_name) == nullptr);

    LabelSpaceTable per(false);
    const std::int32_t n1 = add_nhlfe(per.handle_get(1), 16, "L1");
    ftn_build(per, b, n1, 1.0, process::kInvalidObjId, "L1");
    CHECK(per.size() == 3);
    for (std::int32_t i : {1, 2, 3}) {
        INFO("interface " << i);
        CHECK(per.handle_get(i).ftn_size() == 1);
        CHECK(per.handle_get(i).ftn_entry(name_for(i)) != nullptr);
    }

    // A binding with no bound interface installs nothing at all, in either mode.
    TeBinding none;
    none.bound_fecs = {configured};
    LabelSpaceTable empty(true);
    const std::int32_t n2 = add_nhlfe(empty.handle_get(0), 16, "L2");
    ftn_build(empty, none, n2, 1.0, process::kInvalidObjId, "L2");
    CHECK(empty.handle_get(0).ftn_size() == 0);
}

// Acceptance test 34.
TEST_CASE("acceptance 34: a failure sets every FTN weight of the LSP to -2 and recovery restores it") {
    LabelSpaceTable spaces(true);
    LabelSpace& ls = spaces.handle_get(0);
    const std::int32_t prim = add_nhlfe(ls, 20, "primary");
    const std::int32_t back = add_nhlfe(ls, 21, "backup");
    ls.bind_nhlfe_to_fec("f", info(prim, 1.0, "primary"));
    ls.bind_nhlfe_to_fec("f", info(back, Backup_LSP_Weight, "backup"));

    lsp_mappings_reset(spaces, "primary", MPLSC_LSP_FAILURE);
    const LabelInfo* e = ls.ftn_entry("f");
    REQUIRE(e != nullptr);
    CHECK(e->nhlfes[0].weight == Failed_LSP_Weight);
    CHECK(e->nhlfes[1].weight == Backup_LSP_Weight);
    CHECK_FALSE(ls.nhlfe(prim)->lsp_status);
    CHECK(ls.nhlfe(back)->lsp_status);
    // The next forwarded packet takes the backup.
    CHECK(ls.nhlfe_from_fec_find("f", [] { return 0.5; }).nhlfe_index == back);

    lsp_mappings_reset(spaces, "primary", MPLSC_LSP_RECOVERY);
    CHECK(ls.ftn_entry("f")->nhlfes[0].weight == 1.0);
    CHECK(ls.nhlfe(prim)->lsp_status);
    CHECK(ls.nhlfe_from_fec_find("f", [] { return 0.5; }).nhlfe_index == prim);
}

TEST_CASE("releasing a FEC's binding gives its label and its NHLFE record back") {
    // Topology LDP's route withdrawal: clearing the binding list alone left the FTN entry, the
    // NHLFE record and its label behind, so one prefix flapping N times left N dead NHLFEs in
    // the node's label space for the rest of the run (spec 11.8).
    LabelSpace ls;
    const std::int32_t first = add_nhlfe(ls, 40, "L1");
    const std::int32_t label = ls.allocate_new_label();
    ls.bind_nhlfe_to_fec("10.0.5.0", info(first, 1.0, "L1"), label);
    REQUIRE(ls.nhlfe_count() == 1);
    REQUIRE(ls.ftn_size() == 1);
    REQUIRE(ls.fecs_of_lsp("L1") != nullptr);

    CHECK(ls.ftn_entry_release("10.0.5.0") == 1);
    CHECK(ls.ftn_size() == 0);
    CHECK(ls.fecs_of_lsp("L1") == nullptr);
    CHECK(ls.nhlfes_of_lsp("L1") == nullptr);
    // The label came back, and so did the record's slot.
    CHECK(ls.allocate_new_label() == label);
    const std::int32_t again = add_nhlfe(ls, 41, "L1");
    CHECK(again == first);
    CHECK(ls.nhlfe_count() == 1);  // the table did not grow

    // Ten flaps leave the table exactly as it started.
    for (int i = 0; i < 10; ++i) {
        ls.bind_nhlfe_to_fec("10.0.5.0", info(again, 1.0, "L1"));
        CHECK(ls.ftn_entry_release("10.0.5.0") == 1);
        CHECK(add_nhlfe(ls, 41, "L1") == first);
    }
    CHECK(ls.nhlfe_count() == 1);
}

TEST_CASE("a label space finds one LSP's rows without walking the tables") {
    // The index a network-wide failure notification uses: every node of the scenario runs the
    // reset for every failure anywhere, so it must touch only the failed LSP's rows (spec 22.4).
    LabelSpace ls;
    const std::int32_t a = add_nhlfe(ls, 20, "L1");
    const std::int32_t b = add_nhlfe(ls, 21, "L2");
    const std::int32_t c = add_nhlfe(ls, 22, "L1");
    ls.bind_nhlfe_to_fec("f1", info(a, 1.0, "L1"));
    ls.bind_nhlfe_to_fec("f2", info(b, 1.0, "L2"));
    ls.bind_nhlfe_to_fec("f1", info(c, 1.0, "L1"));
    REQUIRE(ls.nhlfes_of_lsp("L1") != nullptr);
    CHECK(*ls.nhlfes_of_lsp("L1") == std::vector<std::int32_t>{a, c});
    CHECK(*ls.nhlfes_of_lsp("L2") == std::vector<std::int32_t>{b});
    REQUIRE(ls.fecs_of_lsp("L1") != nullptr);
    CHECK(*ls.fecs_of_lsp("L1") == std::vector<std::string>{"f1"});
    CHECK(ls.nhlfes_of_lsp("L3") == nullptr);
}

TEST_CASE("the registered-LSP registry maps a name onto its TE binding") {
    RegisteredLsps reg;
    TeBinding b;
    b.bound_trunk_name = "trunk";
    reg.create("L1", b);
    REQUIRE(reg.find("L1") != nullptr);
    CHECK(reg.find("L1")->bound_trunk_name == "trunk");
    CHECK(reg.find("L2") == nullptr);
    reg.destroy("L1");
    CHECK(reg.find("L1") == nullptr);
}

TEST_CASE("the LSP type bit field keeps the model's overlapping masks") {
    CHECK(MPLS_IS_STATIC_LSP(MplsC_Lsp_Type_Elsp));
    CHECK(MPLS_IS_STATIC_LSP(MplsC_Lsp_Type_Llsp));
    CHECK(MPLS_IS_STATIC_LSP(MplsC_Lsp_Type_Static));
    CHECK_FALSE(MPLS_IS_DYNAMIC_LSP(MplsC_Lsp_Type_Static));
    CHECK(MPLS_IS_DYNAMIC_LSP(MplsC_Lsp_Type_Dyn_Elsp));
    CHECK(MPLS_IS_DYNAMIC_LSP(MplsC_Lsp_Type_Dyn_Llsp));
    CHECK(MPLS_IS_DYNAMIC_LSP(MplsC_Lsp_Type_Dynamic));
    CHECK_FALSE(MPLS_IS_STATIC_LSP(MplsC_Lsp_Type_Dynamic));
}
