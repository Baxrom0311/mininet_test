// CONTRACT.md's hard rule: the same seed gives bit-identical results for any partition count and
// any thread count. The three places this module draws randomness or iterates a container that
// can reach a result are the weighted NHLFE selector, the RSVP refresh jitter and every
// string-keyed table (spec-mpls.md 24.5).
#include <catch2/catch_test_macros.hpp>

#include <format>
#include <string>
#include <vector>

#include "mplsfix.hpp"
#include "mplsnet.hpp"
#include "netlab/rng/generator.hpp"

using namespace netlab;
using namespace netlab::mpls;
using namespace netlab::mpls::testing;

namespace {

// A digest of everything a run produced that a result could depend on: the label spaces of every
// node, the LSP states, the control-message counts and the RSVP state lists.
std::string digest(Scenario& sc, const std::vector<std::string>& names) {
    std::string out;
    for (const std::string& name : names) {
        Router& r = sc.router(name);
        out += std::format("[{}]\n", name);
        for (const auto& [index, ls] : r.data->spaces.spaces()) {
            out += std::format(" space {} next={} nhlfes={} ftn={}\n", index, ls.next_available_max_label(),
                               ls.nhlfe_count(), ls.ftn_size());
            for (const auto& [fec, entry] : ls.ftn()) {
                out += std::format("  ftn {} label={}\n", fec, entry.label);
                for (const NhlfeInfo& info : entry.nhlfes) {
                    out += std::format("   bind {} w={:.6g} lsp={}\n", info.nhlfe_index, info.weight,
                                       info.lsp_name);
                }
            }
            for (const Nhlfe& n : ls.nhlfes()) {
                out += std::format("  nhlfe {} out={} iface={} op={} lsp={} status={}\n", n.nhlfe_table_index,
                                   n.outgoing_label, n.outgoing_interface, static_cast<int>(n.label_operation),
                                   n.lsp_name, n.lsp_status ? 1 : 0);
            }
            for (std::int32_t label = 0; label < 64; ++label) {
                const LabelInfo* e = ls.ilm_entry(label);
                if (e == nullptr || e->nhlfes.empty()) continue;
                out += std::format("  ilm {} ->", label);
                for (const NhlfeInfo& info : e->nhlfes) out += std::format(" {}", info.nhlfe_index);
                out += "\n";
            }
        }
        if (LdpShared* s = sc.ldp_of(name)) {
            out += std::format(" ldp adj={} keys={} children d={} s={} l={} oper={}\n", s->adjacencies.size(),
                               s->adjacencies.key_count(), s->discovery_children, s->session_children,
                               s->lsp_children, s->operational_sessions);
            for (const auto& [code, count] : s->sent) out += std::format("  sent {} {}\n", code, count);
            for (const auto& [code, count] : s->received) out += std::format("  rcvd {} {}\n", code, count);
            for (const HelloAdjacency& adj : s->adjacencies.all()) {
                out += std::format("  adj {} iface={} up={}\n", adj.remote_ldp_identifier.key(), adj.iface_index,
                                   adj.session_up ? 1 : 0);
            }
        }
        if (Rsvp* p = sc.rsvp_of(name)) {
            out += std::format(" rsvp refresh={:.9g} path={} resv={} ok={} rej={} attempts={}\n",
                               p->refresh_timer(), p->path_states().size(), p->resv_states().size(),
                               p->successful_resv(), p->rejected_resv(), p->setup_attempts());
            for (const ResvState& rs : p->resv_states()) {
                out += std::format("  resv {} label={} iface={}\n", rs.lsp_name, rs.lsp_label, rs.resv_interface);
            }
        }
    }
    // Everything a node learns about an LSP during the run is in that node's own runtime record,
    // not in the path object the whole scenario shares, so the digest reads it per node. A
    // network-wide failure notification reaches every node at the same instant, on every
    // partition thread at once, and the values below are what it writes.
    for (const std::string& name : names) {
        Router& r = sc.router(name);
        for (const PathObject& p : sc.paths().all()) {
            const LspRuntime* rt = r.data->lsp_rt_find(p.objid);
            if (rt == nullptr) continue;
            out += std::format(" [{}] lsp {} active={} fail={:.9g} left={} rte={} rec={}\n", name, p.lsp_name,
                               rt->lsp_active ? 1 : 0, rt->failed ? rt->fail_time.seconds() : -1.0,
                               rt->attempts_left, rt->next_attempt_rte, rt->recorded_in_label);
        }
    }
    return out;
}

// A five-node chain with one CR-LDP LSP, one RSVP-TE LSP on a second scenario, and discovery
// running throughout, built so that every node has work to do in every partition.
std::string run_chain(std::uint32_t partitions, std::uint32_t threads, std::int32_t protocol,
                      bool fail_middle = false) {
    process::NetworkConfig cfg;
    cfg.seed = 20260101;
    cfg.partitions = partitions;
    cfg.threads = threads;
    Scenario sc(cfg);
    const std::vector<std::string> names{"A", "B", "C", "D", "E"};
    for (std::size_t i = 0; i < names.size(); ++i) {
        sc.add_router(names[i], static_cast<kernel::PartitionId>(i % partitions));
    }
    for (std::size_t i = 0; i + 1 < names.size(); ++i) sc.connect(names[i], 1, names[i + 1], 0);

    PathObject lsp;
    lsp.lsp_name = "L1";
    lsp.attrs.lsp_name = "L1";
    lsp.attrs.lsp_type = MplsC_Lsp_Type_Dyn_Elsp;
    lsp.attrs.start_time = 30.0;
    lsp.attrs.end_time = -1.0;
    lsp.attrs.weight = 1.0;
    lsp.attrs.retry_timer = 45.0;
    lsp.attrs.dest_address = Scenario::addr_of("E", 0);
    lsp.attrs.source_address = Scenario::addr_of("A", 1);
    lsp.hops.resize(names.size());
    for (std::size_t i = 0; i < names.size(); ++i) {
        lsp.hops[i].node_name = names[i];
        lsp.hops[i].hop_ip_address = Scenario::addr_of(names[i], i == 0 ? 1 : 0);
    }
    lsp.binding.bound_ifaces = {0};
    lsp.binding.bound_fecs = {fec_info_create(-1, -1, std::nullopt, std::nullopt, -1, -1, -1)};
    sc.add_lsp(lsp);

    sc.configure([&](Router& r) {
        r.setup.ldp_discovery_start_time = 1.0;
        r.setup.ldp_discovery_end_time = 200.0;
        r.setup.discovery.link_hello_interval = 7.0;
        r.setup.discovery.link_hello_hold_time = 1000.0;
        r.setup.session.keepalive_interval = 13.0;
        r.setup.session.hold_time = 50.0;
        r.setup.lsp_signaling_protocol = protocol;
        r.setup.rsvp_jitter = true;  // the one draw per node must not move
        r.data->ldp_topo_enabled = protocol == MPLSC_LSP_SIGNALING_PROTOCOL_CR_LDP;
        r.data->gateway = true;
    });
    sc.publish();
    if (fail_middle) {
        // The middle node of the chain goes down and comes back up. Both are NETWORK-WIDE
        // notifications: every MPLS manager of the scenario runs `act_lsp_fail_rec` at the same
        // instant, on every partition thread at once, which is the one path on which several
        // nodes used to write the same LSP's state.
        REQUIRE(sc.net().fail(sc.router("C").node, sec(80)).has_value());
        REQUIRE(sc.net().recover(sc.router("C").node, sec(100)).has_value());
    }
    REQUIRE(sc.run(sec(150)).has_value());
    return digest(sc, names);
}

}  // namespace

TEST_CASE("a CR-LDP run gives the same result for 1, 2 and 4 partitions and 1, 2, 4 and 8 threads") {
    const std::string reference = run_chain(1, 1, MPLSC_LSP_SIGNALING_PROTOCOL_CR_LDP);
    CHECK(!reference.empty());
    for (std::uint32_t partitions : {1u, 2u, 4u}) {
        for (std::uint32_t threads : {1u, 2u, 4u, 8u}) {
            const std::string other = run_chain(partitions, threads, MPLSC_LSP_SIGNALING_PROTOCOL_CR_LDP);
            INFO("partitions=" << partitions << " threads=" << threads);
            CHECK(other == reference);
        }
    }
}

TEST_CASE("an RSVP-TE run gives the same result for 1, 2 and 4 partitions and 1, 2, 4 and 8 threads") {
    const std::string reference = run_chain(1, 1, MPLSC_LSP_SIGNALING_PROTOCOL_RSVP);
    CHECK(!reference.empty());
    for (std::uint32_t partitions : {1u, 2u, 4u}) {
        for (std::uint32_t threads : {1u, 2u, 4u, 8u}) {
            const std::string other = run_chain(partitions, threads, MPLSC_LSP_SIGNALING_PROTOCOL_RSVP);
            INFO("partitions=" << partitions << " threads=" << threads);
            CHECK(other == reference);
        }
    }
}

TEST_CASE("a failure and a recovery of one node keep the run bit-identical for any partitioning") {
    // The notification both injections raise is network-wide, so every node processes it in the
    // same conservative window. Nothing it writes may depend on the interleaving: the LSP state
    // it touches is per node (`NodeData::lsp_runtime`), and a recovery must be recognised as one
    // even on a node with no ip module attached -- otherwise the recovery re-failed the LSP.
    for (std::int32_t protocol : {MPLSC_LSP_SIGNALING_PROTOCOL_CR_LDP, MPLSC_LSP_SIGNALING_PROTOCOL_RSVP}) {
        const std::string reference = run_chain(1, 1, protocol, true);
        CHECK(!reference.empty());
        for (std::uint32_t partitions : {2u, 4u}) {
            for (std::uint32_t threads : {1u, 4u, 8u}) {
                const std::string other = run_chain(partitions, threads, protocol, true);
                INFO("protocol=" << protocol << " partitions=" << partitions << " threads=" << threads);
                CHECK(other == reference);
            }
        }
    }
}

TEST_CASE("the weighted selector's sequence depends only on the packets this node forwarded") {
    // Two label spaces built in a different order with the same weights must produce the same
    // sequence of choices, because the draw comes from the caller's stream and the FTN is
    // ordered by FEC name rather than by insertion.
    auto sequence = [](bool reversed) {
        Bench b;
        const std::int32_t p1 = b.add_nhlfe(20, 1, "p1");
        const std::int32_t p2 = b.add_nhlfe(21, 1, "p2");
        NhlfeInfo a;
        a.nhlfe_index = p1;
        a.weight = 0.5;
        a.original_weight = 0.5;
        a.lsp_name = "p1";
        NhlfeInfo c;
        c.nhlfe_index = p2;
        c.weight = 0.5;
        c.original_weight = 0.5;
        c.lsp_name = "p2";
        if (reversed) {
            b.ls().bind_nhlfe_to_fec("zzz", a);
            b.ls().bind_nhlfe_to_fec("aaa", c);
        } else {
            b.ls().bind_nhlfe_to_fec("aaa", c);
            b.ls().bind_nhlfe_to_fec("zzz", a);
        }
        rng::Rng r(99, 1, 0);
        std::string out;
        for (int i = 0; i < 200; ++i) {
            const LookupResult look = b.ls().nhlfe_from_fec_find("aaa", [&r] { return r.uniform01(); });
            out += std::to_string(look.nhlfe_index);
        }
        return out;
    };
    CHECK(sequence(false) == sequence(true));
}

TEST_CASE("the label space hands out the same labels whatever order the FECs were added in") {
    auto labels = [](bool reversed) {
        LabelSpace ls;
        std::string out;
        const std::vector<std::string> fecs{"10.0.1.0", "10.0.2.0", "10.0.3.0"};
        for (std::size_t i = 0; i < fecs.size(); ++i) {
            const std::string& fec = reversed ? fecs[fecs.size() - 1 - i] : fecs[i];
            NhlfeInfo info;
            info.nhlfe_index = 0;
            ls.bind_nhlfe_to_fec(fec, info);
        }
        for (const auto& [fec, entry] : ls.ftn()) out += fec + ";";
        return out;
    };
    // The FTN iterates in FEC-name order, never in insertion order.
    CHECK(labels(false) == labels(true));
    CHECK(labels(false) == "10.0.1.0;10.0.2.0;10.0.3.0;");
}
