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

    explicit Chain(std::size_t n, double bandwidth = 0, double start_time = 20.0, bool jitter = false,
                   double end_time = -1.0) {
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
        lsp.attrs.end_time = end_time;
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

// 7.5 Mbit/s reservable on both interfaces of every node of the chain, i.e. 75 % of a 10 Mbit/s
// link, so a 3 Mbit/s LSP fits twice and the reserved figure can be read back.
void reservable_everywhere(Chain& c) {
    for (const std::string& name : c.names) {
        TeIfaceInfo te;
        te.link_bandwidth = 10e6;
        te.max_reservable = rsvp_max_reservable_bw_get("75%", 10e6, &te.max_reservable_pct);
        te.rsvp_enabled = true;
        te.mpls_enabled = true;
        c.sc.router(name).data->te.configure(0, te);
        c.sc.router(name).data->te.configure(1, te);
    }
}

// A one-event process that builds a packet inside its own event and delivers it to another
// module's input stream. A test cannot do that itself: a delivery needs an execution context, so
// the replay of a message has to happen from inside the simulation like any other send.
class Injector final : public process::Process {
public:
    struct Shared {
        SimTime at{};
        process::ObjId target = process::kInvalidObjId;
        int instrm = 0;
        // Builds the packet at `at`, with the network to read live state from.
        std::function<packet::Packet(process::Network&, SimTime, packet::PacketIdGenerator&)> build;
        std::size_t delivered = 0;
    };
    static Shared& shared() {
        static Shared s;
        return s;
    }

    const process::FsmDef& fsm() const override {
        static const process::FsmDef def = [] {
            process::FsmDef d;
            d.model = "rsvp_injector";
            d.initial = "init";
            d.states = {{"init", true, "init", "", ""}, {"wait", false, "", "wait", ""}};
            d.transitions = {{"init", "wait", "default", "", "tr_0"}, {"wait", "wait", "", "", "tr_1"}};
            d.intrpts.begsim = true;
            return d;
        }();
        return def;
    }
    void bind(process::Binder& b) override {
        b.exec("init", &Injector::init_enter);
        b.exec("wait", &Injector::wait_exit);
    }

private:
    void init_enter() { (void)process::kp::op_intrpt_schedule_self(shared().at, 1); }
    void wait_exit() {
        Shared& s = shared();
        if (intrpt().type != process::IntrptType::Self || !s.build) return;
        packet::Packet pk = s.build(module().network(), module().now(),
                                    module().network().packet_ids(module().partition()));
        if (!pk.valid()) return;
        const auto r = process::kp::op_pk_deliver(std::move(pk), s.target, s.instrm);
        if (r.has_value()) ++s.delivered;
    }
};

// The Rsvp process of one router, read from the live module.
Rsvp* live_rsvp(process::Network& net, process::ObjId module) {
    process::ProcessorModule* m = net.module(module);
    if (m == nullptr) return nullptr;
    return dynamic_cast<Rsvp*>(m->process(m->root()));
}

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
    // The LSP is active at the head end, in the head end's own runtime record.
    CHECK(c.sc.router("A").data->lsp_is_active(c.lsp_objid));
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
    CHECK(a->path_states().front().exp_time.seconds() == Approx(20.0 + 30.0));

    // A transit node's path state came from a received Path whose time_values was 30, so it
    // lives for time_values * lifetime_multiplier.
    Rsvp* b = c.sc.rsvp_of("B");
    REQUIRE(b != nullptr);
    REQUIRE(b->path_states().size() == 1);
    CHECK(b->path_states().front().exp_time.seconds() == Approx(20.0 + 90.0).margin(0.01));

    // At the first refresh tick the ingress state is extended to refresh * lifetime_multiplier.
    REQUIRE(c.sc.run(sec(31)).has_value());
    REQUIRE(a->path_states().size() == 1);
    CHECK(a->path_states().front().exp_time.seconds() == Approx(30.0 + 90.0).margin(0.01));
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
    // The retry budget is spent in the node's own runtime record; the configured value stays.
    CHECK(sc.paths().by_name("L1")->attrs.max_attempts == 2);
    const LspRuntime* rt = sc.router("A").data->lsp_rt_find(sc.paths().by_name("L1")->objid);
    REQUIRE(rt != nullptr);
    CHECK(rt->attempts_left == 0);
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


// The release path of spec 15.8/15.9: without it a torn or failed LSP left permanent state and
// permanently consumed bandwidth on every node it had reached, so after `max_reservable/bw`
// teardowns admission control rejected every further request on that interface and the old
// path's ILM kept label-switching packets into a dead LSP.
TEST_CASE("a torn-down LSP leaves no state, no label binding and no reserved bandwidth anywhere") {
    Chain c(3, 3e6, 20.0, false, 60.0);  // up at 20, torn down at its own end time of 60
    reservable_everywhere(c);
    REQUIRE(c.sc.run(sec(50), false).has_value());

    // Established: every node holds its state, and the two nodes that answered a Resv hold the
    // bandwidth on the interface the Resv arrived on.
    for (const std::string& name : c.names) {
        INFO("node " << name);
        CHECK(c.sc.rsvp_of(name)->path_states().size() == 1);
        CHECK(c.sc.rsvp_of(name)->resv_states().size() == 1);
    }
    CHECK(c.sc.router("A").data->te.iface(1)->reserved == Approx(3e6));
    CHECK(c.sc.router("B").data->te.iface(1)->reserved == Approx(3e6));
    const LabelSpace& bls = *c.sc.router("B").data->spaces.find(0);
    REQUIRE(bls.ilm_entry(16) != nullptr);
    CHECK(bls.ilm_entry(16)->nhlfes.size() == 1);

    // Eleven refresh intervals past the teardown: a transit node's state is kept alive by the
    // refresh pass for as long as it exists, so only a real PathTear can remove it.
    REQUIRE(c.sc.run(sec(400)).has_value());
    for (const std::string& name : c.names) {
        INFO("node " << name);
        CHECK(c.sc.rsvp_of(name)->path_states().empty());
        CHECK(c.sc.rsvp_of(name)->resv_states().empty());
        CHECK(c.sc.router(name).data->te.iface(0)->reserved == Approx(0.0));
        CHECK(c.sc.router(name).data->te.iface(1)->reserved == Approx(0.0));
        CHECK_FALSE(c.sc.router(name).data->lsp_is_active(c.lsp_objid));
    }
    // The head end's own forwarding state is down too, so nothing is pushed into the LSP that
    // no longer exists: every mapping of it is failed and the selector skips it.
    const LabelSpace& head_ls = *c.sc.router("A").data->spaces.find(0);
    REQUIRE(head_ls.ftn_size() == 1);
    const LabelInfo& head_ftn = head_ls.ftn().begin()->second;
    REQUIRE(head_ftn.nhlfes.size() == 1);
    CHECK(head_ftn.nhlfes.front().weight == Failed_LSP_Weight);
    const Nhlfe* head_nhlfe = head_ls.nhlfe(head_ftn.nhlfes.front().nhlfe_index);
    REQUIRE(head_nhlfe != nullptr);
    CHECK_FALSE(head_nhlfe->lsp_status);

    // The tear really travelled: the head end sent one and so did the transit node.
    CHECK(c.sc.rsvp_of("A")->path_tear_sent() == 1);
    CHECK(c.sc.rsvp_of("B")->path_tear_sent() == 1);
    // And the label the transit node had allocated is free again, with nothing bound to it: the
    // next allocation in that space hands 16 back out.
    CHECK(bls.ilm_entry(16)->nhlfes.empty());
    CHECK(c.sc.router("B").data->spaces.handle_get(0).allocate_new_label() == 16);
}

// A head end's reservation state carries the label its DOWNSTREAM hop allocated, out of that
// node's label space. Releasing that state must not hand the number back in the local space: on a
// node that is a head end for one LSP and a transit LSR for another, the first LSP's teardown
// would otherwise free the second LSP's incoming label and clear its ILM binding.
TEST_CASE("tearing an LSP down frees only the labels this node allocated itself") {
    Scenario sc;
    for (const char* n : {"A", "B", "C", "D"}) sc.add_router(n);
    sc.connect("A", 1, "B", 0);
    sc.connect("B", 1, "C", 0);
    sc.connect("A", 2, "D", 0);

    // L1: A -> B -> C, head end A, torn down at its own end time of 60.
    // L2: C -> B -> A -> D, head end C, so A is a transit LSR and allocates a label of its own.
    auto lsp_of = [](const std::string& name, const std::vector<std::string>& hops, double end_time) {
        PathObject p;
        p.lsp_name = name;
        p.attrs.lsp_name = name;
        p.attrs.lsp_type = MplsC_Lsp_Type_Dyn_Elsp;
        p.attrs.start_time = 20.0;
        p.attrs.end_time = end_time;
        p.attrs.weight = 1.0;
        p.attrs.retry_timer = 45.0;
        p.hops.resize(hops.size());
        for (std::size_t i = 0; i < hops.size(); ++i) {
            p.hops[i].node_name = hops[i];
            p.hops[i].hop_ip_address = Scenario::addr_of(hops[i], 0);
        }
        p.attrs.dest_address = Scenario::addr_of(hops.back(), 0);
        p.attrs.source_address = Scenario::addr_of(hops.front(), 0);
        p.binding.bound_ifaces = {0};
        p.binding.bound_fecs = {fec_info_create(-1, -1, std::nullopt, std::nullopt, -1, -1, -1)};
        return p;
    };
    const process::ObjId l1 = sc.add_lsp(lsp_of("L1", {"A", "B", "C"}, 60.0));
    (void)sc.add_lsp(lsp_of("L2", {"C", "B", "A", "D"}, -1.0));
    sc.configure([](Router& rt) {
        rt.setup.lsp_signaling_protocol = MPLSC_LSP_SIGNALING_PROTOCOL_RSVP;
        rt.setup.rsvp_jitter = false;
        rt.data->gateway = true;
    });
    sc.publish();

    REQUIRE(sc.run(sec(50), false).has_value());
    // A is the transit LSR of L2 and allocated one label for it.
    LabelSpace& als = *sc.router("A").data->spaces.find(0);
    REQUIRE(als.next_available_max_label() == 17);
    const LabelInfo* a_ilm = als.ilm_entry(16);
    REQUIRE(a_ilm != nullptr);
    REQUIRE(a_ilm->nhlfes.size() == 1);
    // And it is the head end of L1, whose reservation state carries B's label -- also 16, but in
    // B's label space.
    Rsvp* a = sc.rsvp_of("A");
    REQUIRE(a != nullptr);
    const ResvState* head = nullptr;
    for (const ResvState& rs : a->resv_states()) {
        if (rs.lsp_name == "L1") head = &rs;
    }
    REQUIRE(head != nullptr);
    CHECK(head->lsp_label == 16u);

    // L1 reaches its end time and is torn down.
    REQUIRE(sc.run(sec(200)).has_value());
    for (const ResvState& rs : a->resv_states()) CHECK(rs.lsp_name != "L1");
    CHECK_FALSE(sc.router("A").data->lsp_is_active(l1));
    // L2 is untouched: A's own incoming label is still bound and still allocated.
    REQUIRE(als.ilm_entry(16) != nullptr);
    CHECK(als.ilm_entry(16)->nhlfes.size() == 1);
    CHECK(als.allocate_new_label() == 17);  // 16 did not go back on the free list
}

// The ordering of spec 15.6: a repeated Resv for a session this node already answered is a
// refresh and must be absorbed BEFORE admission control, or every re-signalling event takes the
// bandwidth a second time and counts a second success, until the node rejects its own LSP.
TEST_CASE("a repeated Resv for an established session reserves nothing a second time") {
    Chain c(3, 3e6);
    reservable_everywhere(c);
    (void)c.sc.net().models().add<Injector>("rsvp_injector");
    process::ModuleAttrs ia;
    ia.process_model = "rsvp_injector";
    REQUIRE(c.sc.net().add_module(c.sc.router("C").node, "inject", process::ModuleKind::Processor, ia).has_value());

    // At t = 40 the LSP is long up. The injected message is exactly the Resv the egress sent:
    // same session, same sender, same flowspec, the null label, onto the interface it arrived on.
    const process::ObjId b_rsvp = c.sc.router("B").rsvp;
    Injector::Shared& inj = Injector::shared();
    inj = Injector::Shared{};
    inj.at = sec(40);
    inj.target = b_rsvp;
    inj.instrm = 1;  // B's interface towards C
    inj.build = [b_rsvp](process::Network& net, SimTime now, packet::PacketIdGenerator& ids) {
        Rsvp* b = live_rsvp(net, b_rsvp);
        REQUIRE(b != nullptr);
        REQUIRE(b->path_states().size() == 1);
        const PathState& ps = b->path_states().front();
        r::MessageFields f;
        f.session = ps.session;
        f.hop = Scenario::addr_of("C", 0);
        f.style = r::Style::RsvpC_Fixed_Filter;
        f.time_values = 30.0;
        r::SenderDescr d;
        d.traff_spec = ps.tspec;
        d.traff_spec->lsp_label = static_cast<std::uint32_t>(MPLSC_NULL_LABEL);
        d.senders = {ps.sender};
        f.sender_descrs = {d};
        return r::msg_packet_create(ids, now, net.formats().find(r::kRsvpFormat), r::MessageType::RsvpC_Resv, f);
    };

    REQUIRE(c.sc.run(sec(35), false).has_value());
    Rsvp* b = c.sc.rsvp_of("B");
    REQUIRE(b != nullptr);
    REQUIRE(b->resv_states().size() == 1);
    const double reserved_before = c.sc.router("B").data->te.iface(1)->reserved;
    const std::uint64_t ok_before = b->successful_resv();
    const std::uint32_t label_before = b->resv_states().front().lsp_label;
    const std::uint64_t resv_sent_before = b->resv_sent();
    REQUIRE(reserved_before == Approx(3e6));

    REQUIRE(c.sc.run(sec(120)).has_value());
    CHECK(inj.delivered == 1);
    CHECK(b->successful_resv() == ok_before);
    CHECK(b->rejected_resv() == 0);
    CHECK(c.sc.router("B").data->te.iface(1)->reserved == Approx(reserved_before));
    REQUIRE(b->resv_states().size() == 1);
    // The state was refreshed, not rebuilt: the same label still goes upstream, and the node
    // re-sent that label rather than allocating a second one.
    CHECK(b->resv_states().front().lsp_label == label_before);
    CHECK(b->resv_sent() == resv_sent_before + 1);
    CHECK(c.sc.router("B").data->spaces.handle_get(0).next_available_max_label() == 17);
}

// The hop object of a refreshed Path: it names the node that sends it, which is what the
// receiver stores as its previous hop and answers its Resv to. Sending the state's own previous
// hop instead made every node's upstream neighbour drift one hop back on the first refresh, and
// a head end's refresh left a transit node with no previous hop at all -- which the Resv handler
// reads as "this node is the ingress" (spec 15.7).
TEST_CASE("a refreshed Path still names the refreshing node as the previous hop") {
    Chain c(3, 0, 20.0, false);  // unjittered: refresh ticks every 30 s
    REQUIRE(c.sc.run(sec(21), false).has_value());
    REQUIRE(c.sc.rsvp_of("B")->path_states().size() == 1);
    CHECK(c.sc.rsvp_of("B")->path_states().front().previous_hop == Scenario::addr_of("A", 1));
    CHECK(c.sc.rsvp_of("C")->path_states().front().previous_hop == Scenario::addr_of("B", 1));

    // Three refresh intervals later, still the same two neighbours.
    REQUIRE(c.sc.run(sec(120)).has_value());
    REQUIRE(c.sc.rsvp_of("B")->path_states().size() == 1);
    CHECK(c.sc.rsvp_of("B")->path_states().front().previous_hop == Scenario::addr_of("A", 1));
    CHECK_FALSE(c.sc.rsvp_of("B")->path_states().front().previous_hop.is_unspecified());
    REQUIRE(c.sc.rsvp_of("C")->path_states().size() == 1);
    CHECK(c.sc.rsvp_of("C")->path_states().front().previous_hop == Scenario::addr_of("B", 1));
}

// A session with no LSP identifier is a plain RSVP reservation. Nothing in this module can start
// one (spec 13.4's application interface is not modelled), and every state here is keyed by the
// session and its LSP name, so such a Path is dropped at the entry instead of being folded into
// the first LSP's state (sim/docs/mpls.md, open items).
TEST_CASE("a Path whose session names no LSP is counted and dropped, not folded into LSP state") {
    Chain c(3, 0);
    (void)c.sc.net().models().add<Injector>("rsvp_injector");
    process::ModuleAttrs ia;
    ia.process_model = "rsvp_injector";
    REQUIRE(c.sc.net().add_module(c.sc.router("A").node, "inject", process::ModuleKind::Processor, ia).has_value());

    Injector::Shared& inj = Injector::shared();
    inj = Injector::Shared{};
    inj.at = sec(40);
    inj.target = c.sc.router("B").rsvp;
    inj.instrm = 0;  // B's interface towards A
    inj.build = [](process::Network& net, SimTime now, packet::PacketIdGenerator& ids) {
        r::MessageFields f;
        r::Session plain;
        plain.dest_address = Scenario::addr_of("C", 0);
        plain.dest_port = 99;
        plain.protocol_id = 17;
        f.session = plain;  // no lsp_id at all
        f.hop = Scenario::addr_of("A", 1);
        f.time_values = 30.0;
        r::SenderDescr d;
        d.traff_spec = r::Tspec{};
        d.senders = {r::Sender{}};
        f.sender_descrs = {d};
        return r::msg_packet_create(ids, now, net.formats().find(r::kRsvpFormat), r::MessageType::RsvpC_Path, f);
    };

    REQUIRE(c.sc.run(sec(35), false).has_value());
    Rsvp* b = c.sc.rsvp_of("B");
    REQUIRE(b != nullptr);
    REQUIRE(b->path_states().size() == 1);
    const std::string lsp_before = b->path_states().front().lsp_name;

    REQUIRE(c.sc.run(sec(80)).has_value());
    CHECK(inj.delivered == 1);
    CHECK(b->non_te_sessions_ignored() == 1);
    REQUIRE(b->path_states().size() == 1);  // the LSP's own state, untouched
    CHECK(b->path_states().front().lsp_name == lsp_before);
    CHECK(b->path_states().front().session.lsp_id.has_value());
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

TEST_CASE("LSP.Setup Time (seconds) is registered and written when an RSVP-TE LSP comes up") {
    // The statistic is registered only by the RSVP process (spec-mpls.md 19.1), on the node that
    // begins the setup, and written when the LSP reaches the established state. Until 2026-12-17
    // `LspStatTable::ensure_setup_time` was called from this test file alone and from nowhere in
    // `src/`, so both write sites sat behind a validity check that could never be true.
    Chain c(3, 0, 20.0, false);
    REQUIRE(c.sc.run(sec(60)).has_value());

    const auto* samples =
        c.sc.net().object_stat(c.sc.router("A").rsvp, c.lsp_objid, stat::lsp_setup_time);
    REQUIRE(samples != nullptr);
    REQUIRE(samples->size() == 1);
    // The sample is `now - estab_start_time`: positive, and no longer than the run.
    CHECK(samples->front().value > 0.0);
    CHECK(samples->front().value < 60.0);
    // The LSP really did come up, so the sample is a setup time and not an artefact.
    CHECK(c.sc.router("A").data->lsp_is_active(c.lsp_objid));

    // A transit hop begins no setup of its own, so it registers nothing against this LSP.
    CHECK(c.sc.net().object_stat(c.sc.router("B").rsvp, c.lsp_objid, stat::lsp_setup_time) == nullptr);
}

// ---- CSPF actually computes the explicit route (finding M1) -------------------------------------
//
// rsvp.pr.c:3900-4050 walks the configured hops: a STRICT hop is taken as given, a LOOSE hop is the
// destination of a cspf_rte_compute from the hop reached so far, and every node that computation
// returns becomes an ERO entry. Until 2026-12-18 this module emitted one entry per configured hop
// and never called CSPF at all, so a loose hop that was not a direct neighbour produced a one-entry
// ERO, found no link for it, logged "route not found" and switched over -- and the bandwidth, delay
// and resource-class constraints influenced path selection in no way whatsoever.

namespace {

// Give a chain's nodes the TE link database an IGP would have flooded: one duplex link per hop.
void te_graph_for_chain(Chain& c, double bandwidth = 10e6, double delay = 0.0) {
    for (const std::string& name : c.names) {
        for (std::size_t i = 0; i + 1 < c.names.size(); ++i) {
            TeLink l;
            l.from_node = c.names[i];
            l.to_node = c.names[i + 1];
            l.from_addr = Scenario::addr_of(c.names[i], 1);
            l.to_addr = Scenario::addr_of(c.names[i + 1], 0);
            l.bandwidth = bandwidth;
            l.reservable = bandwidth;
            l.delay = delay;
            c.sc.router(name).data->cspf_graph.add_duplex(l);
        }
    }
}

// Replace the LSP's configured hops with "me, then this one node, loosely".
void loose_route_to(Chain& c, const std::string& dest) {
    PathObject* lsp = c.sc.paths().by_objid(c.lsp_objid);
    REQUIRE(lsp != nullptr);
    lsp->hops.clear();
    StaticHopInfo me;
    me.node_name = c.names.front();
    me.hop_ip_address = Scenario::addr_of(c.names.front(), 1);
    StaticHopInfo far;
    far.node_name = dest;
    far.hop_ip_address = Scenario::addr_of(dest, 0);
    far.hop_type = MPLSC_Node_Specification_Loose;
    lsp->hops = {me, far};
}

}  // namespace

TEST_CASE("a loose hop that is not a neighbour is filled in by CSPF", "[rsvp][cspf][m1]") {
    Chain c(4);
    loose_route_to(c, "D");
    te_graph_for_chain(c);
    REQUIRE(c.sc.run(sec(60)).has_value());

    Rsvp* a = c.sc.rsvp_of("A");
    REQUIRE(a != nullptr);
    REQUIRE(a->path_states().size() == 1);
    const auto& hops = a->path_states().front().explicit_route.hops;
    // B and C are not configured anywhere: CSPF put them there.
    REQUIRE(hops.size() == 3);
    CHECK(hops[0].node_name == "B");
    CHECK(hops[1].node_name == "C");
    CHECK(hops[2].node_name == "D");
    // Every entry CSPF produces is loose (rsvp.pr.c:4030-4033).
    for (const auto& h : hops) CHECK(h.L == r::LOOSE_HOP);
    // The configured hop keeps the address the user gave it, not a loopback the graph knows.
    CHECK(hops[2].hop_address == Scenario::addr_of("D", 0));
    // And the LSP came up end to end, which the one-entry ERO could never do.
    CHECK(c.sc.router("A").data->lsp_is_active(c.lsp_objid));
}

TEST_CASE("a node with no TE graph takes the configured hop, as it did before", "[rsvp][cspf][m1]") {
    // The reference's `cspf_graph_ptr == OPC_NIL` arm. Every scenario that predates CSPF being
    // wired in relies on this, which is why the 128 other cases in this module are unchanged.
    Chain c(3);
    REQUIRE(c.sc.run(sec(60)).has_value());
    Rsvp* a = c.sc.rsvp_of("A");
    REQUIRE(a != nullptr);
    REQUIRE(a->path_states().size() == 1);
    CHECK(a->path_states().front().explicit_route.hops.size() == 2);
    CHECK(c.sc.router("A").data->cspf_graph.empty());
}

TEST_CASE("a bandwidth constraint no route satisfies is a failed setup", "[rsvp][cspf][m1]") {
    // The reference's `if (num_hops <= 0) break;` followed by a nil return: a hop that cannot be
    // reached under the constraints is not a shorter route, it is no route. Before CSPF was wired
    // in, a constraint larger than every link could satisfy still produced an ERO.
    Chain c(4, 100e6);  // the LSP wants 100 Mbit/s
    loose_route_to(c, "D");
    te_graph_for_chain(c, 10e6);  // the links offer 10
    REQUIRE(c.sc.run(sec(60)).has_value());

    Rsvp* a = c.sc.rsvp_of("A");
    REQUIRE(a != nullptr);
    CHECK_FALSE(c.sc.router("A").data->lsp_is_active(c.lsp_objid));
    for (const auto& ps : a->path_states()) CHECK(ps.explicit_route.hops.empty());
}

TEST_CASE("a strict configured hop still gets a loose L bit", "[rsvp][m18]") {
    // The strict arm of `rsvp_explicit_route_to_dest_get` does not call CSPF -- it builds a
    // one-element path vector holding the configured address (rsvp.pr.c:3929-3945) -- but it then
    // falls into the SAME insertion loop as the CSPF arms, and that loop ends in an unconditional
    // `next_er_hop->L = LOOSE_HOP` (:4034), "so that subsequent hops look up the routing table in
    // order to determine the outgoing interface, even if the next hop address is known"
    // (:4031-4033). The only other writer of `L` from a hop type, `rsvp_next_igp_hop_get`, sits
    // inside `#if 0` (:4336-:4470) and never runs. Finding M18.
    //
    // The fixtures configure strict hops by default (`MPLSC_Node_Specification_Strict`), so this
    // is the ordinary path, not a contrived one.
    Chain c(3);
    REQUIRE(c.sc.run(sec(60)).has_value());
    Rsvp* a = c.sc.rsvp_of("A");
    REQUIRE(a != nullptr);
    REQUIRE(a->path_states().size() == 1);
    const auto& hops = a->path_states().front().explicit_route.hops;
    REQUIRE_FALSE(hops.empty());
    for (const auto& h : hops) CHECK(h.L == r::LOOSE_HOP);
    // Not vacuous: this scenario takes the strict arm, which is the one that used to write 0.
    CHECK(c.sc.router("A").data->cspf_graph.empty());
}
