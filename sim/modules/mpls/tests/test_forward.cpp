// The forwarding plane: the push/pop/swap arithmetic, the TTL rules, the packet size per label
// and the four decisions of spec-mpls.md section 3.3.
// Acceptance tests 6, 7, 8, 9, 10, 11, 12.
#include <catch2/catch_test_macros.hpp>

#include "netlab/ip/types.hpp"

#include "mplsfix.hpp"

using namespace netlab;
using namespace netlab::mpls;
using namespace netlab::mpls::testing;

namespace {

NhlfeInfo binding(std::int32_t index, double weight = 1.0, std::string lsp = "L1") {
    NhlfeInfo i;
    i.nhlfe_index = index;
    i.weight = weight;
    i.original_weight = weight;
    i.lsp_name = std::move(lsp);
    return i;
}

LabelStackEntry entry(std::int32_t label, std::int32_t ttl, std::int32_t exp = 0) {
    LabelStackEntry e;
    e.label = label;
    e.ttl = ttl;
    e.exp = exp;
    return e;
}

}  // namespace

TEST_CASE("the shim header round-trips and is 32 bits per entry") {
    Bench b;
    const LabelStack stack{entry(16, 64, 5), entry(100, 30, 2), entry(1048575, 1, 7)};
    packet::Packet pk = b.labelled(stack, 1000);
    CHECK(shim_present(pk));
    CHECK(shim_depth(pk) == 3);
    CHECK(pk.size_bits() == 1000 + 96);
    const LabelStack back = shim_get(pk);
    REQUIRE(back.size() == 3);
    for (std::size_t i = 0; i < 3; ++i) {
        CHECK(back[i].label == stack[i].label);
        CHECK(back[i].ttl == stack[i].ttl);
        CHECK(back[i].exp == stack[i].exp);
    }
    CHECK(shim_remove(pk));
    CHECK_FALSE(shim_present(pk));
    CHECK(pk.size_bits() == 1000);
}

// Acceptance test 8.
TEST_CASE("acceptance 8: a datagram gains exactly 32 bits per label") {
    Bench b;
    const std::int32_t n1 = b.add_nhlfe(16, 1);
    b.ls().bind_nhlfe_to_fec("f", binding(n1));
    DgramView dg;
    dg.ttl = 64;
    Invocation inv;
    inv.intf_recvd_index = 0;
    inv.mpls_fec_name = "f";

    packet::Packet pk = b.datagram(1000);
    REQUIRE(pk.size_bits() == 1000);
    ForwardResult r = packet_process(b.nd, b.host, std::move(pk), inv, dg);
    REQUIRE(r.outcome == Outcome::ForwardedToInterface);
    REQUIRE(b.host.sent.size() == 1);
    CHECK(b.host.sent[0].pk.size_bits() == 1032);

    // A second push onto the same packet adds another 32 bits, a pop takes them away again.
    const std::int32_t n2 = b.add_nhlfe(17, 1, "L2");
    b.ls().bind_nhlfe_to_label(16, binding(n2, 1.0, "L2"));
    packet::Packet again = std::move(b.host.sent[0].pk);
    b.host.sent.clear();
    LabelStack st = shim_get(again);
    st.insert(st.begin(), entry(99, 10));
    shim_set(again, st);
    CHECK(again.size_bits() == 1064);
    st.erase(st.begin());
    shim_set(again, st);
    CHECK(again.size_bits() == 1032);
}

// Acceptance test 6.
TEST_CASE("acceptance 6: a pop through a three-label stack moves the TTL down by one") {
    Bench b;
    const std::int32_t n = b.add_nhlfe(MPLSC_NULL_LABEL, 1);  // outgoing label 3 means pop
    b.ls().bind_nhlfe_to_label(16, binding(n));
    DgramView dg;
    dg.ttl = 64;
    Invocation inv;
    inv.intf_recvd_index = 0;

    packet::Packet pk = b.labelled({entry(16, 10), entry(50, 11), entry(60, 12)});
    ForwardResult r = packet_process(b.nd, b.host, std::move(pk), inv, dg);
    REQUIRE(r.outcome == Outcome::ForwardedToInterface);
    CHECK(r.operation == LabelOperation::Label_Operation_Pop);
    REQUIRE(b.host.sent.size() == 1);
    const LabelStack out = shim_get(b.host.sent[0].pk);
    REQUIRE(out.size() == 2);
    CHECK(out[0].ttl == 9);   // temp_ttl (10) written into the new top, then decremented once
    CHECK(out[1].ttl == 12);  // the entry below is untouched
    CHECK(dg.ttl == 64);      // the IP TTL is not touched while labels remain
}

// Acceptance test 7.
TEST_CASE("acceptance 7: the emptying pop does not decrement, but still drops at 1") {
    {
        Bench b;
        const std::int32_t n = b.add_nhlfe(MPLSC_NULL_LABEL, 1);
        b.ls().bind_nhlfe_to_label(16, binding(n));
        DgramView dg;
        dg.ttl = 64;
        Invocation inv;
        inv.intf_recvd_index = 0;
        ForwardResult r = packet_process(b.nd, b.host, b.labelled({entry(16, 10)}), inv, dg);
        REQUIRE(r.outcome == Outcome::ForwardedToInterface);
        CHECK(dg.ttl == 10);  // the label's undecremented TTL, not 9
        REQUIRE(b.host.sent.size() == 1);
        CHECK_FALSE(shim_present(b.host.sent[0].pk));
    }
    {
        Bench b;
        const std::int32_t n = b.add_nhlfe(MPLSC_NULL_LABEL, 1);
        b.ls().bind_nhlfe_to_label(16, binding(n));
        DgramView dg;
        dg.ttl = 64;
        Invocation inv;
        inv.intf_recvd_index = 0;
        ForwardResult r = packet_process(b.nd, b.host, b.labelled({entry(16, 1)}), inv, dg);
        CHECK(r.outcome == Outcome::Dropped);
        CHECK(r.drop_reason == kDropRoutingLoop);
        CHECK(b.host.sent.empty());
        CHECK(b.nd.ttl_drops == 1);
    }
}

// Acceptance test 9.
TEST_CASE("acceptance 9: a push onto an existing stack inherits the label TTL") {
    Bench b;
    // A labelled arrival the node swaps would not push; the push onto an existing stack happens
    // at a point of local repair, so drive the push through a bypass-free ingress FEC whose
    // packet already carries a stack.
    const std::int32_t n = b.add_nhlfe(200, 1);
    b.ls().bind_nhlfe_to_label(16, binding(n));
    DgramView dg;
    dg.ttl = 64;
    Invocation inv;
    inv.intf_recvd_index = 0;

    // Mark the ILM's NHLFE dead and give it a live bypass, which is the one path that pushes
    // onto an existing stack (spec 22.3).
    b.use_paths();
    PathObject bypass;
    bypass.lsp_name = "BP";
    bypass.attrs.lsp_name = "BP";
    bypass.hops = {StaticHopInfo{}, StaticHopInfo{}};
    bypass.hops[0].node_name = "R1";
    bypass.hops[1].node_name = "R3";
    // Whether an LSP's mappings are up is what THIS node learned, so it lives in the node's own
    // runtime record and not in the path object every node of the scenario shares.
    b.nd.lsp_rt(b.paths().add(bypass)).lsp_active = true;
    PathObject primary;
    primary.lsp_name = "L1";
    primary.attrs.lsp_name = "L1";
    primary.hops = {StaticHopInfo{}, StaticHopInfo{}, StaticHopInfo{}};
    primary.hops[0].node_name = "R1";
    primary.hops[1].node_name = "R2";
    primary.hops[2].node_name = "R3";
    primary.hops[2].recorded_in_label = 77;
    b.paths().add(primary);

    const std::int32_t bp = b.add_nhlfe(500, 2, "BP");
    b.ls().nhlfe(n)->lsp_status = false;
    b.ls().nhlfe(n)->bypass_tunnel_name = "BP";
    b.ls().nhlfe(n)->bypass_nhlfe_index = bp;

    ForwardResult r = packet_process(b.nd, b.host, b.labelled({entry(16, 7)}), inv, dg);
    REQUIRE(r.outcome == Outcome::ForwardedToInterface);
    CHECK(r.operation == LabelOperation::Label_Operation_Push);
    CHECK(r.bypass_used);
    const LabelStack out = shim_get(b.host.sent[0].pk);
    REQUIRE(out.size() == 2);
    CHECK(out[0].label == 500);
    CHECK(out[0].ttl == 6);   // inherited from the entry that was on top, then decremented
    CHECK(out[1].ttl == 7);   // the entry below is unchanged
    CHECK(out[1].label == 77);  // rewritten to the label the protected LSP recorded
    CHECK(dg.ttl == 64);
}

// Acceptance test 10.
TEST_CASE("acceptance 10: a swap does not touch the IP TTL") {
    Bench b;
    const std::int32_t n = b.add_nhlfe(200, 1);
    b.ls().bind_nhlfe_to_label(16, binding(n));
    DgramView dg;
    dg.ttl = 64;
    Invocation inv;
    inv.intf_recvd_index = 0;
    ForwardResult r = packet_process(b.nd, b.host, b.labelled({entry(16, 5)}), inv, dg);
    REQUIRE(r.outcome == Outcome::ForwardedToInterface);
    CHECK(r.operation == LabelOperation::Label_Operation_Swap);
    const LabelStack out = shim_get(b.host.sent[0].pk);
    REQUIRE(out.size() == 1);
    CHECK(out[0].label == 200);
    CHECK(out[0].ttl == 4);
    CHECK(dg.ttl == 64);
}

// Acceptance test 11.
TEST_CASE("acceptance 11: an unknown top label is popped, not dropped") {
    {
        Bench b;
        const std::int32_t n = b.add_nhlfe(200, 1);
        b.ls().bind_nhlfe_to_label(18, binding(n));  // only the third label is known
        DgramView dg;
        dg.ttl = 64;
        Invocation inv;
        inv.intf_recvd_index = 0;
        ForwardResult r =
            packet_process(b.nd, b.host, b.labelled({entry(900, 20), entry(901, 21), entry(18, 22)}), inv, dg);
        REQUIRE(r.outcome == Outcome::ForwardedToInterface);
        CHECK(r.unknown_labels_popped == 2);
        const LabelStack out = shim_get(b.host.sent[0].pk);
        REQUIRE(out.size() == 1);
        CHECK(out[0].label == 200);
        CHECK(b.nd.unknown_labels_popped == 2);
    }
    {
        Bench b;
        DgramView dg;
        dg.ttl = 64;
        Invocation inv;
        inv.intf_recvd_index = 0;
        ForwardResult r = packet_process(b.nd, b.host, b.labelled({entry(900, 20)}), inv, dg);
        CHECK(r.outcome == Outcome::DeliveredToIp);
        CHECK(r.unknown_labels_popped == 0);
        CHECK(b.host.drops.empty());
        CHECK(b.nd.delivered_to_ip == 1);
    }
}

// Acceptance test 12.
TEST_CASE("acceptance 12: an ingress FEC whose NHLFE carries label 3 pops") {
    Bench b;
    const std::int32_t n = b.add_nhlfe(MPLSC_NULL_LABEL, 1);
    b.ls().bind_nhlfe_to_fec("f", binding(n));
    DgramView dg;
    dg.ttl = 64;
    Invocation inv;
    inv.intf_recvd_index = 0;
    inv.mpls_fec_name = "f";
    ForwardResult r = packet_process(b.nd, b.host, b.datagram(1000), inv, dg);
    REQUIRE(r.outcome == Outcome::ForwardedToInterface);
    CHECK(r.operation == LabelOperation::Label_Operation_Pop);
    REQUIRE(b.host.sent.size() == 1);
    CHECK_FALSE(shim_present(b.host.sent[0].pk));
    CHECK(b.host.sent[0].pk.size_bits() == 1000);
}

TEST_CASE("an unlabelled arrival with no FEC goes back to IP on the stream it came in on") {
    Bench b;
    DgramView dg;
    dg.ttl = 64;
    Invocation inv;
    inv.intf_recvd_index = 0;
    inv.instrm = 3;
    ForwardResult r = packet_process(b.nd, b.host, b.datagram(800), inv, dg);
    CHECK(r.outcome == Outcome::DeliveredToIp);
    REQUIRE(b.host.to_ip_strm.size() == 1);
    CHECK(b.host.to_ip_strm[0] == 3);
}

TEST_CASE("an unlabelled arrival whose FEC has no NHLFE is dropped with the model's reason") {
    Bench b;
    b.ls().bind_nhlfe_to_fec("f", binding(NHLFE_INDEX_NOT_SET));
    DgramView dg;
    dg.ttl = 64;
    Invocation inv;
    inv.intf_recvd_index = 0;
    inv.mpls_fec_name = "f";
    // An FTN entry whose only binding is invalid still selects it, so remove the binding to get
    // the "no NHLFE" case the model drops on.
    b.ls().ftn_entry("f")->nhlfes.clear();
    ForwardResult r = packet_process(b.nd, b.host, b.datagram(800), inv, dg);
    CHECK(r.outcome == Outcome::Dropped);
    CHECK(r.drop_reason == kDropNoNhlfe);
    REQUIRE(b.host.drops.size() == 1);
    CHECK(b.host.drops[0].reason == "Dropped by MPLS (no NHLFE for FEC)");
    CHECK(b.nd.no_nhlfe_drops == 1);
}

TEST_CASE("the Null0 pseudo-interface discards with the model's reason") {
    Bench b;
    // The ip module's own constant, because IP is what writes the sentinel onto a next hop: a
    // private copy of it in this module could (and did) hold a different value, so the discard
    // never fired on a real Null0 hop (spec 3.5).
    const std::int32_t n = b.add_nhlfe(16, ip::kIfaceNull0);
    b.ls().bind_nhlfe_to_fec("f", binding(n));
    DgramView dg;
    dg.ttl = 64;
    Invocation inv;
    inv.intf_recvd_index = 0;
    inv.mpls_fec_name = "f";
    ForwardResult r = packet_process(b.nd, b.host, b.datagram(800), inv, dg);
    CHECK(r.outcome == Outcome::Dropped);
    CHECK(r.drop_reason == kDropNull0);
    CHECK(b.nd.null0_drops == 1);
}

TEST_CASE("a pop whose NHLFE has no outgoing interface hands the packet back to IP") {
    Bench b;
    const std::int32_t n = b.add_nhlfe(MPLSC_NULL_LABEL, kNoOutgoingInterface);
    b.ls().bind_nhlfe_to_label(16, binding(n));
    DgramView dg;
    dg.ttl = 64;
    Invocation inv;
    inv.intf_recvd_index = 0;
    inv.instrm = 2;
    ForwardResult r = packet_process(b.nd, b.host, b.labelled({entry(16, 20)}), inv, dg);
    CHECK(r.outcome == Outcome::DeliveredToIp);
    CHECK(dg.ttl == 20);
    REQUIRE(b.host.to_ip.size() == 1);
    CHECK_FALSE(shim_present(b.host.to_ip[0]));
}

TEST_CASE("the push writes the ingress statistics and the pop the egress ones with the delay") {
    Bench b;
    const std::int32_t ing = b.add_nhlfe(16, 1);
    b.ls().bind_nhlfe_to_fec("f", binding(ing));
    DgramView dg;
    dg.ttl = 64;
    Invocation inv;
    inv.intf_recvd_index = 0;
    inv.mpls_fec_name = "f";
    b.host.set_now(SimTime::from_seconds(1.0));
    ForwardResult r = packet_process(b.nd, b.host, b.datagram(1000), inv, dg);
    REQUIRE(r.outcome == Outcome::ForwardedToInterface);
    CHECK(b.host.in_pkts == 1);
    CHECK(b.host.in_bits == 1032);
    CHECK(b.host.out_pkts == 0);

    // The same packet reaches the egress 20 ms later.
    packet::Packet labelled = std::move(b.host.sent[0].pk);
    b.host.sent.clear();
    Bench e;
    const std::int32_t eg = e.add_nhlfe(MPLSC_NULL_LABEL, 1);
    e.ls().bind_nhlfe_to_label(16, binding(eg));
    e.host.set_now(SimTime::from_seconds(1.02));
    DgramView edg;
    edg.ttl = 64;
    ForwardResult er = packet_process(e.nd, e.host, std::move(labelled), inv, edg);
    REQUIRE(er.outcome == Outcome::ForwardedToInterface);
    CHECK(e.host.out_pkts == 1);
    CHECK(e.host.last_out_delay == SimTime::from_seconds(0.02));
}

TEST_CASE("the EXP bits come from the traffic class through the chosen map") {
    Bench b;
    const std::int32_t n = b.add_nhlfe(16, 1);
    b.ls().bind_nhlfe_to_fec("f", binding(n));
    DgramView dg;
    dg.ttl = 64;
    dg.tos = phb_from_psc_and_drop_class(5, 0);
    Invocation inv;
    inv.intf_recvd_index = 0;
    inv.mpls_fec_name = "f";
    ForwardResult r = packet_process(b.nd, b.host, b.datagram(1000), inv, dg);
    REQUIRE(r.outcome == Outcome::ForwardedToInterface);
    CHECK(shim_get(b.host.sent[0].pk)[0].exp == 5);

    // A per-LSP map overrides the node map for that hop.
    Bench c;
    const std::int32_t m = c.add_nhlfe(16, 1);
    c.ls().nhlfe(m)->exp_to_phb = ExpPhbMap{{{phb_from_psc_and_drop_class(5, 0), 1}}};
    c.ls().bind_nhlfe_to_fec("f", binding(m));
    DgramView cdg;
    cdg.ttl = 64;
    cdg.tos = phb_from_psc_and_drop_class(5, 0);
    ForwardResult cr = packet_process(c.nd, c.host, c.datagram(1000), inv, cdg);
    REQUIRE(cr.outcome == Outcome::ForwardedToInterface);
    CHECK(shim_get(c.host.sent[0].pk)[0].exp == 1);
}

TEST_CASE("a push onto an empty stack with the 6PE flag pushes the IPv6 bottom label first") {
    Bench b;
    const std::int32_t n = b.add_nhlfe(16, 1);
    b.ls().bind_nhlfe_to_fec("f", binding(n));
    DgramView dg;
    dg.ttl = 64;
    dg.ipv6_payload = true;
    Invocation inv;
    inv.intf_recvd_index = 0;
    inv.mpls_fec_name = "f";
    ForwardResult r = packet_process(b.nd, b.host, b.datagram(1000), inv, dg);
    REQUIRE(r.outcome == Outcome::ForwardedToInterface);
    const LabelStack out = shim_get(b.host.sent[0].pk);
    REQUIRE(out.size() == 2);
    CHECK(out[0].label == 16);
    CHECK(out[1].label == MPLSC_IPV6_LABEL);
    CHECK(out[1].ttl == 64);  // the bottom label takes the IP TTL undecremented
    CHECK(out[0].ttl == 63);  // the pushed label inherits it and decrements
}

TEST_CASE("a traffic trunk that discards an out-of-profile packet stops it") {
    Bench b;
    const std::int32_t n = b.add_nhlfe(16, 1);
    b.ls().bind_nhlfe_to_fec("f", binding(n));
    TrafficTrunk t =
        traffic_trunk_info_create("t", 46, 2000.0, 2000.0, 1500.0, TcAction::MplsC_TC_Action_Discard);
    t.profile.peak_burst_size = 1500.0;
    b.ls().ftn_entry("f")->trunk = traffic_trunk_activate(t, SimTime{});
    DgramView dg;
    dg.ttl = 64;
    Invocation inv;
    inv.intf_recvd_index = 0;
    inv.mpls_fec_name = "f";
    // The first 1000-bit datagram conforms; the second does not (the bucket holds 500 bits).
    REQUIRE(packet_process(b.nd, b.host, b.datagram(1000), inv, dg).outcome == Outcome::ForwardedToInterface);
    ForwardResult r = packet_process(b.nd, b.host, b.datagram(1000), inv, dg);
    CHECK(r.outcome == Outcome::Dropped);
    CHECK(b.nd.trunk_drops == 1);
    // The trunk's class is what the conforming packet carried, not the datagram's ToS.
    CHECK(b.host.sent[0].traffic_class == 46);
}

TEST_CASE("a shaped verdict falls through to transmit") {
    Bench b;
    const std::int32_t n = b.add_nhlfe(16, 1);
    b.ls().bind_nhlfe_to_fec("f", binding(n));
    TrafficTrunk t = traffic_trunk_info_create("t", 46, 10.0, 10.0, 10.0, TcAction::MplsC_TC_Action_Shape);
    t.profile.peak_burst_size = 10.0;
    b.ls().ftn_entry("f")->trunk = traffic_trunk_activate(t, SimTime{});
    DgramView dg;
    dg.ttl = 64;
    Invocation inv;
    inv.intf_recvd_index = 0;
    inv.mpls_fec_name = "f";
    CHECK(packet_process(b.nd, b.host, b.datagram(1000), inv, dg).outcome == Outcome::ForwardedToInterface);
    CHECK(b.nd.trunk_drops == 0);
}

TEST_CASE("a dead LSP with no usable bypass hands the packet back to IP") {
    Bench b;
    const std::int32_t n = b.add_nhlfe(200, 1);
    b.ls().bind_nhlfe_to_label(16, binding(n));
    b.ls().nhlfe(n)->lsp_status = false;
    DgramView dg;
    dg.ttl = 64;
    Invocation inv;
    inv.intf_recvd_index = 0;
    ForwardResult r = packet_process(b.nd, b.host, b.labelled({entry(16, 20)}), inv, dg);
    CHECK(r.outcome == Outcome::DeliveredToIp);
    CHECK(b.nd.bypass_switches == 0);
}

TEST_CASE("a bypass whose own LSP is inactive is not used") {
    Bench b;
    b.use_paths();
    PathObject bypass;
    bypass.lsp_name = "BP";
    bypass.attrs.lsp_name = "BP";
    bypass.hops = {StaticHopInfo{}};
    bypass.hops[0].node_name = "R3";
    b.nd.lsp_rt(b.paths().add(bypass)).lsp_active = false;  // the bypass itself is down
    
    const std::int32_t n = b.add_nhlfe(200, 1);
    const std::int32_t bp = b.add_nhlfe(500, 2, "BP");
    b.ls().bind_nhlfe_to_label(16, binding(n));
    b.ls().nhlfe(n)->lsp_status = false;
    b.ls().nhlfe(n)->bypass_tunnel_name = "BP";
    b.ls().nhlfe(n)->bypass_nhlfe_index = bp;
    DgramView dg;
    dg.ttl = 64;
    Invocation inv;
    inv.intf_recvd_index = 0;
    ForwardResult r = packet_process(b.nd, b.host, b.labelled({entry(16, 20)}), inv, dg);
    CHECK(r.outcome == Outcome::DeliveredToIp);
    CHECK(b.nd.bypass_switches == 0);
}
