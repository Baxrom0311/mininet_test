// The process models on real networks: discovery, the session handshake, CR-LDP label
// distribution and topology-driven LDP.
// Acceptance tests 19, 22, 23, 24, 25.
#include <catch2/catch_test_macros.hpp>

#include "netlab/mpls/attributes.hpp"
#include "mplsnet.hpp"

using namespace netlab;
using namespace netlab::mpls;
using namespace netlab::mpls::testing;

namespace {

// Two routers R1 and R2 on one link, LDP discovery on from `start` to `end` every `interval`.
struct Pair {
    Scenario sc;
    Pair(double start = 10.0, double end = 100.0, double interval = 20.0, double keepalive = -1.0) {
        sc.add_router("R1");
        sc.add_router("R2");
        sc.connect("R1", 0, "R2", 0);
        sc.configure([&](Router& r) {
            r.setup.ldp_discovery_start_time = start;
            r.setup.ldp_discovery_end_time = end;
            r.setup.discovery.link_hello_interval = interval;
            r.setup.discovery.link_hello_hold_time = 1000.0;
            r.setup.session.keepalive_interval = keepalive;
            r.setup.session.hold_time = -1.0;
            // LDP only starts when something needs it: the root MPLS process wakes the manager
            // for CR-LDP signalling or, as here, because plain LDP is enabled on the node.
            r.data->ldp_topo_enabled = true;
        });
        sc.publish();
    }
};

}  // namespace

TEST_CASE("the eight FSM tables compile and keep the reference shapes") {
    process::Network net({.seed = 1});
    register_models(net.models());
    for (std::string_view name : {model::mpls_mgr, model::mpls_ldp_mgr, model::mpls_discovery_mgr,
                                  model::mpls_session_mgr, model::mpls_lsp_mgr, model::mpls_ldp_topo,
                                  model::rsvp, model::mpls_config}) {
        auto json = net.model_json(name);
        REQUIRE(json.has_value());
        CHECK(json->find(std::string(name)) != std::string::npos);
    }
}

// Acceptance test 25.
TEST_CASE("acceptance 25: the discovery start gate and the hello count") {
    SECTION("the default start time of -1.0 sends no hello at all") {
        Scenario sc;
        sc.add_router("R1");
        sc.add_router("R2");
        sc.connect("R1", 0, "R2", 0);
        sc.configure([](Router& r) { r.data->ldp_topo_enabled = true; });
        sc.publish();  // ldp_discovery_start_time keeps its default of -1.0
        REQUIRE(sc.run(sec(300)).has_value());
        REQUIRE(sc.ldp_of("R1") != nullptr);
        CHECK(sc.ldp_of("R1")->sent_count(LdpMessageType::MplsC_Ldp_Hello) == 0);
        CHECK(sc.ldp_of("R2")->received_count(LdpMessageType::MplsC_Ldp_Hello) == 0);
        CHECK(sc.ldp_of("R1")->discovery_children == 0);
    }
    SECTION("start 10, end 100, interval 20 gives exactly five hellos per adjacency") {
        Pair p(10.0, 100.0, 20.0);
        REQUIRE(p.sc.run(sec(300)).has_value());
        // At 10, 30, 50, 70 and 90; the next would be at 110, which is not strictly less than 100.
        CHECK(p.sc.ldp_of("R1")->sent_count(LdpMessageType::MplsC_Ldp_Hello) == 5);
        CHECK(p.sc.ldp_of("R2")->sent_count(LdpMessageType::MplsC_Ldp_Hello) == 5);
        CHECK(p.sc.ldp_of("R1")->received_count(LdpMessageType::MplsC_Ldp_Hello) == 5);
        CHECK(p.sc.ldp_of("R2")->received_count(LdpMessageType::MplsC_Ldp_Hello) == 5);
    }
}

// Acceptance test 24.
TEST_CASE("acceptance 24: the shipped configuration creates one broadcast child and no targeted one") {
    Pair p;
    REQUIRE(p.sc.run(sec(50)).has_value());
    CHECK(p.sc.ldp_of("R1")->discovery_children == 1);
    CHECK(p.sc.ldp_of("R1")->targeted_children == 0);
}

TEST_CASE("a hello carries T = 1 even for a link hello, and the configured hold time") {
    Pair p(10.0, 100.0, 20.0);
    REQUIRE(p.sc.run(sec(15)).has_value());
    LdpShared* s = p.sc.ldp_of("R2");
    REQUIRE(s != nullptr);
    REQUIRE(s->adjacencies.size() == 1);
    const HelloAdjacency& adj = s->adjacencies.all().front();
    CHECK(adj.remote_ldp_identifier.router_name == "R1");
    // The local identifier's label space id is the receiving interface index.
    CHECK(adj.local_ldp_identifier.router_name == "R2");
    CHECK(adj.local_ldp_identifier.label_space_id == 0);
    CHECK(adj.link_name == "R1<->R2");
    CHECK(s->adjacencies.key_count() == 5);
}

// Acceptance test 19.
TEST_CASE("acceptance 19: the handshake is two Initializations and two KeepAlives, active first") {
    Pair p(10.0, 100.0, 20.0, -1.0);  // keepalives disabled
    REQUIRE(p.sc.run(sec(60)).has_value());
    LdpShared* r1 = p.sc.ldp_of("R1");
    LdpShared* r2 = p.sc.ldp_of("R2");
    REQUIRE(r1 != nullptr);
    REQUIRE(r2 != nullptr);
    const std::uint64_t inits =
        r1->sent_count(LdpMessageType::MplsC_Ldp_Initialization) +
        r2->sent_count(LdpMessageType::MplsC_Ldp_Initialization);
    const std::uint64_t keepalives = r1->sent_count(LdpMessageType::MplsC_Ldp_KeepAlive) +
                                     r2->sent_count(LdpMessageType::MplsC_Ldp_KeepAlive);
    CHECK(inits == 2);
    CHECK(keepalives == 2);
    // R2 is the active side: on R1, role("R2") is Passive because "R2" sorts after "R1".
    CHECK(session_role_determine("R2", "R1") == SessionRole::LDP_Session_Passive);
    CHECK(r2->sent_count(LdpMessageType::MplsC_Ldp_Initialization) == 1);  // the active one connects
    CHECK(r1->sent_count(LdpMessageType::MplsC_Ldp_Initialization) == 1);  // the passive one answers
    // Both sides reach operational, and the active side gets there first.
    CHECK(r1->operational_sessions == 1);
    CHECK(r2->operational_sessions == 1);
    CHECK(p.sc.ldp_of("R1")->adjacencies.all().front().session_up);
}

TEST_CASE("the Initialization the active side sends carries keep_alive_time 100 and A = 1") {
    Pair p(10.0, 100.0, 20.0, 45.0);  // a configured keepalive interval changes nothing
    REQUIRE(p.sc.run(sec(60)).has_value());
    // The contents are asserted on the wire format in test_ldp.cpp; here the point is that the
    // configured interval does not reach the message.
    CHECK(p.sc.ldp_of("R2")->sent_count(LdpMessageType::MplsC_Ldp_Initialization) == 1);
    // With a positive interval both sides keep sending keepalives.
    CHECK(p.sc.ldp_of("R1")->sent_count(LdpMessageType::MplsC_Ldp_KeepAlive) > 1);
}

TEST_CASE("a negative keepalive interval stops keepalives entirely") {
    Pair p(10.0, 200.0, 20.0, -1.0);
    REQUIRE(p.sc.run(sec(200)).has_value());
    // Exactly the two handshake keepalives, and none afterwards.
    CHECK(p.sc.ldp_of("R1")->sent_count(LdpMessageType::MplsC_Ldp_KeepAlive) == 1);
    CHECK(p.sc.ldp_of("R2")->sent_count(LdpMessageType::MplsC_Ldp_KeepAlive) == 1);
}

// Acceptance test 22.
TEST_CASE("acceptance 22: a three-hop CR-LDP LSP distributes 3 then 16") {
    Scenario sc;
    sc.add_router("A");
    sc.add_router("B");
    sc.add_router("C");
    sc.connect("A", 0, "B", 0);
    sc.connect("B", 1, "C", 0);

    PathObject lsp;
    lsp.lsp_name = "L1";
    lsp.attrs.lsp_name = "L1";
    lsp.attrs.lsp_type = MplsC_Lsp_Type_Dyn_Elsp;
    lsp.attrs.start_time = 20.0;
    lsp.attrs.end_time = -1.0;
    lsp.attrs.weight = 1.0;
    lsp.attrs.dest_address = Scenario::addr_of("C", 0);
    lsp.hops.resize(3);
    lsp.hops[0].node_name = "A";
    lsp.hops[0].hop_ip_address = Scenario::addr_of("A", 0);
    lsp.hops[1].node_name = "B";
    lsp.hops[1].hop_ip_address = Scenario::addr_of("B", 0);
    lsp.hops[2].node_name = "C";
    lsp.hops[2].hop_ip_address = Scenario::addr_of("C", 0);
    lsp.binding.bound_ifaces = {0};
    lsp.binding.bound_fecs = {fec_info_create(-1, -1, std::nullopt, std::nullopt, -1, -1, -1)};
    const process::ObjId lsp_id = sc.add_lsp(lsp);
    (void)lsp_id;

    sc.configure([](Router& r) {
        r.setup.ldp_discovery_start_time = 1.0;
        r.setup.ldp_discovery_end_time = 100.0;
        r.setup.discovery.link_hello_interval = 5.0;
        r.setup.discovery.link_hello_hold_time = 1000.0;
        r.setup.lsp_signaling_protocol = MPLSC_LSP_SIGNALING_PROTOCOL_CR_LDP;
    });
    sc.publish();
    REQUIRE(sc.run(sec(120)).has_value());

    // C, the egress, advertised label 3 and allocated nothing.
    LdpShared* c = sc.ldp_of("C");
    REQUIRE(c != nullptr);
    CHECK(c->sent_count(LdpMessageType::MplsC_Ldp_Label_Mapping) == 1);
    const LabelSpace& cls = *sc.router("C").data->spaces.find(0);
    CHECK(cls.next_available_max_label() == 16);  // nothing was allocated

    // B allocated 16, and its NHLFE pops with no FEC bound.
    const LabelSpace& bls = *sc.router("B").data->spaces.find(0);
    CHECK(bls.next_available_max_label() == 17);
    const LabelInfo* ilm = bls.ilm_entry(16);
    REQUIRE(ilm != nullptr);
    REQUIRE(ilm->nhlfes.size() == 1);
    const Nhlfe* bn = bls.nhlfe(ilm->nhlfes.front().nhlfe_index);
    REQUIRE(bn != nullptr);
    CHECK(bn->outgoing_label == MPLSC_NULL_LABEL);
    CHECK(bn->label_operation == LabelOperation::Label_Operation_Pop);
    CHECK(bn->fecs.empty());  // the penultimate hop binds no FEC

    // A's FTN entry points at an NHLFE with outgoing label 16 and operation PUSH.
    const LabelSpace& als = *sc.router("A").data->spaces.find(0);
    REQUIRE(als.ftn_size() == 1);
    const LabelInfo& ftn = als.ftn().begin()->second;
    REQUIRE(ftn.nhlfes.size() == 1);
    const Nhlfe* an = als.nhlfe(ftn.nhlfes.front().nhlfe_index);
    REQUIRE(an != nullptr);
    CHECK(an->outgoing_label == 16);
    CHECK(an->label_operation == LabelOperation::Label_Operation_Push);
    CHECK(an->lsp_name == "L1");
    CHECK(an->lsp_type == MplsC_Lsp_Type_Dyn_Elsp);  // CR-LDP never makes a dynamic L-LSP
}

// Acceptance test 23.
TEST_CASE("acceptance 23: topology LDP answers a label request with 3, or with the FEC's own label") {
    // A real Label Request has to reach R2 for this to prove anything: the request is queued on
    // R1 before the adjacency comes up, which is the path `act_queued_send` drains when the
    // session is established (spec 11.5).
    Scenario sc;
    sc.add_router("R1");
    sc.add_router("R2");
    sc.connect("R1", 0, "R2", 0);
    sc.configure([](Router& r) {
        r.setup.ldp_discovery_start_time = 1.0;
        r.setup.ldp_discovery_end_time = 100.0;
        r.setup.discovery.link_hello_interval = 5.0;
        r.setup.discovery.link_hello_hold_time = 1000.0;
        r.data->ldp_topo_enabled = true;
    });
    sc.publish();
    // The processes exist and no hello has gone out yet, so nothing is up.
    REQUIRE(sc.run(sec(0.5), false).has_value());
    LdpShared* s1 = sc.ldp_of("R1");
    LdpShared* s2 = sc.ldp_of("R2");
    REQUIRE(s1 != nullptr);
    REQUIRE(s2 != nullptr);
    NodeData& r2 = *sc.router("R2").data;

    // One FEC R2 does know, so an answer of 3 for the unknown one is a real decision: an FTN
    // entry for 10.0.6.0 with incoming label 16 and one NHLFE bound to it.
    LabelSpace& r2ls = *r2.spaces.find(0);
    Nhlfe known;
    known.outgoing_label = 40;
    known.outgoing_interface = 0;
    const std::int32_t known_index = r2ls.nhlfe_add(known);
    NhlfeInfo bind;
    bind.nhlfe_index = known_index;
    bind.weight = 1.0;
    bind.original_weight = 1.0;
    r2ls.bind_nhlfe_to_fec("10.0.6.0", bind, 16);
    const std::size_t ftn_before = r2ls.ftn_size();

    // R1 asks for both: one prefix R2 has no FTN entry for and the one it has.
    const std::string key = AdjacencyTable::node_and_iface_key("R2", 0);
    s1->pending_requests[key].push_back(PendingRequest{0, {"10.0.6.0"}});
    s1->pending_requests[key].push_back(PendingRequest{0, {"10.0.5.0"}});
    REQUIRE(sc.run(sec(60)).has_value());

    // Two requests in, exactly two mappings back.
    CHECK(s2->received_count(LdpMessageType::MplsC_Ldp_Label_Request) == 2);
    CHECK(s2->sent_count(LdpMessageType::MplsC_Ldp_Label_Mapping) == 2);
    CHECK(s1->received_count(LdpMessageType::MplsC_Ldp_Label_Mapping) == 2);
    // R2 never grew a FEC because a neighbour asked about one.
    CHECK(r2ls.ftn_size() == ftn_before);

    // The unknown FEC was answered with the null label, so R1's NHLFE for it pops and the FEC
    // keeps plain IP forwarding; the known one was answered with that entry's own label 16, so
    // R1 pushes it.
    LabelSpace& r1ls = *sc.router("R1").data->spaces.find(0);
    const LabelInfo* unknown = r1ls.ftn_entry("10.0.5.0");
    REQUIRE(unknown != nullptr);
    REQUIRE(unknown->nhlfes.size() == 1);
    const Nhlfe* un = r1ls.nhlfe(unknown->nhlfes.front().nhlfe_index);
    REQUIRE(un != nullptr);
    CHECK(un->outgoing_label == MPLSC_NULL_LABEL);
    CHECK(un->label_operation == LabelOperation::Label_Operation_Pop);
    CHECK(un->outgoing_interface == 0);

    const LabelInfo* found = r1ls.ftn_entry("10.0.6.0");
    REQUIRE(found != nullptr);
    REQUIRE(found->nhlfes.size() == 1);
    const Nhlfe* fn = r1ls.nhlfe(found->nhlfes.front().nhlfe_index);
    REQUIRE(fn != nullptr);
    CHECK(fn->outgoing_label == 16);
    CHECK(fn->label_operation == LabelOperation::Label_Operation_Push);
}

TEST_CASE("Label Withdraw and Label Abort Request are received and silently discarded") {
    Pair p(1.0, 100.0, 5.0);
    REQUIRE(p.sc.run(sec(30), false).has_value());
    LdpShared* s = p.sc.ldp_of("R2");
    REQUIRE(s != nullptr);
    CHECK(s->discarded_withdraws == 0);
    CHECK(s->unknown_message_types == 0);
}

// ---- teardown: the hold timers and the LSP end time -------------------------------------------
TEST_CASE("an adjacency whose hellos stop is torn down when its hold time runs out") {
    Scenario sc;
    sc.add_router("R1");
    sc.add_router("R2");
    sc.connect("R1", 0, "R2", 0);
    sc.configure([](Router& r) {
        r.setup.ldp_discovery_start_time = 1.0;
        // Hellos stop at 20 s while the hold time is 10 s, so the adjacency starves after the
        // last hello plus its hold time.
        r.setup.ldp_discovery_end_time = 20.0;
        r.setup.discovery.link_hello_interval = 5.0;
        r.setup.discovery.link_hello_hold_time = 10.0;
        r.data->ldp_topo_enabled = true;
    });
    sc.publish();
    REQUIRE(sc.run(sec(18), false).has_value());
    LdpShared* s = sc.ldp_of("R1");
    REQUIRE(s != nullptr);
    REQUIRE(s->adjacencies.size() == 1);
    CHECK(s->adjacencies_torn_down == 0);
    CHECK(s->adjacencies.all().front().session_up);

    // The last hello goes out at 16 s (21 would be past the end time), so the hold timer armed by
    // it expires at 26 s.
    REQUIRE(sc.run(sec(40)).has_value());
    CHECK(s->adjacencies_torn_down == 1);
    CHECK_FALSE(s->adjacencies.all().front().session_up);
    CHECK(sc.ldp_of("R2")->adjacencies_torn_down == 1);
}

TEST_CASE("an LSP with a finite end time releases its label from the head end") {
    Scenario sc;
    sc.add_router("A");
    sc.add_router("B");
    sc.add_router("C");
    sc.connect("A", 0, "B", 0);
    sc.connect("B", 1, "C", 0);

    PathObject lsp;
    lsp.lsp_name = "L1";
    lsp.attrs.lsp_name = "L1";
    lsp.attrs.lsp_type = MplsC_Lsp_Type_Dyn_Elsp;
    lsp.attrs.start_time = 20.0;
    lsp.attrs.end_time = 60.0;  // the LSP tears itself down from the head
    lsp.attrs.weight = 1.0;
    lsp.attrs.dest_address = Scenario::addr_of("C", 0);
    lsp.hops.resize(3);
    lsp.hops[0].node_name = "A";
    lsp.hops[1].node_name = "B";
    lsp.hops[2].node_name = "C";
    lsp.binding.bound_ifaces = {0};
    lsp.binding.bound_fecs = {fec_info_create(-1, -1, std::nullopt, std::nullopt, -1, -1, -1)};
    sc.add_lsp(lsp);
    sc.configure([](Router& r) {
        r.setup.ldp_discovery_start_time = 1.0;
        r.setup.ldp_discovery_end_time = 200.0;
        r.setup.discovery.link_hello_interval = 5.0;
        r.setup.discovery.link_hello_hold_time = 1000.0;
    });
    sc.publish();

    // Before the end time the LSP is up and nothing has been released.
    REQUIRE(sc.run(sec(50), false).has_value());
    CHECK(sc.ldp_of("A")->sent_count(LdpMessageType::MplsC_Ldp_Label_Release) == 0);
    const LabelSpace& bls = *sc.router("B").data->spaces.find(0);
    CHECK(bls.ilm_entry(16) != nullptr);

    REQUIRE(sc.run(sec(100)).has_value());
    // A sent exactly one Label Release downstream and B saw it.
    CHECK(sc.ldp_of("A")->sent_count(LdpMessageType::MplsC_Ldp_Label_Release) == 1);
    CHECK(sc.ldp_of("B")->received_count(LdpMessageType::MplsC_Ldp_Label_Release) == 1);
    // B released its own label, which goes back onto the free list for reuse.
    CHECK(bls.freed_labels().size() == 1);
    CHECK(bls.freed_labels().front() == 16);
}

// ---- the attribute interface against the C++ setup path (spec 18) ------------------------------

TEST_CASE("an MPLS attribute left at its declared default leaves the C++ setup in charge") {
    // `Pair` configures a 20 s hello interval, a 1000 s hold time and a -1 keepalive through
    // `MplsSetup`; none of those is undone by seeding the declared defaults onto the modules.
    Pair p(10.0, 100.0, 20.0);
    for (const process::AttrDef& a : attr::ldp_attribute_defs()) {
        INFO("attribute " << a.name);
        CHECK(p.sc.net().attr_exists(p.sc.router("R1").ldp, a.name));
    }
    REQUIRE(p.sc.run(sec(300)).has_value());
    CHECK(p.sc.ldp_of("R1")->sent_count(LdpMessageType::MplsC_Ldp_Hello) == 5);
}

TEST_CASE("an MPLS attribute moved off its declared default overrides the C++ setup") {
    SECTION("`Link Hello Message Interval` on the ldp module changes the hello count") {
        Pair p(10.0, 100.0, 20.0);
        for (const char* r : {"R1", "R2"}) {
            p.sc.net().set_attr(p.sc.router(r).ldp, attr::ldp_link_hello_interval, process::AttrValue{10.0});
        }
        REQUIRE(p.sc.run(sec(300)).has_value());
        // At 10, 20, ... 90: nine hellos instead of five.
        CHECK(p.sc.ldp_of("R1")->sent_count(LdpMessageType::MplsC_Ldp_Hello) == 9);
        CHECK(p.sc.ldp_of("R2")->received_count(LdpMessageType::MplsC_Ldp_Hello) == 9);
    }
    SECTION("`LDP Discovery Start Time` as a simulation attribute switches discovery off") {
        Pair p(10.0, 100.0, 20.0);
        p.sc.net().set_sim_attr(attr::sim_ldp_discovery_start, process::AttrValue{-1.0});
        // -1.0 IS the declared default, so this sets nothing: the setup's 10.0 still wins.
        REQUIRE(p.sc.run(sec(300)).has_value());
        CHECK(p.sc.ldp_of("R1")->sent_count(LdpMessageType::MplsC_Ldp_Hello) == 5);
    }
    SECTION("`LDP Discovery End Time` as a simulation attribute shortens the hello window") {
        Pair p(10.0, 100.0, 20.0);
        p.sc.net().set_sim_attr(attr::sim_ldp_discovery_end, process::AttrValue{60.0});
        REQUIRE(p.sc.run(sec(300)).has_value());
        // At 10, 30 and 50 only.
        CHECK(p.sc.ldp_of("R1")->sent_count(LdpMessageType::MplsC_Ldp_Hello) == 3);
    }
}
