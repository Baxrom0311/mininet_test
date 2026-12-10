#include "case_rip_convergence.hpp"

#include <algorithm>
#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "netlab/ip/config.hpp"
#include "netlab/ip/fib.hpp"
#include "netlab/ip/module_data.hpp"
#include "netlab/ip/processes.hpp"
#include "netlab/ip/types.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/process/module.hpp"
#include "netlab/results/writer.hpp"
#include "netlab/rip/attributes.hpp"
#include "netlab/rip/constants.hpp"
#include "netlab/rip/rip_v3.hpp"
#include "netlab/udp/constants.hpp"
#include "netlab/udp/udp.hpp"

namespace netlab::validate {
namespace {

// ---- the shape of the topology -----------------------------------------------------------------
// R routers r0..r(R-1) in a line. Link k (1-based, k = 1..R-1) joins r(k-1) and r(k) and carries
// the prefix 192.0.(k-1).0/24 - the reference numbers its links from zero, see dotted() below;
// r(k-1) sits at 192.0.(k-1).1 on its interface named IF1 and r(k) at 192.0.(k-1).2 on its
// interface named IF0. The two end routers therefore have one IP interface each
// (named IF1 on r0, IF0 on the last) and the inner ones two. The NAMES are the reference node
// model's own interface names, so that a route's outgoing interface needs no translation table;
// the INDEX of an interface in our own configuration is its position in the list, which is 0 on
// r0 even though that interface is called IF1.

// Which position in router `router`'s interface list faces router+1 (its "right" interface).
std::size_t right_index(std::size_t router) { return router == 0 ? 0 : 1; }
// ... and which faces router-1. Only used for router >= 1, where it is always 0.
constexpr std::size_t kLeftIndex = 0;

// The links router `router` touches, in ascending order; returns how many there are (1 or 2).
std::size_t links_of(std::size_t routers, std::size_t router, std::size_t out[2]) {
    std::size_t n = 0;
    if (router >= 1) out[n++] = router;                    // the link on its left
    if (router + 1 <= routers - 1) out[n++] = router + 1;  // the link on its right
    return n;
}

// MEASURED 2026-12-10 from the reference's own forwarding-table export: its IP auto-addressing
// numbers the links from ZERO in link-creation order, so the first link carries 192.0.0.0/24, the
// second 192.0.1.0/24 and so on. Our link numbering is 1-based (link k joins r(k-1) and r(k)),
// which makes the third octet k-1. The two sides have to agree on this or a prefix names a
// different link on each of them and the table comparison means nothing. Every caller passes
// link >= 1.
std::string dotted(std::size_t link, unsigned host) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "192.0.%zu.%u", link - 1, host);
    return std::string(buf);
}

// One message carrying `entries` route entries: 32 bits of header plus 160 bits per entry
// (sim/docs/spec-rip.md 6.1), which is exactly what `RIP.Traffic Sent (bits/sec)` records.
double message_bits(std::size_t entries) { return 32.0 + 160.0 * static_cast<double>(entries); }

// Local copies of the two StatTarget builders cases.cpp uses. They are three lines each and
// duplicating them keeps this case's footprint in cases.cpp down to the single registration line
// the branch is allowed to add there.
StatTarget stat(std::string owner, std::string name, Reduction red, std::string title, std::string unit,
                EquivalenceBand band, std::string opnet_pattern, std::string comment) {
    StatTarget t;
    t.key = StatKey{std::move(owner), std::move(name), red};
    t.title = std::move(title);
    t.unit = std::move(unit);
    t.band = band;
    t.opnet_pattern = std::move(opnet_pattern);
    t.comment = std::move(comment);
    return t;
}

StatTarget derived_stat(std::string owner, std::string name, Reduction red, std::string title,
                        std::string unit, EquivalenceBand band, std::string comment) {
    StatTarget t = stat(std::move(owner), std::move(name), red, std::move(title), std::move(unit), band,
                        {}, std::move(comment));
    t.derived = true;
    return t;
}

}  // namespace

// ---- the arithmetic the case and its tests share -----------------------------------------------

std::string rip_link_prefix(std::size_t link) { return dotted(link, 0) + "/24"; }

std::string_view rip_snapshot_tag(RipSnapshot s) {
    switch (s) {
        case RipSnapshot::PreBreak: return "pre-break";
        case RipSnapshot::Poisoned: return "poisoned";
        case RipSnapshot::PostBreak: break;
    }
    return "post-break";
}

std::string rip_convergence_time_key(std::size_t router) {
    return "r" + std::to_string(router) + ".ip|" + std::string(kRipConvergenceTimeStat) + "|last";
}

std::string rip_poison_time_key(std::size_t router) {
    return "r" + std::to_string(router) + ".ip|" + std::string(kRipPoisonTimeStat) + "|last";
}

std::string rip_fib_metric_key(std::size_t router, std::size_t link, RipSnapshot snap) {
    return "r" + std::to_string(router) + ".ip|Harness.FIB metric " + rip_link_prefix(link) + " (" +
           std::string(rip_snapshot_tag(snap)) + ")|last";
}

double rip_metric_pre_break(std::size_t routers, std::size_t router, std::size_t link) {
    if (link < 1 || link > routers - 1) return kRipAbsentMetric;
    // Directly connected on the two routers the link joins, otherwise the hop distance to the
    // nearer of the two.
    if (router == link - 1 || router == link) return 0.0;
    if (router < link - 1) return static_cast<double>(link - 1 - router);
    return static_cast<double>(router - link);
}

double rip_metric_post_break(std::size_t routers, std::size_t router, std::size_t link,
                             std::size_t broken) {
    if (link < 1 || link > routers - 1) return kRipAbsentMetric;
    // The broken link's own prefix: its connected route leaves the forwarding table on both of
    // its routers (the interface is down), and every learned copy of it is poisoned and flushed.
    if (link == broken) return kRipAbsentMetric;
    // Routers 0..broken-1 end up on one side of the break, broken..R-1 on the other.
    const bool router_left = router < broken;
    const bool link_left = link < broken;
    if (router_left != link_left) return kRipAbsentMetric;  // across the partition: unreachable
    return rip_metric_pre_break(routers, router, link);     // inside one side: unchanged
}

double rip_metric_poisoned(std::size_t routers, std::size_t router, std::size_t link,
                           std::size_t broken) {
    if (link < 1 || link > routers - 1) return kRipAbsentMetric;
    std::size_t conn[2];
    const std::size_t nconn = links_of(routers, router, conn);
    for (std::size_t i = 0; i < nconn; ++i)
        if (conn[i] == link)
            // A connected prefix: 0, unless it is the failed link's own, in which case the
            // interface is down and its connected route is no longer in the table.
            return link == broken ? kRipAbsentMetric : 0.0;
    // Not connected. Inside the router's own side of the partition the hop count is untouched.
    const bool router_left = router < broken;
    const bool link_left = link < broken;
    if (link != broken && router_left == link_left) return rip_metric_pre_break(routers, router, link);
    // Unreachable. The two routers that own an end of the broken link saw the interface go down
    // themselves and deleted every route they had learned through it; everyone else was TOLD, by
    // a triggered update carrying metric 16, and holds that entry until its flush timer fires.
    const bool detector = (router == broken - 1 || router == broken);
    return detector ? kRipAbsentMetric : kRipPoisonMetric;
}

std::size_t rip_table_entries_post_break(std::size_t routers, std::size_t router, std::size_t broken) {
    std::size_t conn[2];
    const std::size_t nconn = links_of(routers, router, conn);
    // A connected entry always stays in the RIP route table: metric 0, or metric 16 when it is
    // the broken link's own, which `rip_link_fail` poisons without scheduling a flush timer
    // (spec-rip.md 13.3). Either way it occupies a slot in every message.
    std::size_t n = nconn;
    for (std::size_t link = 1; link <= routers - 1; ++link) {
        bool connected = false;
        for (std::size_t i = 0; i < nconn; ++i)
            if (conn[i] == link) connected = true;
        if (connected) continue;
        if (rip_metric_post_break(routers, router, link, broken) != kRipAbsentMetric) ++n;
    }
    return n;
}

std::size_t rip_active_interfaces(std::size_t routers, std::size_t router) {
    std::size_t conn[2];
    return links_of(routers, router, conn);
}

bool rip_hears_poison(std::size_t routers, std::size_t router, std::size_t broken) {
    if (router >= routers) return false;
    return router != broken - 1 && router != broken;
}

std::size_t rip_live_interfaces(std::size_t routers, std::size_t router, std::size_t broken) {
    std::size_t conn[2];
    const std::size_t n = links_of(routers, router, conn);
    std::size_t live = 0;
    for (std::size_t i = 0; i < n; ++i)
        if (conn[i] != broken) ++live;
    return live;
}

double rip_round_bits_sent(std::size_t routers, std::size_t broken) {
    double bits = 0;
    for (std::size_t i = 0; i < routers; ++i)
        bits += static_cast<double>(rip_active_interfaces(routers, i)) *
                message_bits(rip_table_entries_post_break(routers, i, broken));
    return bits;
}

double rip_round_bits_received(std::size_t routers, std::size_t broken) {
    double bits = 0;
    for (std::size_t link = 1; link <= routers - 1; ++link) {
        if (link == broken) continue;  // nothing crosses the broken link
        bits += message_bits(rip_table_entries_post_break(routers, link - 1, broken));
        bits += message_bits(rip_table_entries_post_break(routers, link, broken));
    }
    return bits;
}

// ================================================================================================
// The runner
// ================================================================================================
namespace {

process::ObjId add_proc(process::Network& net, process::ObjId node, const std::string& name,
                        std::string_view model) {
    process::ModuleAttrs a;
    a.process_model = std::string(model);
    return net.add_module(node, name, process::ModuleKind::Processor, a).value_or(process::kInvalidObjId);
}

void join(process::Network& net, process::ObjId a, process::ObjId b, std::int32_t a_out,
          std::int32_t b_in, std::int32_t b_out, std::int32_t a_in) {
    (void)net.add_stream(a, b, process::StreamAttrs{a_out, b_in, SimTime{}, process::IntrptMethod::Scheduled});
    (void)net.add_stream(b, a, process::StreamAttrs{b_out, a_in, SimTime{}, process::IntrptMethod::Scheduled});
}

ip::IfaceConfig rip_iface(const std::string& name, const std::string& address, unsigned len) {
    ip::IfaceConfig f;
    f.name = name;
    f.address = address;
    const auto a = netaddr::Ipv4Address::parse(address);
    f.subnet_mask = netaddr::Ipv4Prefix{a.value_or(netaddr::Ipv4Address{}), len}.mask().to_string();
    f.routing_protocols = ip::rte_proto_bit::rip;
    f.mtu = 1500;
    return f;
}

// The metric router `ip_module` holds for each link prefix, or kRipAbsentMetric. Index `link` of
// the returned vector is link `link`; index 0 is unused.
std::vector<double> fib_metrics(process::Network& net, process::ObjId ip_module, std::size_t routers) {
    std::vector<double> out(routers, kRipAbsentMetric);
    const process::ProcessorModule* m = net.module(ip_module);
    if (m == nullptr) return out;
    const auto* md = static_cast<const ip::ModuleData*>(m->modmem());
    if (md == nullptr) return out;
    for (std::size_t link = 1; link <= routers - 1; ++link) {
        const auto prefix = netaddr::Ipv4Prefix::parse(rip_link_prefix(link));
        if (!prefix) continue;
        const ip::RouteEntry* e = md->fib.find(*prefix);
        if (e == nullptr || e->hops.empty()) continue;
        // The forwarding table keeps the owning protocol's own metric on the next hop, which is
        // the number the reference's `Metric` column shows: 0 for a connected route, the RIP hop
        // count for a learned one.
        out[link] = e->hops.front().metric;
    }
    return out;
}

// The instant router `ip_module`'s table last changed: the latest install time over the routes
// RIP owns. It is the same quantity the reference's own `InsertTime` column gives, reduced the
// same way (sim/modules/validate/include/netlab/validate/opnet_rtable.hpp, RtableTimeMapping).
// The only prefixes RIP can own here are the link prefixes, so looking those up is the whole
// table. Returns a negative value when the router owns no RIP route at all, which the caller must
// refuse rather than report as 0.
double fib_rip_convergence_time(process::Network& net, process::ObjId ip_module, std::size_t routers) {
    const process::ProcessorModule* m = net.module(ip_module);
    if (m == nullptr) return -1.0;
    const auto* md = static_cast<const ip::ModuleData*>(m->modmem());
    if (md == nullptr) return -1.0;
    double latest = -1.0;
    for (std::size_t link = 1; link <= routers - 1; ++link) {
        const auto prefix = netaddr::Ipv4Prefix::parse(rip_link_prefix(link));
        if (!prefix) continue;
        const ip::RouteEntry* e = md->fib.find(*prefix);
        if (e == nullptr || e->proto != ip::RouteProto::Rip) continue;
        const double t = e->insert_time.seconds();
        if (t > latest) latest = t;
    }
    return latest;
}

}  // namespace

Result<RunOutcome> run_rip_convergence(const RunRequest& rq) {
    const ValidationCase& c = *rq.kase;
    const double routers_d = param_or(c.model.params, "routers", 5);
    if (!(routers_d >= 3 && routers_d <= 12))
        return fail(Errc::InvalidArgument, "parameter 'routers' must be in [3, 12]");
    const auto routers = static_cast<std::size_t>(routers_d);
    const double broken_d = param_or(c.model.params, "break_link", 2);
    if (!(broken_d >= 1 && broken_d <= routers_d - 1))
        return fail(Errc::InvalidArgument, "parameter 'break_link' is not one of the links");
    const auto broken = static_cast<std::size_t>(broken_d);
    const double break_time = param_or(c.model.params, "break_time_s", 60.0);
    const double snapshot = param_or(c.model.params, "snapshot_s", 50.0);
    const double poison_snapshot = param_or(c.model.params, "poison_snapshot_s", 95.0);
    const double update_interval = param_or(c.model.params, "update_interval_s", 30.0);
    if (!(snapshot > 0 && snapshot < break_time))
        return fail(Errc::InvalidArgument, "'snapshot_s' must fall between 0 and 'break_time_s'");
    if (!(poison_snapshot > break_time && poison_snapshot < c.warmup_s))
        return fail(Errc::InvalidArgument,
                    "'poison_snapshot_s' must fall between 'break_time_s' and the end of the "
                    "warm-up, so that it sees the poisoned state and not the window");
    if (!(break_time < c.warmup_s))
        return fail(Errc::InvalidArgument,
                    "'break_time_s' must fall before the warm-up ends, so that the measurement "
                    "window sees the post-break steady state only");

    process::Network net({.seed = rq.seed, .partitions = 1, .threads = rq.threads});
    ip::register_models(net);
    rip::register_models(net);
    (void)net.models().add<udp::UdpProcess>(std::string(udp::kUdpModel));
    // The two simulation attributes `rip_v3` declares, then the one change this case makes to
    // them: simulation efficiency OFF, so that the route timers run and the regular-update chain
    // does not stop at 65 s. Everything else is the reference model's shipped default.
    rip::apply_sim_attr_defaults(net);
    rip::disable_sim_efficiency(net);

    std::vector<process::ObjId> ip_mod;
    for (std::size_t i = 0; i < routers; ++i) {
        ip::NodeIpConfig ipcfg;
        ipcfg.gateway = true;
        if (i >= 1) ipcfg.interfaces.push_back(rip_iface("IF0", dotted(i, 2), 24));
        if (i + 1 <= routers - 1) ipcfg.interfaces.push_back(rip_iface("IF1", dotted(i + 1, 1), 24));
        ipcfg.loopbacks.push_back(ip::default_loopback());
        ipcfg.processing.forwarding_rate = -1;  // Efficiency Mode: no CPU delay
        ipcfg.multipath_threshold = -1;

        rip::RipConfig ripcfg;
        ripcfg.processes.front().timers.update_interval = update_interval;
        for (const ip::IfaceConfig& f : ipcfg.interfaces) {
            rip::IfaceRowConfig row;
            row.name = f.name;
            row.status = true;
            ripcfg.interfaces.push_back(row);
        }

        const auto node = net.add_node("r" + std::to_string(i), 0);
        if (!node) return fail(Errc::Run, "cannot create the RIP routers");
        // Creation order is part of the node model: a module's events at one instant are ordered
        // by objid, so `udp` must exist before `ip` for UDP's own initialisation to run before
        // IP's wake-up phases reach RIP (sim/docs/rip.md, "Two facts about the harness").
        const auto rip_m = add_proc(net, *node, "rip", rip::kModelRipV3);
        const auto udp_m = add_proc(net, *node, "udp", udp::kUdpModel);
        const auto encap = add_proc(net, *node, "ip_encap", ip::kModelEncap);
        const auto ip_m = add_proc(net, *node, "ip", ip::kModelDispatch);
        if (rip_m == process::kInvalidObjId || udp_m == process::kInvalidObjId ||
            encap == process::kInvalidObjId || ip_m == process::kInvalidObjId)
            return fail(Errc::Run, "cannot create a RIP router's modules");
        join(net, rip_m, udp_m, 0, 0, 0, 0);
        join(net, udp_m, encap, 1, 0, 0, 1);
        join(net, encap, ip_m, 1, 0, 0, 1);
        ip::apply_config(net, ip_m, ipcfg);
        rip::apply_config(net, rip_m, ripcfg);
        ip_mod.push_back(ip_m);
    }

    // The links: one stream pair per direction between two `ip` modules, with the interface index
    // carried on the stream exactly as sim/modules/ip's own harness does it.
    for (std::size_t i = 0; i + 1 < routers; ++i) {
        const auto a_if = static_cast<std::int32_t>(right_index(i));
        const auto b_if = static_cast<std::int32_t>(kLeftIndex);
        auto s1 = net.add_stream(
            ip_mod[i], ip_mod[i + 1],
            process::StreamAttrs{a_if + 1, b_if + 1, SimTime{}, process::IntrptMethod::Scheduled});
        auto s2 = net.add_stream(
            ip_mod[i + 1], ip_mod[i],
            process::StreamAttrs{b_if + 1, a_if + 1, SimTime{}, process::IntrptMethod::Scheduled});
        if (!s1 || !s2) return fail(Errc::Run, "cannot connect two RIP routers");
        net.set_attr(*s1, "ip addr index", process::AttrValue{static_cast<std::int64_t>(a_if)});
        net.set_attr(*s2, "ip addr index", process::AttrValue{static_cast<std::int64_t>(b_if)});
        net.set_attr(*s1, "ip addr index dest", process::AttrValue{static_cast<std::int64_t>(b_if)});
        net.set_attr(*s2, "ip addr index dest", process::AttrValue{static_cast<std::int64_t>(a_if)});
    }

    // The break: both routers of the link see their interface go down at the same instant, which
    // is what a duplex link failure is on the reference side.
    const std::size_t left = broken - 1;
    if (!ip::post_iface_event(net, ip_mod[left], static_cast<std::int32_t>(right_index(left)), true,
                              SimTime::from_seconds(break_time)))
        return fail(Errc::Run, "cannot schedule the link failure on the left router");
    if (!ip::post_iface_event(net, ip_mod[broken], static_cast<std::int32_t>(kLeftIndex), true,
                              SimTime::from_seconds(break_time)))
        return fail(Errc::Run, "cannot schedule the link failure on the right router");

    // Run in two stages so that the pre-break converged table can be read at `snapshot_s`. The
    // second stage continues the same run: nothing is restarted and no statistic is disturbed.
    if (auto r = net.run_until(SimTime::from_seconds(snapshot), false); !r)
        return fail(Errc::Run, "the RIP run was refused by the engine before the snapshot");
    std::vector<std::vector<double>> pre(routers);
    std::vector<double> converged_at(routers, -1.0);
    for (std::size_t i = 0; i < routers; ++i) {
        pre[i] = fib_metrics(net, ip_mod[i], routers);
        converged_at[i] = fib_rip_convergence_time(net, ip_mod[i], routers);
        // Every router in a line of three or more learns at least one route, so no RIP route at
        // the snapshot means the run did not converge at all - a failure to report, not a zero to
        // average into a timing distribution (the reference side refuses the same case).
        if (converged_at[i] < 0.0)
            return fail(Errc::Run, "router r" + std::to_string(i) + " holds no RIP route at the " +
                                       "pre-break snapshot, so it never converged");
    }

    // The second snapshot: the poisoned state. By now every triggered update carrying the break
    // has landed (the last of them at break + 2 x the triggered-update delay bound) and no flush
    // timer has fired yet (the first of them at break + the delay bound + the route timeout), so
    // this is the one instant at which the propagation of the break is visible as a TABLE rather
    // than as an event. It is also where the re-convergence time is read: the routes RIP owns
    // here are the poisoned ones, and their install time is when the news arrived.
    if (auto r = net.run_until(SimTime::from_seconds(poison_snapshot), false); !r)
        return fail(Errc::Run, "the RIP run was refused by the engine before the poison snapshot");
    std::vector<std::vector<double>> poisoned(routers);
    std::vector<double> heard_at(routers, -1.0);
    for (std::size_t i = 0; i < routers; ++i) {
        poisoned[i] = fib_metrics(net, ip_mod[i], routers);
        heard_at[i] = fib_rip_convergence_time(net, ip_mod[i], routers);
    }

    if (auto r = net.run_until(SimTime::from_seconds(c.duration_s), true); !r)
        return fail(Errc::Run, "the RIP run was refused by the engine");
    const auto errors = net.errors();
    if (!errors.empty())
        return fail(Errc::Run, "the RIP run reported an error: " + errors.front().message);

    std::vector<std::vector<double>> post(routers);
    for (std::size_t i = 0; i < routers; ++i) post[i] = fib_metrics(net, ip_mod[i], routers);

    auto w = make_run_writer(rq);
    if (!w) return std::unexpected(w.error());
    if (auto r = net.write_results(*w); !r)
        return fail(Errc::Io, "writing results failed: " + r.error().message);
    if (auto r = w->close(); !r)
        return fail(Errc::Io, "closing the run directory failed: " + r.error().message);

    RunOutcome out;
    out.seed = rq.seed;
    out.dir = rq.out_dir;
    out.events = net.sim().events_executed();
    // A line of routers joined by zero-delay streams has no lookahead between neighbours, so the
    // model occupies one partition however many are requested.
    out.partitions = 1;
    out.threads = rq.threads == 0 ? 1u : rq.threads;
    for (std::size_t i = 0; i < routers; ++i) {
        for (std::size_t link = 1; link <= routers - 1; ++link) {
            out.derived[rip_fib_metric_key(i, link, RipSnapshot::PreBreak)] = pre[i][link];
            out.derived[rip_fib_metric_key(i, link, RipSnapshot::Poisoned)] = poisoned[i][link];
            out.derived[rip_fib_metric_key(i, link, RipSnapshot::PostBreak)] = post[i][link];
        }
        out.derived[rip_convergence_time_key(i)] = converged_at[i];
        // The same reduction at the poisoned snapshot. It is published so that it can be read
        // with `run-stats`, and it is deliberately NOT one of the case's compared statistics:
        // issue R-V2 in sim/docs/rip.md is that the two simulators' install-time columns do not
        // answer the same question once a route has been poisoned. The reference RE-STAMPS the
        // entry when the triggered update replaces it at metric 16, so its number is the instant
        // the break arrived; our FIB keeps the stamp of the original install, so ours is still
        // the pre-break convergence time. Both are self-consistent and they are not the same
        // quantity, so comparing them would be comparing two different definitions.
        //
        // Only the routers that HEAR about the break can have such a number at all: the two that
        // own an end of the broken link detected it themselves and deleted the routes they had
        // learned through the dead interface rather than poisoning them, so on BOTH sides their
        // table holds no RIP row to read a time out of (MEASURED on both; it is what the -1
        // entries of the poisoned snapshot say). A negative value is refused rather than reported
        // as 0, exactly as at the pre-break snapshot.
        if (!rip_hears_poison(routers, i, broken)) continue;
        if (heard_at[i] < 0.0)
            return fail(Errc::Run,
                        "router r" + std::to_string(i) +
                            " holds no RIP route at all at the poisoned snapshot, so the break "
                            "was over-propagated");
        out.derived[rip_poison_time_key(i)] = heard_at[i];
    }
    return out;
}

// ================================================================================================
// The case
// ================================================================================================
ValidationCase rip_convergence_case() {
    ValidationCase c;
    c.id = "rip-convergence";
    c.title = "RIP on a line of routers: converged tables, re-convergence and update traffic";
    c.description =
        "Five pure serial routers in a line, RIP running on every connected interface with the "
        "reference model's own defaults (Version 1, split horizon with poison reverse, cost 1, "
        "update interval 30 s, start time uniform(5, 10) s, triggered-update delay uniform(1, 5) "
        "s), and simulation efficiency DISABLED so that the update chain and the route timers run "
        "for the whole run. Link 2 - the one between r1 and r2 - is broken at 60 s, which "
        "partitions the line; the break propagates by triggered updates and poisoned routes, and "
        "the measurement window sees the post-break steady state only. What is compared: the "
        "converged forwarding table of every router BEFORE the break (one hop count per prefix, "
        "which must agree exactly) and AFTER it, the steady-state RIP traffic the network "
        "generates and the part of it that is delivered, and the number of update messages three "
        "routers send and two receive. The traffic numbers are exact rather than statistical: in "
        "steady state each router sends one message per active interface every update interval, "
        "and under split horizon with poison reverse that message carries every entry of its "
        "route table, so the bits per round are a closed form of the converged tables. The random "
        "start times decide only WHERE in the window each round falls, not how many there are - "
        "the window is a whole number of update intervals. The mid-break snapshot is what makes "
        "the re-convergence comparable: a router that HEARS about the break holds the prefix at "
        "metric 16 until its route timeout, while the two routers that own an end of the dead "
        "link detected the failure themselves and deleted what they had learned through it, and "
        "the final table - which shows no route either way - has lost that distinction.";
    c.model.kind = ModelKind::Builtin;
    c.model.builder = "rip-convergence";
    // Every parameter and why it has this value: sim/validation/cases/rip-convergence.md.
    c.model.params = {{"routers", 5.0},
                      {"break_link", 2.0},
                      {"break_time_s", 60.0},
                      {"snapshot_s", 50.0},
                      // The centre of the interval in which every router holds the full poisoned
                      // state: no earlier than break + 2 x the 5 s triggered-update bound (70 s,
                      // when the last router can still be learning) and no later than break +
                      // the 1 s lower bound + the 60 s route timeout (121 s, when the first flush
                      // can fire). MEASURED 2026-12-10 on the reference side: a route poisoned at
                      // 61.807 s is still in the table at 120 s and gone at 122 s, i.e. flushed
                      // at poison + 60 s exactly.
                      {"poison_snapshot_s", 95.0},
                      {"update_interval_s", 30.0},
                      {"link_rate_bps", 44736000.0},
                      {"link_delay_s", 0.0}};
    // Twenty seeds: pi's first twenty four-digit decimal blocks. Not a pretty list - a
    // DELIBERATELY structureless one, and the reason is measured.
    //
    // The first capture of this case used 1, 9001, ..., 153001, an arithmetic progression, which
    // is what sim/docs/validation.md section 12 recommended at the time. MEASURED 2026-12-10
    // (section 12.1): the reference simulator's seeding is affine in the seed, so an arithmetic
    // seed list makes each router's RIP start time an arithmetic progression modulo its
    // uniform(5, 10) s support - eighteen consecutive increments equal to four decimals at every
    // router we can observe. That is a rank-1 lattice, not twenty replications: at r1 it covered
    // 61 % of the support, never sampled (7.10, 9.35) s, and biased the twenty-run mean start
    // time to 7.11 s against the model's 7.50 s - a bias the size of the differences this case
    // reports. The Welch/TOST pair of section 2 assumes independent replications on BOTH sides,
    // so with that list the convergence times' p-values were not the quantities they were
    // printed as.
    //
    // This list was declared in sim/docs/validation.md section 12.1 and committed BEFORE its own
    // draws were measured (two commits before the capture), and the measurement it then had to
    // pass looked only at those draws - a 12 s run per seed, which ends 48 s before the break and
    // contains no compared statistic of this case. It passed: no two successive differences agree
    // even once at any of the five routers, the largest gap in the support is 0.275 against the
    // old list's 0.45, and every sample standard deviation is within 12 % of a uniform sample's.
    // Nothing here was chosen after a result was seen, and the history is the proof.
    //
    // Why four-digit blocks of pi: zero degrees of freedom (anybody can regenerate the list),
    // no arithmetic structure at any lag, and a range that keeps the seeds small - the one place
    // the reference's seed map was measured NOT to be affine is around the small seeds.
    c.seeds = {1415, 9265, 3589, 7932, 3846, 2643, 3832, 7950, 2884, 1971, 6939, 9375,
               1058, 2097, 4944, 5923, 781,  6406, 2862, 899,  8628, 348,  2534, 2117,
               679,  8214, 8086, 5132, 8230, 6647, 938,  4460, 9550, 5822, 3172, 5359,
               4081, 2848, 1117, 4502, 8410, 2701, 9385, 2110, 5559, 6446, 2294, 8954,
               9303, 8196, 4428, 8109, 7566, 5933, 4461, 2847, 5648, 2337, 8678, 3165};
    // The window is six whole update intervals and neither edge can fall on an update instant:
    // the instants are start_i + 30k with start_i drawn from a continuous uniform(5, 10), so a
    // coincidence has probability zero - and the 5 ms offset keeps both edges off the whole
    // seconds a reference clock's own drift is most likely to straddle (step 4 of "adding a case"
    // in sim/docs/validation.md).
    c.warmup_s = 150.005;
    c.duration_s = 330.005;
    c.partitions = 1;
    c.threads = 1;

    constexpr std::size_t routers = 5, broken = 2;
    const double window = c.duration_s - c.warmup_s;
    const double rounds = window / 30.0;  // exactly 6

    char buf[768];
    std::snprintf(buf, sizeof buf,
                  "exact: %.17g bits per update round over the whole network, %g rounds in the "
                  "%.17g s window, so %.17g bits/s. One message per active interface per round, "
                  "32 + 160 x (route table entries) bits each. A FAILED interface still sources "
                  "its message: rip_link_fail poisons the routes learned on it and leaves its "
                  "operational mode Active (spec-rip.md 13.3), which is why the sent figure "
                  "exceeds the delivered one.",
                  rip_round_bits_sent(routers, broken), rounds, window,
                  rip_round_bits_sent(routers, broken) * rounds / window);
    c.stats.push_back(stat("(global)", "RIP.Traffic Sent (bits/sec)", Reduction::SumPerTime,
                           "RIP traffic sent", "bits/sec",
                           EquivalenceBand{.absolute = 1e-9, .relative = 1e-12},
                           "RIP.Traffic Sent (bits/sec)", buf));
    std::snprintf(buf, sizeof buf,
                  "exact: %.17g bits per update round delivered, %g rounds in the %.17g s window, "
                  "so %.17g bits/s. The difference from the sent figure is what the two "
                  "interfaces of the broken link keep putting on a dead wire.",
                  rip_round_bits_received(routers, broken), rounds, window,
                  rip_round_bits_received(routers, broken) * rounds / window);
    c.stats.push_back(stat("(global)", "RIP.Traffic Received (bits/sec)", Reduction::SumPerTime,
                           "RIP traffic received", "bits/sec",
                           EquivalenceBand{.absolute = 1e-9, .relative = 1e-12},
                           "RIP.Traffic Received (bits/sec)", buf));

    // Per-router message counts. `Sum` and not `Count`: the statistic is written as 1.0 followed
    // by 0.0 at the same instant (the impulse convention of sim/docs/ip.md), so the sum is the
    // number of messages while the sample count is twice it.
    for (std::size_t i : {std::size_t{0}, std::size_t{1}, std::size_t{3}}) {
        std::snprintf(buf, sizeof buf,
                      "exact: %zu active interfaces x %g rounds = %g messages.%s",
                      rip_active_interfaces(routers, i), rounds,
                      static_cast<double>(rip_active_interfaces(routers, i)) * rounds,
                      i == broken - 1 ? " r1 owns one end of the broken link, so this number is "
                                        "the case's test of what a failed interface does: it "
                                        "keeps sourcing updates onto a dead wire."
                                      : "");
        c.stats.push_back(stat("r" + std::to_string(i) + ".rip", "RIP.Traffic Sent (packets/sec)",
                               Reduction::Sum, "messages sent by r" + std::to_string(i), "messages",
                               EquivalenceBand{.absolute = 1e-9},
                               "...net.r" + std::to_string(i) + ".rip.RIP.Traffic Sent (packets/sec)",
                               buf));
    }
    for (std::size_t i : {std::size_t{0}, std::size_t{4}}) {
        std::snprintf(buf, sizeof buf,
                      "exact: %zu interfaces that still carry traffic x %g rounds = %g messages.",
                      rip_live_interfaces(routers, i, broken), rounds,
                      static_cast<double>(rip_live_interfaces(routers, i, broken)) * rounds);
        c.stats.push_back(
            stat("r" + std::to_string(i) + ".rip", "RIP.Traffic Received (packets/sec)",
                 Reduction::Sum, "messages received by r" + std::to_string(i), "messages",
                 EquivalenceBand{.absolute = 1e-9},
                 "...net.r" + std::to_string(i) + ".rip.RIP.Traffic Received (packets/sec)", buf));
    }

    // The routing tables. One derived number per (router, prefix) per snapshot: the metric the
    // router's forwarding table holds, or -1 when it holds no route for the prefix. This is the
    // comparison the case exists for - a hop count is an integer and has to agree exactly - and
    // it is `derived` because no statistic of any module publishes a route's metric. On the
    // reference side the same numbers come out of the OT report the run writes when the
    // simulation attribute "IP Routing Table Export/Import" is 1, not out of a vector probe.
    for (RipSnapshot snap : {RipSnapshot::PreBreak, RipSnapshot::Poisoned, RipSnapshot::PostBreak})
        for (std::size_t i = 0; i < routers; ++i)
            for (std::size_t link = 1; link <= routers - 1; ++link) {
                double expect = 0;
                const char* when = "";
                const char* tag = "";
                switch (snap) {
                    case RipSnapshot::PreBreak:
                        expect = rip_metric_pre_break(routers, i, link);
                        when = "at 50 s, after the initial convergence and before the break";
                        tag = "pre ";
                        break;
                    case RipSnapshot::Poisoned:
                        expect = rip_metric_poisoned(routers, i, link, broken);
                        when = "at 95 s, after every triggered update carrying the break has "
                               "landed and before the first flush timer fires";
                        tag = "mid ";
                        break;
                    case RipSnapshot::PostBreak:
                        expect = rip_metric_post_break(routers, i, link, broken);
                        when = "at the end of the run, after the re-convergence";
                        tag = "post ";
                        break;
                }
                std::string what;
                if (expect == kRipAbsentMetric)
                    what = "no route";
                else if (expect == kRipPoisonMetric)
                    what = "metric 16 (poisoned: held, and known unreachable)";
                else if (expect == 0.0)
                    what = "0 (directly connected)";
                else
                    what = "metric " + std::to_string(static_cast<int>(expect));
                std::snprintf(buf, sizeof buf,
                              "exact: %s. Read out of r%zu's forwarding table %s; -1 means the "
                              "table holds no route for the prefix, which is what a partitioned "
                              "line, a poisoned-and-flushed route and a failed interface's own "
                              "connected route all come to. 16 is RIP's infinity and is a route "
                              "the table still holds - the two are different states and the "
                              "mid-run snapshot is where they are told apart.",
                              what.c_str(), i, when);
                c.stats.push_back(derived_stat(
                    "r" + std::to_string(i) + ".ip",
                    "Harness.FIB metric " + rip_link_prefix(link) + " (" +
                        std::string(rip_snapshot_tag(snap)) + ")",
                    Reduction::Last,
                    std::string(tag) + "r" + std::to_string(i) + " -> " + rip_link_prefix(link),
                    "hops", EquivalenceBand{.absolute = 1e-9}, buf));
            }

    // The one comparison of this case that is statistical rather than exact: WHEN each router's
    // table reached the converged state, read on both sides as the latest install time over the
    // routes RIP owns in the pre-break table. It is random on both sides - a start time drawn
    // from uniform(5, 10) per router, plus one uniform(1, 5) triggered-update delay per hop the
    // news travels - and the two simulators share no random stream, so seed 1 means nothing in
    // common and only the DISTRIBUTION the twenty seeds sample can be compared.
    //
    // The band, sized from the measured spread of the REFERENCE side alone and written down
    // before our own numbers were looked at (MEASURED 2026-12-10, 20 seeds): the per-router
    // standard deviation runs from 1.38 s (r2, the middle router, which hears from both sides)
    // to 2.92 s (r0, three hops from the far end), and the means from 8.29 s to 13.09 s. With
    // n = 20 per side the 95% confidence interval of a difference of means is about
    // t * sqrt(2) * sd / sqrt(20) = 2.02 * 1.414 * 2.92 / 4.47 = 1.87 s wide at the worst router,
    // so a band below that could never conclude equivalence however well the two agreed - the
    // case would be inconclusive by construction. 2.5 s is 1.34 x that figure, and half the 5 s
    // width of the start-time window that generates the spread in the first place. It is a weak
    // claim and says so: it can detect a mean that is off by more than half an update-start
    // window, and nothing finer.
    for (std::size_t i = 0; i < routers; ++i) {
        if (i == routers / 2)
            // The MIDDLE router is the one of the five that does have a closed form, and the
            // case compares it against the reference AND against that form. It is one hop from
            // both of its neighbours, each neighbour's first update carries that neighbour's
            // connected prefix, and a route is installed the instant the update carrying it
            // arrives - MEASURED on the reference side as 40 one-hop observations with a mean lag
            // of +0.00012 s and a worst case of 0.00054 s, i.e. zero to the last digit its
            // InsertTime column prints. So the reduction is the maximum of two independent
            // uniform(5, 10) draws: mean 25/3 = 8.3333 s, sd 5/sqrt(18) = 1.1785 s. Both sides
            // agree with it (ours over 1000 runs: 8.3709, +1.05 standard errors; the reference
            // over 60: 8.559, +1.69), which is a better statement than either agreeing with the
            // other - see sim/docs/validation.md 12.2.
            std::snprintf(buf, sizeof buf,
                          "closed form: the maximum of the two neighbours' uniform(5, 10) s start "
                          "times, mean 25/3 = 8.3333 s and sd 1.1785 s, because r%zu is one hop "
                          "from both and the reference's install lag is measured at 0.00012 s. "
                          "Compared as a distribution over the 60 seeds, not seed by seed. "
                          "Reference side: the latest InsertTime over r%zu's RIP rows in the OT "
                          "forwarding-table export at the 50 s snapshot; our side: the same "
                          "reduction over our own FIB's insert times.",
                          i, i);
        else
            std::snprintf(buf, sizeof buf,
                          "no closed form: the sum of a uniform(5, 10) start and one uniform(1, 5) "
                          "triggered-update delay per hop, placed in a 30 s update cycle. Compared "
                          "as a distribution over the 60 seeds, not seed by seed. Reference side: "
                          "the latest InsertTime over r%zu's RIP rows in the OT forwarding-table "
                          "export at the 50 s snapshot; our side: the same reduction over our own "
                          "FIB's insert times.",
                          i);
        c.stats.push_back(derived_stat("r" + std::to_string(i) + ".ip",
                                       std::string(kRipConvergenceTimeStat), Reduction::Last,
                                       "r" + std::to_string(i) + " converged at", "s",
                                       EquivalenceBand{.absolute = 2.5}, buf));
    }

    // The RE-convergence TIME is deliberately absent from this list, and that absence is a
    // measured result rather than a missing channel. The break IS timestamped on the reference
    // side: a router that hears about it installs the prefix again at metric 16 and the OT
    // report's InsertTime column is re-stamped with the instant the triggered update arrived
    // (MEASURED 2026-12-10, seed 1: r0's 192.0.2.0/24 reads 10.576 s in the pre-break table and
    // 61.807 s in the poisoned one - the same route, the same run family, a new stamp). Our FIB
    // updates the entry in place and keeps the original install time, so the same reduction of
    // the same column gives us the pre-break convergence time instead. The two numbers are each
    // self-consistent and they answer different questions, so comparing them would compare two
    // definitions rather than two simulators. It is issue R-V2 in sim/docs/rip.md, our side's
    // number is published for inspection by the runner anyway, and what the case compares
    // instead is the one thing both sides agree the table should SAY - the 20 metrics of the
    // poisoned snapshot above, where a held-and-poisoned 16 and an absent -1 are told apart.
    //
    // The jitter itself, which is what a re-convergence time would be measured against, does
    // have a closed form and is stated here so the capture can be checked against it: the
    // detector reacts at the break instant and every hop adds one triggered-update delay drawn
    // from uniform(1, 5), so a router h hops from the nearer end of the broken link hears at
    // break + the sum of h such draws - mean 3h, sd sqrt(h x 16/12), uniform on [1, 5] at one hop
    // and triangular on [2, 10] at two. The reference's own numbers match it: over 20 seeds r0
    // and r3 are one hop out and r4 is two.

    c.opnet_scenario = "NLRIP5";
    c.opnet_probe = "NLRIP5";
    c.opnet_record_gstats = false;
    // Two preferences the reference run cannot do without. MEASURED 2026-12-10: an unknown
    // `-name value` pair on the batch runner's command line becomes a model preference, which is
    // where op_ima_sim_attr_get looks, so a simulation attribute really is settable from a batch
    // run. Without the first the reference's RIP stops scheduling updates at 65 s and never ages
    // a route, which is its shipped default and would make the whole measurement window silent;
    // without the second no router writes its forwarding table anywhere a batch run can read.
    c.opnet_sim_attrs = {{"RIP Sim Efficiency", "0"}, {"IP Routing Table Export/Import", "1"}};
    c.opnet_note =
        "The reference scenario is built by an EMA program, not in the GUI: `nlrip.em.c` under "
        "~/netlab-oracles/opnet/ema/ writes NLRIP5.nt.m and NLRIP5.pb.m into the model directory. "
        "What it builds: a fixed subnet 'net' holding five `slip8_gtwy_adv` routers r0..r4 joined "
        "by four `PPP_DS3` duplex point-to-point links l0..l3 (l<i> joins r<i>'s interface IF1 to "
        "r<i+1>'s IF0, i.e. the transmitter/receiver pair pt_1_0/pr_1_0 to pt_0_0/pr_0_0), each "
        "link with an explicit data rate of 44736000 bit/s and an explicit propagation delay of "
        "0, plus one 'Failure Recovery' controller node whose Link Failure/Recovery Specification "
        "fails l1 at 60 s. NOTHING on the routers is configured: every RIP and IP attribute is a "
        "shipped default, which is the point - the netlab side sets those same defaults "
        "explicitly. The addresses are the ones the reference's IP auto-addressing assigns, "
        "192.0.<k>.0/24 per link in link-creation order, and the netlab side uses the same ones "
        "so that a prefix names the same link on both sides. Two preferences must be passed to "
        "the batch runner: -\"RIP Sim Efficiency\" 0, without which the update chain stops at "
        "65 s, and -\"IP Routing Table Export/Import\" 1, which makes every router export its "
        "forwarding table to the OT report file at the end of the simulation - that file, "
        "converted with op_res_to_xml, is where the reference's routing tables, their metrics and "
        "their insert times come from. The seven vector statistics come through the probe route "
        "(-probe NLRIP5) with capture mode \"normal\" on every probe.";
    return c;
}

}  // namespace netlab::validate
