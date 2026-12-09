// The RSVP-TE process on real networks: the refresh jitter, the state lifetimes, the label
// distribution of a three-hop LSP, the retry policy and admission control.
// Acceptance tests 26, 27, 29, 30, 31, 36.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "mplsnet.hpp"

using namespace netlab;
using namespace netlab::mpls;
using namespace netlab::mpls::testing;
using Catch::Approx;
namespace r = netlab::mpls::rsvp;

namespace {

// A chain of `n` routers, A, B, C ... each link using the interface indices 0 (towards the
// previous router) and 1 (towards the next one), and one dynamic LSP from the first to the last.
struct Chain {
    Scenario sc;
    std::vector<std::string> names;
    process::ObjId lsp_objid = process::kInvalidObjId;

    explicit Chain(std::size_t n, double bandwidth = 0, double start_time = 20.0, bool jitter = false) {
        for (std::size_t i = 0; i < n; ++i) {
            names.push_back(std::string(1, static_cast<char>('A' + i)));
            sc.add_router(names.back());
        }
        for (std::size_t i = 0; i + 1 < n; ++i) sc.connect(names[i], 1, names[i + 1], 0);

        PathObject lsp;
        lsp.lsp_name = "L1";
        lsp.attrs.lsp_name = "L1";
        lsp.attrs.lsp_type = MplsC_Lsp_Type_Dyn_Elsp;
        lsp.attrs.start_time = start_time;
        lsp.attrs.end_time = -1.0;
        lsp.attrs.weight = 1.0;
        lsp.attrs.retry_timer = 45.0;
        lsp.attrs.max_attempts = 0;
        lsp.attrs.constraints.bandwidth = bandwidth;
        lsp.attrs.dest_address = Scenario::addr_of(names.back(), 0);
        lsp.attrs.source_address = Scenario::addr_of(names.front(), 1);
        lsp.hops.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            lsp.hops[i].node_name = names[i];
            lsp.hops[i].hop_ip_address = Scenario::addr_of(names[i], i == 0 ? 1 : 0);
        }
        lsp.binding.bound_ifaces = {0};
        lsp.binding.bound_fecs = {fec_info_create(-1, -1, std::nullopt, std::nullopt, -1, -1, -1)};
        lsp_objid = sc.add_lsp(lsp);

        sc.configure([&](Router& rt) {
            rt.setup.lsp_signaling_protocol = MPLSC_LSP_SIGNALING_PROTOCOL_RSVP;
            rt.setup.rsvp_refresh_interval = 30.0;
            rt.setup.rsvp_lifetime_multiplier = 3.0;
            rt.setup.rsvp_blockade_multiplier = 1.0;
            rt.setup.rsvp_jitter = jitter;
            rt.data->gateway = true;
        });
        sc.publish();
    }
};

}  // namespace

// Acceptance test 26.
TEST_CASE("acceptance 26: the refresh interval is jittered once per node into [15, 45)") {
    Scenario sc;
    constexpr int kNodes = 64;
    for (int i = 0; i < kNodes; ++i) sc.add_router("R" + std::to_string(i));
    sc.connect("R0", 1, "R1", 0);
    PathObject lsp;
    lsp.lsp_name = "L1";
    lsp.attrs.lsp_name = "L1";
    lsp.attrs.lsp_type = MplsC_Lsp_Type_Dyn_Elsp;
    lsp.attrs.start_time = 1000.0;  // never actually signalled in this test
    lsp.hops.resize(2);
    lsp.hops[0].node_name = "R0";
    lsp.hops[1].node_name = "R1";
    sc.add_lsp(lsp);
    sc.configure([](Router& rt) {
        rt.setup.lsp_signaling_protocol = MPLSC_LSP_SIGNALING_PROTOCOL_RSVP;
        rt.setup.rsvp_refresh_interval = 30.0;
        rt.setup.rsvp_jitter = true;
    });
    sc.publish();
    REQUIRE(sc.run(sec(5)).has_value());

    double sum = 0;
    int seen = 0;
    for (int i = 0; i < kNodes; ++i) {
        Rsvp* p = sc.rsvp_of("R" + std::to_string(i));
        REQUIRE(p != nullptr);
        const double t = p->refresh_timer();
        CHECK(t >= 15.0);
        CHECK(t < 45.0);
        sum += t;
        ++seen;
    }
    CHECK(seen == kNodes);
    CHECK(sum / seen == Approx(30.0).margin(2.0));
}

TEST_CASE("the refresh interval is drawn exactly once and stays constant for the run") {
    Chain c(2, 0, 20.0, true);
    REQUIRE(c.sc.run(sec(5), false).has_value());
    const double first = c.sc.rsvp_of("A")->refresh_timer();
    REQUIRE(c.sc.run(sec(200)).has_value());
    CHECK(c.sc.rsvp_of("A")->refresh_timer() == first);
}

// Acceptance test 29.
TEST_CASE("acceptance 29: a three-hop RSVP-TE LSP distributes 3 then 16") {
    Chain c(3);
    REQUIRE(c.sc.run(sec(60)).has_value());

    // C, the egress, sent a Resv carrying label 3 and built no ILM entry.
    Rsvp* cp = c.sc.rsvp_of("C");
    REQUIRE(cp != nullptr);
    REQUIRE(cp->resv_states().size() == 1);
    CHECK(cp->resv_states().front().lsp_label == static_cast<std::uint32_t>(MPLSC_NULL_LABEL));
    const LabelSpace& cls = *c.sc.router("C").data->spaces.find(0);
    CHECK(cls.next_available_max_label() == 16);  // nothing allocated
    CHECK(cls.ilm_entry(16) == nullptr);

    // B allocated 16, built one ILM entry whose operation is POP, and sent 16 upstream.
    const LabelSpace& bls = *c.sc.router("B").data->spaces.find(0);
    CHECK(bls.next_available_max_label() == 17);
    const LabelInfo* ilm = bls.ilm_entry(16);
    REQUIRE(ilm != nullptr);
    REQUIRE(ilm->nhlfes.size() == 1);
    const Nhlfe* bn = bls.nhlfe(ilm->nhlfes.front().nhlfe_index);
    REQUIRE(bn != nullptr);
    CHECK(bn->outgoing_label == MPLSC_NULL_LABEL);
    CHECK(bn->label_operation == LabelOperation::Label_Operation_Pop);
    CHECK(bn->outgoing_interface == 1);
    CHECK(bn->lsp_type == MplsC_Lsp_Type_Dyn_Elsp);

    // A built one push NHLFE with outgoing label 16 and exactly one FTN entry per bound
    // interface (one, because the node uses a global label space).
    const LabelSpace& als = *c.sc.router("A").data->spaces.find(0);
    REQUIRE(als.ftn_size() == 1);
    const LabelInfo& ftn = als.ftn().begin()->second;
    REQUIRE(ftn.nhlfes.size() == 1);
    const Nhlfe* an = als.nhlfe(ftn.nhlfes.front().nhlfe_index);
    REQUIRE(an != nullptr);
    CHECK(an->outgoing_label == 16);
    CHECK(an->label_operation == LabelOperation::Label_Operation_Push);
    CHECK(an->outgoing_interface == 1);

    // One Path per hop and one Resv per hop.
    CHECK(c.sc.rsvp_of("A")->path_sent() >= 1);
    CHECK(c.sc.rsvp_of("B")->path_sent() >= 1);
    CHECK(c.sc.rsvp_of("C")->resv_sent() == 1);
    CHECK(c.sc.rsvp_of("B")->resv_sent() == 1);
    // The LSP is active at the head end.
    CHECK(c.sc.paths().by_name("L1")->attrs.lsp_active);
}

// Acceptance test 27.
TEST_CASE("acceptance 27: the state lifetimes follow the refresh interval and the multipliers") {
    Chain c(3, 0, 20.0, false);  // unjittered: the refresh interval is exactly 30
    // Stop just after the LSP came up and before the first refresh tick of the ingress.
    REQUIRE(c.sc.run(sec(21), false).has_value());
    Rsvp* a = c.sc.rsvp_of("A");
    REQUIRE(a != nullptr);
    CHECK(a->refresh_timer() == 30.0);
    REQUIRE(a->path_states().size() == 1);
    // A path state created to signal an LSP expires one refresh interval after its creation.
    CHECK(a->path_states().front().exp_time == Approx(20.0 + 30.0));

    // A transit node's path state came from a received Path whose time_values was 30, so it
    // lives for time_values * lifetime_multiplier.
    Rsvp* b = c.sc.rsvp_of("B");
    REQUIRE(b != nullptr);
    REQUIRE(b->path_states().size() == 1);
    CHECK(b->path_states().front().exp_time == Approx(20.0 + 90.0).margin(0.01));

    // At the first refresh tick the ingress state is extended to refresh * lifetime_multiplier.
    REQUIRE(c.sc.run(sec(31)).has_value());
    REQUIRE(a->path_states().size() == 1);
    CHECK(a->path_states().front().exp_time == Approx(30.0 + 90.0).margin(0.01));
}

// Acceptance test 36.
TEST_CASE("acceptance 36: the three state counters read what the state lists hold") {
    Chain c(3, 0, 20.0, false);
    REQUIRE(c.sc.run(sec(100)).has_value());
    Rsvp* b = c.sc.rsvp_of("B");
    REQUIRE(b != nullptr);
    const std::vector<process::Sample>* paths =
        c.sc.net().local_stat(c.sc.router("B").rsvp, stat::rsvp_path_states);
    const std::vector<process::Sample>* resvs =
        c.sc.net().local_stat(c.sc.router("B").rsvp, stat::rsvp_resv_states);
    const std::vector<process::Sample>* blocks =
        c.sc.net().local_stat(c.sc.router("B").rsvp, stat::rsvp_blockade_states);
    REQUIRE(paths != nullptr);
    REQUIRE(resvs != nullptr);
    // The path and resv counters are written to 0 at initialisation; the blockade counter is not,
    // so its first sample only appears at the first refresh.
    CHECK(paths->front().value == 0.0);
    CHECK(resvs->front().value == 0.0);
    CHECK(paths->back().value == static_cast<double>(b->path_states().size()));
    CHECK(resvs->back().value == static_cast<double>(b->resv_states().size()));
    CHECK(b->path_states().size() == 1);
    CHECK(b->resv_states().size() == 1);
    REQUIRE(blocks != nullptr);
    CHECK(blocks->front().value == 0.0);  // the first sample is the refresh pass's own count
    CHECK(blocks->size() < paths->size());
}

// Acceptance test 31.
TEST_CASE("acceptance 31: admission control accepts two 3 Mbit/s LSPs on a 7.5 Mbit/s limit") {
    Scenario sc;
    sc.add_router("A");
    sc.add_router("B");
    sc.connect("A", 1, "B", 0);
    for (int i = 0; i < 3; ++i) {
        PathObject lsp;
        lsp.lsp_name = "L" + std::to_string(i + 1);
        lsp.attrs.lsp_name = lsp.lsp_name;
        lsp.attrs.lsp_type = MplsC_Lsp_Type_Dyn_Elsp;
        lsp.attrs.start_time = 10.0 + i;  // one per second, so the order is fixed
        lsp.attrs.end_time = -1.0;
        lsp.attrs.constraints.bandwidth = 3e6;
        lsp.attrs.dest_address = Scenario::addr_of("B", 0);
        lsp.attrs.source_address = Scenario::addr_of("A", 1);
        lsp.hops.resize(2);
        lsp.hops[0].node_name = "A";
        lsp.hops[0].hop_ip_address = Scenario::addr_of("A", 1);
        lsp.hops[1].node_name = "B";
        lsp.hops[1].hop_ip_address = Scenario::addr_of("B", 0);
        lsp.binding.bound_ifaces = {0};
        lsp.binding.bound_fecs = {
            fec_info_create(-1, -1, std::nullopt, std::nullopt, -1, 1000 + i, -1)};
        sc.add_lsp(lsp);
    }
    sc.configure([](Router& rt) {
        rt.setup.lsp_signaling_protocol = MPLSC_LSP_SIGNALING_PROTOCOL_RSVP;
        rt.setup.rsvp_jitter = false;
        // `Maximum Reservable BW` of 75 % of a 10 Mbit/s link.
        TeIfaceInfo te;
        te.link_bandwidth = 10e6;
        te.max_reservable = rsvp_max_reservable_bw_get("75%", 10e6, &te.max_reservable_pct);
        te.rsvp_enabled = true;
        te.mpls_enabled = true;
        rt.data->te.configure(0, te);
        rt.data->te.configure(1, te);
    });
    sc.publish();
    REQUIRE(sc.run(sec(80)).has_value());

    Rsvp* a = sc.rsvp_of("A");
    REQUIRE(a != nullptr);
    CHECK(a->successful_resv() == 2);
    CHECK(a->rejected_resv() == 1);
    CHECK(a->resv_err_sent() == 1);
    const TeIfaceInfo* te = sc.router("A").data->te.iface(1);
    REQUIRE(te != nullptr);
    CHECK(te->max_reservable == Approx(7.5e6));
    CHECK(te->max_reservable_pct == Approx(75.0));
    CHECK(te->reserved == Approx(6e6));
    // The rejection is reported through the statistics as a running total.
    const std::vector<process::Sample>* rejected =
        sc.net().local_stat(sc.router("A").rsvp, stat::rsvp_rejected);
    REQUIRE(rejected != nullptr);
    CHECK(rejected->back().value == 1.0);
}

// Acceptance test 30, with the correction of the attempt count recorded in spec-mpls.md 25.
TEST_CASE("acceptance 30: the retry policy walks the routes, then waits one retry timer") {
    Scenario sc;
    sc.add_router("A");
    sc.add_router("B");
    sc.connect("A", 1, "B", 0);
    PathObject lsp;
    lsp.lsp_name = "L1";
    lsp.attrs.lsp_name = "L1";
    lsp.attrs.lsp_type = MplsC_Lsp_Type_Dyn_Elsp;
    lsp.attrs.start_time = 10.0;
    lsp.attrs.end_time = -1.0;
    lsp.attrs.retry_timer = 45.0;
    lsp.attrs.max_attempts = 2;
    lsp.attrs.dest_address = Scenario::addr_of("B", 0);
    lsp.hops.resize(2);
    lsp.hops[0].node_name = "A";
    lsp.hops[1].node_name = "B";
    // Three configured routes, every one of them unroutable: each names only this node, so the
    // explicit route comes out empty and the setup fails before any Path is sent.
    for (int i = 0; i < 3; ++i) {
        RouteInfo route;
        route.route_name = "r" + std::to_string(i);
        route.priority = i;
        route.path_details.resize(1);
        route.path_details[0].node_name = "A";
        lsp.routes.push_back(route);
    }
    sc.add_lsp(lsp);
    sc.configure([](Router& rt) {
        rt.setup.lsp_signaling_protocol = MPLSC_LSP_SIGNALING_PROTOCOL_RSVP;
        rt.setup.rsvp_jitter = false;
    });
    sc.publish();
    REQUIRE(sc.run(sec(200)).has_value());

    Rsvp* a = sc.rsvp_of("A");
    REQUIRE(a != nullptr);
    // Three attempts immediately at t0 (the three routes in priority order), three more one
    // retry timer later, and one further attempt that the sixth scheduled before the attempt
    // count reached zero. Section 15.9's own arithmetic gives seven, not the six the first draft
    // of acceptance test 30 stated; the correction is recorded in the specification.
    CHECK(a->setup_attempts() == 7);
    CHECK(a->switchover_log().size() == 7);
    CHECK(sc.paths().by_name("L1")->attrs.max_attempts == 0);
    CHECK(a->path_sent() == 0);  // no Path ever went out
    // The three immediate attempts happen at the start time, the next three one timer later.
    CHECK(a->switchover_log()[0] == "L1@10");
    CHECK(a->switchover_log()[1] == "L1@10");
    CHECK(a->switchover_log()[2] == "L1@10");
    CHECK(a->switchover_log()[3] == "L1@55");
    CHECK(a->switchover_log()[6] == "L1@100");
}

TEST_CASE("an LSP with no attempts left is never retried again") {
    Scenario sc;
    sc.add_router("A");
    sc.add_router("B");
    sc.connect("A", 1, "B", 0);
    PathObject lsp;
    lsp.lsp_name = "L1";
    lsp.attrs.lsp_name = "L1";
    lsp.attrs.lsp_type = MplsC_Lsp_Type_Dyn_Elsp;
    lsp.attrs.start_time = 10.0;
    lsp.attrs.retry_timer = 45.0;
    lsp.attrs.max_attempts = 0;  // no retry at all
    lsp.hops.resize(1);
    lsp.hops[0].node_name = "A";
    sc.add_lsp(lsp);
    sc.configure([](Router& rt) {
        rt.setup.lsp_signaling_protocol = MPLSC_LSP_SIGNALING_PROTOCOL_RSVP;
        rt.setup.rsvp_jitter = false;
    });
    sc.publish();
    REQUIRE(sc.run(sec(200)).has_value());
    CHECK(sc.rsvp_of("A")->setup_attempts() == 1);
}

TEST_CASE("the RSVP process registers exactly the fifteen statistic names") {
    Chain c(2);
    REQUIRE(c.sc.run(sec(60)).has_value());
    const process::ProcessorModule* m = c.sc.net().module(c.sc.router("A").rsvp);
    REQUIRE(m != nullptr);
    std::size_t local = 0, global = 0;
    for (const auto& rec : m->stats()) {
        if (rec.owner != process::kInvalidObjId) continue;  // object statistics are not module ones
        if (rec.scope == process::StatScope::Local) {
            ++local;
            bool known = false;
            for (std::string_view name : stat::rsvp_local_statistics) known = known || rec.name == name;
            CHECK(known);
        } else {
            ++global;
            bool known = false;
            for (std::string_view name : stat::rsvp_global_statistics) known = known || rec.name == name;
            CHECK(known);
        }
    }
    CHECK(local == 13);
    CHECK(global == 2);
}
