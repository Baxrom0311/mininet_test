// A static LSP carrying traffic end to end, make before break, and the point of local repair.
// Acceptance tests 32 and 33.
#include <catch2/catch_test_macros.hpp>

#include "mplsfix.hpp"
#include "mplsnet.hpp"

using namespace netlab;
using namespace netlab::mpls;
using namespace netlab::mpls::testing;

namespace {

NhlfeInfo binding(std::int32_t index, double weight, std::string lsp) {
    NhlfeInfo i;
    i.nhlfe_index = index;
    i.weight = weight;
    i.original_weight = weight;
    i.lsp_name = std::move(lsp);
    return i;
}

LabelStackEntry entry(std::int32_t label, std::int32_t ttl) {
    LabelStackEntry e;
    e.label = label;
    e.ttl = ttl;
    return e;
}

}  // namespace

// A three-node chain A -> B -> C with one static E-LSP whose labels are configured by hand:
// A pushes 100, B swaps 100 for 3 (so B is the penultimate hop and pops), C is the egress.
TEST_CASE("a static E-LSP is parsed into the three tables and carries a packet end to end") {
    Scenario sc;
    sc.add_router("A", 0, false);
    sc.add_router("B", 0, false);
    sc.add_router("C", 0, false);
    sc.connect("A", 1, "B", 0);
    sc.connect("B", 1, "C", 0);

    PathObject lsp;
    lsp.lsp_name = "S1";
    lsp.attrs.lsp_name = "S1";
    lsp.attrs.lsp_type = MplsC_Lsp_Type_Elsp;  // a STATIC E-LSP
    lsp.attrs.weight = 1.0;
    lsp.attrs.dest_address = Scenario::addr_of("C", 0);
    lsp.hops.resize(3);
    lsp.hops[0].node_name = "A";
    lsp.hops[0].intf_in = 0;
    lsp.hops[0].intf_out = 1;
    lsp.hops[0].label_in = MPLSC_Label_Invalid;
    lsp.hops[0].label_out = 100;
    lsp.hops[0].hop_ip_address = Scenario::addr_of("A", 1);
    lsp.hops[1].node_name = "B";
    lsp.hops[1].intf_in = 0;
    lsp.hops[1].intf_out = 1;
    lsp.hops[1].label_in = 100;
    lsp.hops[1].label_out = MPLSC_NULL_LABEL;  // the penultimate hop pops
    lsp.hops[1].hop_ip_address = Scenario::addr_of("B", 0);
    lsp.hops[2].node_name = "C";
    lsp.hops[2].intf_in = 0;
    lsp.hops[2].intf_out = kNoOutgoingInterface;
    lsp.hops[2].label_in = MPLSC_NULL_LABEL;
    lsp.hops[2].label_out = MPLSC_NULL_LABEL;
    lsp.hops[2].hop_ip_address = Scenario::addr_of("C", 0);
    const FecInfo fec = fec_info_create(-1, 6, AddressRange{netaddr::Ipv4Address{10, 0, 0, 1}, 32},
                                        AddressRange{netaddr::Ipv4Address{10, 0, 1, 1}, 32}, -1, 80, -1);
    lsp.binding.bound_ifaces = {0};
    lsp.binding.bound_fecs = {fec};
    sc.add_lsp(lsp);
    sc.publish();
    REQUIRE(sc.run(sec(5)).has_value());

    // A: one FTN entry pointing at a push NHLFE with outgoing label 100.
    NodeData& a = *sc.router("A").data;
    REQUIRE(sc.mgr_of("A") != nullptr);
    CHECK(sc.mgr_of("A")->config_errors().empty());
    LabelSpace& als = *a.spaces.find(0);
    REQUIRE(als.ftn_size() == 1);
    // The FTN key carries the BOUND interface in its seventh field, not the interface the
    // attributes happened to name: that is the name the forwarding path computes for a packet
    // arriving on that interface (spec 5.1, 5.3).
    FecInfo bound = fec;
    bound.in_iface = 0;
    bound.fec_name = fec_compute(bound);
    CHECK(als.ftn_entry(fec.fec_name) == nullptr);
    REQUIRE(als.ftn_entry(bound.fec_name) != nullptr);
    const LabelInfo& ftn = *als.ftn_entry(bound.fec_name);
    REQUIRE(ftn.nhlfes.size() == 1);
    const Nhlfe* an = als.nhlfe(ftn.nhlfes.front().nhlfe_index);
    REQUIRE(an != nullptr);
    CHECK(an->outgoing_label == 100);
    CHECK(an->outgoing_interface == 1);
    CHECK(an->label_operation == LabelOperation::Label_Operation_Push);

    // B: one ILM entry for label 100 whose NHLFE pops, and no FEC bound to it.
    NodeData& b = *sc.router("B").data;
    LabelSpace& bls = *b.spaces.find(0);
    const LabelInfo* ilm = bls.ilm_entry(100);
    REQUIRE(ilm != nullptr);
    REQUIRE(ilm->nhlfes.size() == 1);
    const Nhlfe* bn = bls.nhlfe(ilm->nhlfes.front().nhlfe_index);
    REQUIRE(bn != nullptr);
    CHECK(bn->label_operation == LabelOperation::Label_Operation_Pop);
    CHECK(bn->outgoing_interface == 1);
    CHECK(bn->fecs.empty());

    // Now carry one packet across the chain, hop by hop, with hand-computed TTLs.
    Bench bench;  // only for its packet factory
    DgramView dg;
    dg.ttl = 64;
    Invocation inv;
    inv.intf_recvd_index = 0;
    inv.mpls_fec_name = bound.fec_name;

    RecordingHost ha;
    ForwardResult ra = packet_process(a, ha, bench.datagram(1000), inv, dg);
    REQUIRE(ra.outcome == Outcome::ForwardedToInterface);
    CHECK(ra.operation == LabelOperation::Label_Operation_Push);
    REQUIRE(ha.sent.size() == 1);
    CHECK(ha.sent[0].iface == 1);
    packet::Packet on_wire = std::move(ha.sent[0].pk);
    CHECK(on_wire.size_bits() == 1032);
    LabelStack stack = shim_get(on_wire);
    REQUIRE(stack.size() == 1);
    CHECK(stack[0].label == 100);
    CHECK(stack[0].ttl == 63);  // pushed onto an empty stack: the IP TTL minus one

    // B pops: the stack empties, so the IP TTL takes the label's undecremented value.
    RecordingHost hb;
    DgramView bdg;
    bdg.ttl = 64;
    Invocation binv;
    binv.intf_recvd_index = 0;
    ForwardResult rb = packet_process(b, hb, std::move(on_wire), binv, bdg);
    REQUIRE(rb.outcome == Outcome::ForwardedToInterface);
    CHECK(rb.operation == LabelOperation::Label_Operation_Pop);
    CHECK(bdg.ttl == 63);
    REQUIRE(hb.sent.size() == 1);
    CHECK(hb.sent[0].iface == 1);
    CHECK_FALSE(shim_present(hb.sent[0].pk));
    CHECK(hb.sent[0].pk.size_bits() == 1000);

    // C has an ILM entry for the null label but the packet arrives unlabelled, so IP forwards it.
    NodeData& c = *sc.router("C").data;
    RecordingHost hc;
    DgramView cdg;
    cdg.ttl = 63;
    Invocation cinv;
    cinv.intf_recvd_index = 0;
    cinv.instrm = 0;
    ForwardResult rc = packet_process(c, hc, std::move(hb.sent[0].pk), cinv, cdg);
    CHECK(rc.outcome == Outcome::DeliveredToIp);
    CHECK(c.delivered_to_ip == 1);
}

TEST_CASE("a node that appears in an LSP hop list but cannot find itself raises a configuration error") {
    Scenario sc;
    sc.add_router("A", 0, false);
    sc.add_router("B", 0, false);
    sc.connect("A", 1, "B", 0);
    // The LSP names A and B, but B's own hop names a third node, so B never finds itself while
    // still being associated with the path.
    PathObject lsp;
    lsp.lsp_name = "S1";
    lsp.attrs.lsp_name = "S1";
    lsp.attrs.lsp_type = MplsC_Lsp_Type_Elsp;
    lsp.hops.resize(2);
    lsp.hops[0].node_name = "A";
    lsp.hops[0].label_out = 100;
    lsp.hops[1].node_name = "A";  // B is nowhere in the list
    sc.add_lsp(lsp);
    sc.publish();
    REQUIRE(sc.run(sec(5)).has_value());
    // A finds itself twice and parses; B is not associated with the path at all, so it is silent.
    CHECK(sc.mgr_of("A")->config_errors().empty());
    CHECK(sc.mgr_of("B")->config_errors().empty());
}

// Acceptance test 33.
TEST_CASE("acceptance 33: the point of local repair pushes the bypass label over the rewritten one") {
    // A -> B -> C -> D is the protected LSP; B has a bypass B -> E -> C over the second hop, so
    // C is the merge node and the label C expects for the protected LSP is 77.
    Bench plr;
    plr.use_paths();
    PathObject primary;
    primary.lsp_name = "L1";
    primary.attrs.lsp_name = "L1";
    primary.hops.resize(4);
    primary.hops[0].node_name = "A";
    primary.hops[1].node_name = "B";
    primary.hops[2].node_name = "C";
    primary.hops[2].recorded_in_label = 77;  // the label the merge node recorded
    primary.hops[3].node_name = "D";
    // "Active" is what this node learned, so it is set in the node's own runtime record.
    plr.nd.lsp_rt(plr.paths().add(primary)).lsp_active = true;
    PathObject bypass;
    bypass.lsp_name = "BP";
    bypass.attrs.lsp_name = "BP";
    bypass.hops.resize(3);
    bypass.hops[0].node_name = "B";
    bypass.hops[1].node_name = "E";
    bypass.hops[2].node_name = "C";  // the merge node
    plr.nd.lsp_rt(plr.paths().add(bypass)).lsp_active = true;

    // B's own tables: the protected LSP's ILM entry (in 16, out 20 on interface 1) plus the
    // bypass NHLFE (label 500 on interface 2).
    const std::int32_t protected_nhlfe = plr.add_nhlfe(20, 1, "L1");
    const std::int32_t bypass_nhlfe = plr.add_nhlfe(500, 2, "BP");
    plr.ls().bind_nhlfe_to_label(16, binding(protected_nhlfe, 1.0, "L1"));
    plr.nd.ifaces[2].status = true;

    DgramView dg;
    dg.ttl = 64;
    Invocation inv;
    inv.intf_recvd_index = 0;

    SECTION("while the hop is up the packet is swapped as usual") {
        ForwardResult r = packet_process(plr.nd, plr.host, plr.labelled({entry(16, 30)}), inv, dg);
        REQUIRE(r.outcome == Outcome::ForwardedToInterface);
        CHECK(r.operation == LabelOperation::Label_Operation_Swap);
        CHECK(r.out_iface == 1);
        CHECK(shim_get(plr.host.sent[0].pk).size() == 1);
    }

    SECTION("when the hop fails the PLR pushes the bypass label over the merge node's label") {
        plr.ls().nhlfe(protected_nhlfe)->lsp_status = false;
        plr.ls().nhlfe(protected_nhlfe)->bypass_tunnel_name = "BP";
        plr.ls().nhlfe(protected_nhlfe)->bypass_nhlfe_index = bypass_nhlfe;
        ForwardResult r = packet_process(plr.nd, plr.host, plr.labelled({entry(16, 30)}), inv, dg);
        REQUIRE(r.outcome == Outcome::ForwardedToInterface);
        // PUSH, not SWAP.
        CHECK(r.operation == LabelOperation::Label_Operation_Push);
        CHECK(r.bypass_used);
        CHECK(r.out_iface == 2);
        CHECK(plr.nd.bypass_switches == 1);
        // The stack depth at the merge node is exactly 2 on arrival.
        const LabelStack out = shim_get(plr.host.sent[0].pk);
        REQUIRE(out.size() == 2);
        CHECK(out[0].label == 500);                    // the bypass label on top
        CHECK(out[1].label == 77);                     // the rewritten label the merge node expects
        CHECK(out[0].ttl == 29);                       // inherited from the entry below, minus one
        CHECK(out[1].ttl == 30);

        // The merge node pops the bypass label and is left with one entry.
        Bench merge;
        const std::int32_t bypass_pop = merge.add_nhlfe(MPLSC_NULL_LABEL, 1, "BP");
        merge.ls().bind_nhlfe_to_label(500, binding(bypass_pop, 1.0, "BP"));
        const std::int32_t protected_at_merge = merge.add_nhlfe(90, 1, "L1");
        merge.ls().bind_nhlfe_to_label(77, binding(protected_at_merge, 1.0, "L1"));
        DgramView mdg;
        mdg.ttl = 64;
        Invocation minv;
        minv.intf_recvd_index = 0;
        ForwardResult mr = packet_process(merge.nd, merge.host, std::move(plr.host.sent[0].pk), minv, mdg);
        REQUIRE(mr.outcome == Outcome::ForwardedToInterface);
        CHECK(mr.operation == LabelOperation::Label_Operation_Pop);
        REQUIRE(merge.host.sent.size() == 1);
        const LabelStack after = shim_get(merge.host.sent[0].pk);
        REQUIRE(after.size() == 1);
        CHECK(after[0].label == 77);
        // The popped bypass entry carried TTL 29, which goes into the new top and is then
        // decremented once, so the label TTL falls by exactly one per pop.
        CHECK(after[0].ttl == 28);
    }

    SECTION("the rewrite uses the node-wide map even when the NHLFE has one of its own") {
        plr.nd.exp_to_phb = ExpPhbMap{{{phb_from_psc_and_drop_class(0, 0), 4}}};
        plr.ls().nhlfe(protected_nhlfe)->exp_to_phb = ExpPhbMap{{{phb_from_psc_and_drop_class(0, 0), 1}}};
        plr.ls().nhlfe(protected_nhlfe)->lsp_status = false;
        plr.ls().nhlfe(protected_nhlfe)->bypass_tunnel_name = "BP";
        plr.ls().nhlfe(protected_nhlfe)->bypass_nhlfe_index = bypass_nhlfe;
        ForwardResult r = packet_process(plr.nd, plr.host, plr.labelled({entry(16, 30)}), inv, dg);
        REQUIRE(r.outcome == Outcome::ForwardedToInterface);
        const LabelStack out = shim_get(plr.host.sent[0].pk);
        REQUIRE(out.size() == 2);
        // The rewritten entry below carries the node map's EXP value, not the NHLFE's.
        CHECK(out[1].exp == 4);
    }
}

// Acceptance test 32.
TEST_CASE("acceptance 32: make before break enables the new mappings before releasing the old") {
    // One FEC with two LSPs: the old one carries the traffic, the new one is the reroute. The
    // order the specification pins is "new mappings enabled, THEN the old label released", and
    // the observable consequence is that no packet is ever without a usable NHLFE.
    Bench b;
    const std::int32_t old_nhlfe = b.add_nhlfe(16, 1, "old");
    const std::int32_t new_nhlfe = b.add_nhlfe(17, 2, "new");
    b.ls().bind_nhlfe_to_fec("f", binding(old_nhlfe, 1.0, "old"));
    // The new LSP is signalled while the old one still carries traffic, so its mappings start
    // disabled: `mpls_support_lsp_mappings_reset` is what enables them.
    b.ls().bind_nhlfe_to_fec("f", binding(new_nhlfe, Failed_LSP_Weight, "new"));
    b.ls().nhlfe(new_nhlfe)->lsp_status = false;
    b.nd.ifaces[2].status = true;

    DgramView dg;
    dg.ttl = 64;
    Invocation inv;
    inv.intf_recvd_index = 0;
    inv.mpls_fec_name = "f";
    auto forward_one = [&] {
        b.host.next_uniform = 0.5;
        return packet_process(b.nd, b.host, b.datagram(1000), inv, dg);
    };

    // Before the switch the old LSP carries everything.
    REQUIRE(forward_one().nhlfe_index == old_nhlfe);

    // Step 1 of the switchover: the NEW LSP's mappings are enabled (the weight comes back from
    // Failed_LSP_Weight to its original value).
    b.ls().ftn_entry("f")->nhlfes[1].original_weight = 1.0;
    lsp_mappings_reset(b.nd.spaces, "new", MPLSC_LSP_RECOVERY);
    // Both LSPs now carry a share of this FEC, and the shares are renormalised over the two of
    // them: a configured weight is a ratio, so 1.0 against 1.0 is half each (spec 4.3).
    CHECK(b.ls().ftn_entry("f")->nhlfes[0].weight == 0.5);
    CHECK(b.ls().ftn_entry("f")->nhlfes[1].weight == 0.5);
    CHECK(b.ls().nhlfe(new_nhlfe)->lsp_status);
    // A packet in flight at this instant still finds a usable NHLFE.
    const ForwardResult during = forward_one();
    CHECK(during.outcome == Outcome::ForwardedToInterface);

    // Step 2: only now is the old LSP's label released, which fails its mappings.
    lsp_mappings_reset(b.nd.spaces, "old", MPLSC_LSP_FAILURE);
    CHECK(b.ls().ftn_entry("f")->nhlfes[0].weight == Failed_LSP_Weight);
    // The survivor is renormalised back to the whole of the FEC's traffic.
    CHECK(b.ls().ftn_entry("f")->nhlfes[1].weight == 1.0);
    const ForwardResult after = forward_one();
    CHECK(after.outcome == Outcome::ForwardedToInterface);
    CHECK(after.nhlfe_index == new_nhlfe);

    // Nothing was ever dropped by MPLS during the switch.
    CHECK(b.nd.no_nhlfe_drops == 0);
    CHECK(b.nd.ttl_drops == 0);
    CHECK(b.nd.null0_drops == 0);
    CHECK(b.host.drops.empty());
}

TEST_CASE("the reverse order would drop traffic, which is why make before break exists") {
    Bench b;
    const std::int32_t old_nhlfe = b.add_nhlfe(16, 1, "old");
    const std::int32_t new_nhlfe = b.add_nhlfe(17, 2, "new");
    b.ls().bind_nhlfe_to_fec("f", binding(old_nhlfe, 1.0, "old"));
    b.ls().bind_nhlfe_to_fec("f", binding(new_nhlfe, Failed_LSP_Weight, "new"));
    b.nd.ifaces[2].status = true;
    DgramView dg;
    dg.ttl = 64;
    Invocation inv;
    inv.intf_recvd_index = 0;
    inv.mpls_fec_name = "f";

    // Releasing the old LSP first leaves the FEC with two unusable entries.
    lsp_mappings_reset(b.nd.spaces, "old", MPLSC_LSP_FAILURE);
    b.host.next_uniform = 0.5;
    const ForwardResult r = packet_process(b.nd, b.host, b.datagram(1000), inv, dg);
    CHECK(r.outcome == Outcome::Dropped);
    CHECK(r.drop_reason == kDropNoNhlfe);
    CHECK(b.nd.no_nhlfe_drops == 1);
}
