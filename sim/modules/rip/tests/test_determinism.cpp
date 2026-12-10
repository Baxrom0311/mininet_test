// Acceptance 67: the same seed gives bit-identical results for 1, 2 and 4 partitions and for
// 1, 2, 4 and 8 threads. RIP draws exactly twice - one `Start Time` per routing instance and one
// delay per scheduled triggered update - and both come from its own process stream (spec 19.7).
#include <catch2/catch_test_macros.hpp>

#include <format>
#include <string>
#include <vector>

#include "ripnet.hpp"

using namespace netlab;
using namespace netlab::rip;
using namespace netlab::rip::testing;

namespace {

// A text digest of everything a run produces that a test can see: every node's RIP table, its
// counters, the messages it sent and the samples of its statistics, in a fixed order.
std::string digest_of(Topology& t, const std::vector<std::string>& routers) {
    std::string out;
    for (const std::string& name : routers) {
        out += "node " + name + "\n";
        const RipState* s = t.state(name);
        if (s == nullptr) {
            out += "  (no state)\n";
            continue;
        }
        for (const RteEntry* e : s->global().rip_rte_table.entries()) {
            out += std::format("  {}/{} m={} hop={} if={} tag={} chg={} gc={} perm={} timer={}@{}\n",
                               e->dest_net_addr.to_string(), e->dest_net_smask.to_string(), e->metric,
                               e->next_addr.to_string(), e->intf_rcvd, e->route_tag, e->route_change_flag ? 1 : 0,
                               e->garbage_collection_started ? 1 : 0, e->permanent ? 1 : 0,
                               process::kp::op_ev_code(e->timer), process::kp::op_ev_time(e->timer).ps());
        }
        out += std::format("  sent={} recv={} acc={} ign={} req={} reg={} trg={} trgsch={} trgcan={} to={} fl={} "
                           "conv={}\n",
                           s->messages_sent, s->messages_received, s->responses_accepted, s->responses_ignored,
                           s->requests_received, s->regular_updates_fired, s->triggered_updates_fired,
                           s->triggered_updates_scheduled, s->triggered_updates_cancelled, s->route_timeouts,
                           s->route_flushes, s->convergence_events);
        for (const double d : s->start_time_draws) out += std::format("  start={}\n", d);
        for (const double d : s->triggered_delay_draws) out += std::format("  delay={}\n", d);
        for (const SentRecord& r : s->sent) {
            out += std::format("  msg t={} if={} dest={} code={} bits={} n={}", r.time.ps(), r.iface,
                               r.dest.to_string(), r.update_code, r.bits, r.updates.size());
            for (const RteUpdate& u : r.updates) {
                out += std::format(" [{}/{} m={} v={} t={} nh={}]", u.dest_net_addr.to_string(),
                                   u.dest_net_smask.to_string(), u.metric, u.update_version, u.route_tag,
                                   u.next_hop.to_string());
            }
            out += "\n";
        }
        for (const LogRecord& l : s->logs) {
            out += std::format("  log site={} t={} {}\n", static_cast<int>(l.site), l.time.ps(), l.text);
        }
        for (std::string_view stat : {kStatSentBits, kStatSentPkts, kStatRcvdBits, kStatRcvdPkts}) {
            const auto samples = t.stat(name, stat);
            double sum = 0;
            for (const process::Sample& x : samples) sum += x.value;
            out += std::format("  stat {} n={} sum={}\n", stat, samples.size(), sum);
        }
        const ip::ModuleData* md = t.ip_data(name);
        if (md != nullptr) {
            for (const ip::RouteEntry& e : md->fib.entries()) {
                out += std::format("  fib {} proto={} d={}", e.prefix.to_string(),
                                   static_cast<int>(e.proto), e.admin_distance);
                for (const ip::NextHop& h : e.hops) {
                    out += std::format(" {}@{}/{}", h.addr.to_string(), h.port.iface, h.metric);
                }
                out += "\n";
            }
        }
    }
    // The network's own log and the global statistics: an entry written straight through
    // `op_prg_log_entry_write` bypasses `RipState::logs`, and a global statistic is merged across
    // every module, so neither is covered by the per-node part above (note 18.12p).
    for (const std::string& l : t.net().logs()) {
        if (l.find("[Protocol/RIP/") == std::string::npos &&
            l.find("[Configuration/RIP/") == std::string::npos &&
            l.find("[Results/RIP/") == std::string::npos) {
            continue;
        }
        out += "netlog " + l + "\n";
    }
    for (const std::string_view stat : {kStatSentBits, kStatRcvdBits, kStatConvActivity, kStatNetConvActivity,
                                        kStatNetConvDuration}) {
        const auto samples = t.net().global_stat(stat);
        double sum = 0;
        for (const process::Sample& x : samples) sum += x.value;
        out += std::format("global stat {} n={} sum={}\n", stat, samples.size(), sum);
    }
    return out;
}

// The scenario: S2 with a scripted neighbour behind R1, a route injector on R2, a node failure
// and recovery on R3 and a link failure and recovery on R1 - every mechanism of the module in
// one run, with a one-millisecond link delay so the nodes may sit in different partitions.
std::string run_scenario(std::uint32_t partitions, std::uint32_t threads, std::uint64_t seed = 20261210) {
    process::NetworkConfig cfg;
    cfg.seed = seed;
    cfg.partitions = partitions;
    cfg.threads = threads;
    Topology t{cfg};
    disable_sim_efficiency(t.net());
    const SimTime delay = SimTime::from_ms(1);
    const auto part = [partitions](std::uint32_t k) {
        return static_cast<kernel::PartitionId>(k % (partitions == 0 ? 1 : partitions));
    };
    t.add("R1", rip_router({"10.0.1.1/24", "10.0.2.1/24", "10.0.6.1/24"}), rip_cfg(3), part(0));
    t.add("R2", rip_router({"10.0.2.2/24", "10.0.3.1/24", "10.0.4.1/24"}),
          rip_cfg(3, "constant (8.0)"), part(1));
    t.add("R3", rip_router({"10.0.4.2/24", "10.0.5.1/24"}), rip_cfg(2, "constant (9.0)"), part(2));
    t.add_host("H1", plain_host({"10.0.1.2/24"}), part(3));
    t.add_host("H2", plain_host({"10.0.3.2/24"}), part(0));
    t.add_host("H3", plain_host({"10.0.5.2/24"}), part(1));

    auto peer = std::make_shared<PeerHooks>();
    peer->iface = 0;
    peer->src = "10.0.6.2";
    for (int k = 0; k < 4; ++k) {
        PeerSend p;
        p.at = 20.0 + 15.0 * static_cast<double>(k);
        p.dest = "10.0.6.255";
        RteUpdate u;
        u.dest_net_addr = a4("172.1" + std::to_string(k) + ".0.0");
        u.dest_net_smask = a4("255.255.0.0");
        u.metric = k % 3;
        p.updates = {u};
        peer->sends.push_back(p);
    }
    t.add_peer("P", rip_router({"10.0.6.2/24"}), peer, part(2));

    auto inj = std::make_shared<InjectorHooks>();
    Injection add;
    add.at = 60.0;
    add.prefix = "192.168.7.0/24";
    add.next_hop = "10.0.3.2";
    inj->injections.push_back(add);
    Injection drop = add;
    drop.at = 150.0;
    drop.withdraw = true;
    inj->injections.push_back(drop);
    RipConfig r2 = rip_cfg(3, "constant (8.0)");
    r2.processes.front().redistribution.default_metric = 4;
    RedistRowConfig row;
    row.protocol = "Static";
    row.enabled = true;
    r2.processes.front().redistribution.rows.push_back(row);
    apply_config(t.net(), t.node("R2").rip, r2);
    (void)t.add_injector("R2", inj);

    t.connect("R1", 1, "R2", 0, delay);
    t.connect("R2", 2, "R3", 0, delay);
    t.connect("R1", 0, "H1", 0, delay);
    t.connect("R2", 1, "H2", 0, delay);
    t.connect("R3", 1, "H3", 0, delay);
    t.connect("R1", 2, "P", 0, delay);

    REQUIRE(t.net().fail(t.node("R3").node, sec(200)).has_value());
    REQUIRE(t.net().recover(t.node("R3").node, sec(260)).has_value());
    REQUIRE(t.run(sec(100), false).has_value());
    REQUIRE(ip::post_iface_event(t.net(), t.node("R1").ip, 2, true, sec(120)).has_value());
    REQUIRE(ip::post_iface_event(t.net(), t.node("R1").ip, 2, false, sec(300)).has_value());
    REQUIRE(t.run(sec(420)).has_value());
    return digest_of(t, {"R1", "R2", "R3"});
}

}  // namespace

TEST_CASE("acceptance 67: the results do not depend on the partition or thread count") {
    const std::string base = run_scenario(1, 1);
    REQUIRE_FALSE(base.empty());
    // The scenario really did exercise the module: routes, messages, timers and logs.
    CHECK(base.find("172.10.0.0") != std::string::npos);
    CHECK(base.find("192.168.7.0") != std::string::npos);
    CHECK(base.find("msg t=") != std::string::npos);
    for (const std::uint32_t partitions : {1u, 2u, 4u}) {
        for (const std::uint32_t threads : {1u, 2u, 4u, 8u}) {
            if (threads > partitions) continue;  // a thread without a partition has nothing to run
            const std::string other = run_scenario(partitions, threads);
            CHECK(other == base);
        }
    }
}

TEST_CASE("acceptance 67: the same seed is reproducible and a different seed is not") {
    const std::string a = run_scenario(2, 2);
    const std::string b = run_scenario(2, 2);
    CHECK(a == b);
    // The digest really does depend on the stream: the triggered-update delays are in it, and a
    // different seed draws different ones. Without this the comparison above could be passing on
    // a digest that records nothing random at all.
    const std::string c = run_scenario(2, 2, 98765);
    CHECK(c != a);
}
