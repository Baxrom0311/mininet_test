#include "case_ospf_convergence.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <string>

#include "netlab/ip/config.hpp"
#include "netlab/ip/module_data.hpp"
#include "netlab/ip/processes.hpp"
#include "netlab/ospf/convergence.hpp"
#include "netlab/ospf/model.hpp"
#include "netlab/ospf/processes.hpp"
#include "netlab/ospf/stats.hpp"
#include "netlab/process/module.hpp"
#include "netlab/results/writer.hpp"

namespace netlab::validate {
namespace {

namespace pr = netlab::process;

// The five links, with the addresses the reference simulator's own auto-addressing gave each
// interface. We do NOT auto-address: the reference is the oracle for the addresses and our side
// is configured with the same ones, so that "the cost to prefix X" names the same prefix on both
// sides.
//
// READ OFF the reference's own exported routing tables (the `Direct` rows, keyed by outgoing
// interface) and NOT guessed; the measurement and the earlier mistake are in
// sim/validation/cases/ospf-convergence.md ("Addresses"). The subnets are NOT numbered in link
// order: l12 is 192.0.0.0, l41 is 192.0.1.0, l13 is 192.0.2.0, l23 is 192.0.3.0 and l34 is
// 192.0.4.0, which is the order the reference's addressing visits the links in and nothing we
// control. Within a subnet the lower-numbered router holds .1.
constexpr std::array<OspfConvLink, kOspfConvLinks> kLinks = {{
    {"l12", 0, 1, 0, 0, 1.0e7, "192.0.0.0", "192.0.0.1", "192.0.0.2"},
    {"l23", 1, 2, 1, 0, 6.25e6, "192.0.3.0", "192.0.3.1", "192.0.3.2"},
    {"l34", 2, 3, 1, 0, 5.0e6, "192.0.4.0", "192.0.4.1", "192.0.4.2"},
    {"l41", 3, 0, 1, 1, 2.0e6, "192.0.1.0", "192.0.1.2", "192.0.1.1"},
    {"l13", 0, 2, 2, 2, 2.5e6, "192.0.2.0", "192.0.2.1", "192.0.2.2"},
}};

constexpr const char* kRouterNames[kOspfConvRouters] = {"r1", "r2", "r3", "r4"};

// The statistic keys of the three derived numbers, spelled once.
constexpr const char* kDerivedOwner = "harness";
constexpr const char* kStatRouterLsas = "OSPF.Router-LSAs in the area 0 database";
constexpr const char* kStatRouteCount = "OSPF.Network routes after re-convergence";
constexpr const char* kStatCostSum = "OSPF.Sum of route costs after re-convergence";

std::string derived_key(const char* name, Reduction red) {
    return StatKey{kDerivedOwner, name, red}.to_string();
}

double param_of(const Params& p, const std::string& key, double fallback) { return param_or(p, key, fallback); }

// The same two shorthands cases.cpp uses, local to this case so that file keeps its one line.
StatTarget mk(std::string owner, std::string name, Reduction red, std::string title, std::string unit,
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

StatTarget mk_no_theory(std::string owner, std::string name, Reduction red, std::string title, std::string unit,
                        EquivalenceBand band, std::string opnet_pattern, std::string comment) {
    StatTarget t = mk(std::move(owner), std::move(name), red, std::move(title), std::move(unit), band,
                      std::move(opnet_pattern), std::move(comment));
    t.no_closed_form = true;
    return t;
}

StatTarget mk_derived(std::string owner, std::string name, Reduction red, std::string title, std::string unit,
                      EquivalenceBand band, std::string comment) {
    StatTarget t = mk(std::move(owner), std::move(name), red, std::move(title), std::move(unit), band, {},
                      std::move(comment));
    t.derived = true;
    return t;
}

}  // namespace

std::span<const OspfConvLink> ospf_conv_links() { return {kLinks.data(), kLinks.size()}; }

int ospf_conv_auto_cost(double reference_bw_bps, double rate_bps) {
    if (!(rate_bps > 0.0)) return 1;
    const double raw = std::floor(reference_bw_bps / rate_bps);
    if (!(raw > 0.0)) return 1;
    if (raw > 65535.0) return 65535;
    return static_cast<int>(raw);
}

namespace {

constexpr int kInf = std::numeric_limits<int>::max() / 4;

bool link_removed(std::span<const std::size_t> removed_links, std::size_t i) {
    return std::find(removed_links.begin(), removed_links.end(), i) != removed_links.end();
}

}  // namespace

std::vector<int> ospf_conv_router_distances(int from, double reference_bw_bps,
                                           std::span<const std::size_t> removed_links) {
    // Dijkstra by hand on four nodes: a full scan is cheaper than a heap and keeps the arithmetic
    // obvious. Only the distances are produced; the next hop is not part of any compared number.
    std::array<int, kOspfConvRouters> dist{};
    std::array<bool, kOspfConvRouters> done{};
    dist.fill(kInf);
    done.fill(false);
    dist[static_cast<std::size_t>(from)] = 0;
    for (std::size_t step = 0; step < kOspfConvRouters; ++step) {
        std::size_t best = kOspfConvRouters;
        for (std::size_t i = 0; i < kOspfConvRouters; ++i) {
            if (done[i] || dist[i] >= kInf) continue;
            if (best == kOspfConvRouters || dist[i] < dist[best]) best = i;
        }
        if (best == kOspfConvRouters) break;
        done[best] = true;
        for (std::size_t l = 0; l < kLinks.size(); ++l) {
            if (link_removed(removed_links, l)) continue;
            const int cost = ospf_conv_auto_cost(reference_bw_bps, kLinks[l].rate_bps);
            const auto a = static_cast<std::size_t>(kLinks[l].a);
            const auto b = static_cast<std::size_t>(kLinks[l].b);
            if (a == best && dist[best] + cost < dist[b]) dist[b] = dist[best] + cost;
            if (b == best && dist[best] + cost < dist[a]) dist[a] = dist[best] + cost;
        }
    }
    std::vector<int> out;
    out.reserve(kOspfConvRouters);
    for (int d : dist) out.push_back(d >= kInf ? -1 : d);
    return out;
}

std::vector<int> ospf_conv_costs(int from, double reference_bw_bps, std::span<const std::size_t> removed_links) {
    const std::vector<int> dist = ospf_conv_router_distances(from, reference_bw_bps, removed_links);
    const auto removed = [&](std::size_t i) { return link_removed(removed_links, i); };
    const auto reach = [&](std::size_t i) { return dist[i] < 0 ? kInf : dist[i]; };
    // The stub network of each surviving link: a point-to-point interface advertises its
    // subnet with the interface's own cost, so the prefix costs whichever of its two attachment
    // routers is cheaper to reach, plus that interface's cost (spec-ospf.md 8.7, 9.8).
    std::vector<int> out;
    out.reserve(kLinks.size());
    for (std::size_t l = 0; l < kLinks.size(); ++l) {
        if (removed(l)) {
            out.push_back(-1);
            continue;
        }
        const int cost = ospf_conv_auto_cost(reference_bw_bps, kLinks[l].rate_bps);
        const int via_a = reach(static_cast<std::size_t>(kLinks[l].a));
        const int via_b = reach(static_cast<std::size_t>(kLinks[l].b));
        const int best = std::min(via_a, via_b);
        out.push_back(best >= kInf ? -1 : best + cost);
    }
    return out;
}

// ---- the runner --------------------------------------------------------------------------------

Result<RunOutcome> run_ospf_convergence(const RunRequest& rq) {
    const ValidationCase& c = *rq.kase;
    const Params& p = c.model.params;
    const double ref_bw = param_of(p, "reference_bandwidth_bps", 1e8);
    const double prop_delay = param_of(p, "prop_delay_s", 1e-3);
    const double fail_time = param_of(p, "fail_time_s", 120.0);
    const double start_lo = param_of(p, "start_lo_s", 5.0);
    const double start_hi = param_of(p, "start_hi_s", 10.0);
    const double hello = param_of(p, "hello_interval_s", 10.0);
    const double dead = param_of(p, "dead_interval_s", 40.0);
    const double rxmt = param_of(p, "retransmit_interval_s", 5.0);
    const double transmit_delay = param_of(p, "transmit_delay_s", 1.0);
    const double spf_delay = param_of(p, "spf_delay_s", 5.0);
    const double spf_hold = param_of(p, "spf_hold_s", 10.0);
    const double idle_timer = param_of(p, "idle_timer_s", 5.0);
    const double stop_time = param_of(p, "ospf_stop_time_s", 260.0);
    const double mtu = param_of(p, "mtu_bytes", 1500.0);

    if (!(fail_time > c.warmup_s) || !(fail_time < c.duration_s)) {
        return fail(Errc::InvalidArgument,
                    "the link failure must happen inside the measurement window, so that the "
                    "re-convergence cycle is the one the window reduces");
    }
    if (!(c.duration_s <= stop_time)) {
        return fail(Errc::InvalidArgument,
                    "the run must end at or before the OSPF stop time: past it the model stops "
                    "sending Hellos and recalculating, and both sides' statistics go flat");
    }

    ospf::clear_ospf_setups();
    pr::Network net({.seed = rq.seed, .partitions = rq.partitions, .threads = rq.threads});
    ip::register_models(net);
    ospf::register_models(net.models());
    ospf::register_formats(net.formats());

    struct Node {
        pr::ObjId node = pr::kInvalidObjId;
        pr::ObjId ospf = pr::kInvalidObjId;
        pr::ObjId encap = pr::kInvalidObjId;
        pr::ObjId ip = pr::kInvalidObjId;
    };
    std::array<Node, kOspfConvRouters> nodes{};
    const std::uint32_t parts = rq.partitions == 0 ? 1u : rq.partitions;
    std::vector<kernel::PartitionId> placed;

    for (std::size_t i = 0; i < kOspfConvRouters; ++i) {
        const auto part = static_cast<kernel::PartitionId>(i % parts);
        placed.push_back(part);
        auto n = net.add_node(kRouterNames[i], part);
        if (!n) return fail(Errc::Run, "cannot create router node");
        Node& h = nodes[i];
        h.node = *n;
        pr::ModuleAttrs ospf_attrs;
        ospf_attrs.process_model = std::string(ospf::OspfRoot::kModelName);
        pr::ModuleAttrs encap_attrs;
        encap_attrs.process_model = std::string(ip::kModelEncap);
        pr::ModuleAttrs ip_attrs;
        ip_attrs.process_model = std::string(ip::kModelDispatch);
        auto o = net.add_module(h.node, "ospf", pr::ModuleKind::Processor, ospf_attrs);
        auto e = net.add_module(h.node, "ip_encap", pr::ModuleKind::Processor, encap_attrs);
        auto d = net.add_module(h.node, "ip", pr::ModuleKind::Processor, ip_attrs);
        if (!o || !e || !d) return fail(Errc::Run, "cannot create the router's modules");
        h.ospf = *o;
        h.encap = *e;
        h.ip = *d;
        // ospf <-> ip_encap on stream 0 of both; ip_encap <-> ip on index 1 / 0 (spec 17.3).
        (void)net.add_stream(h.ospf, h.encap, pr::StreamAttrs{0, 0, SimTime{}, pr::IntrptMethod::Scheduled});
        (void)net.add_stream(h.encap, h.ospf, pr::StreamAttrs{0, 0, SimTime{}, pr::IntrptMethod::Scheduled});
        (void)net.add_stream(h.encap, h.ip, pr::StreamAttrs{1, 0, SimTime{}, pr::IntrptMethod::Scheduled});
        (void)net.add_stream(h.ip, h.encap, pr::StreamAttrs{0, 1, SimTime{}, pr::IntrptMethod::Scheduled});
    }

    // IP: one interface per link end, carrying the address the reference's own export shows on
    // that interface (kLinks), with the link's own rate as the interface speed - which is where
    // the OSPF auto cost comes from.
    for (std::size_t i = 0; i < kOspfConvRouters; ++i) {
        ip::NodeIpConfig cfg;
        cfg.gateway = true;
        cfg.processing.forwarding_rate = -1;  // no CPU delay: the reference's default too
        cfg.multipath_threshold = -1;
        // The interfaces of router i, in interface-index order.
        std::vector<const OspfConvLink*> mine(kOspfConvLinks, nullptr);
        std::size_t count = 0;
        for (const OspfConvLink& l : kLinks) {
            if (l.a == static_cast<int>(i)) {
                mine[static_cast<std::size_t>(l.a_if)] = &l;
                count = std::max(count, static_cast<std::size_t>(l.a_if) + 1);
            }
            if (l.b == static_cast<int>(i)) {
                mine[static_cast<std::size_t>(l.b_if)] = &l;
                count = std::max(count, static_cast<std::size_t>(l.b_if) + 1);
            }
        }
        for (std::size_t k = 0; k < count; ++k) {
            const OspfConvLink* l = mine[k];
            if (l == nullptr) return fail(Errc::Run, "the link table leaves an interface index unused");
            ip::IfaceConfig f;
            f.name = "IF" + std::to_string(k);
            f.address = l->a == static_cast<int>(i) ? l->a_address : l->b_address;
            f.subnet_mask = "255.255.255.0";
            f.mtu = static_cast<std::uint32_t>(mtu);
            f.speed = l->rate_bps;
            f.routing_protocols = 1u << 2;  // the OSPF bit
            cfg.interfaces.push_back(f);
        }
        cfg.loopbacks.push_back(ip::default_loopback());
        ip::apply_config(net, nodes[i].ip, cfg);

        // OSPF: one process, one area, every interface point-to-point in area 0.
        ospf::OspfSetup setup;
        setup.sim_efficiency = true;  // the reference model's own fall-back, with a 260 s stop
        setup.stop_time = stop_time;
        setup.routing_activity_idle_timer = idle_timer;
        setup.record_history = false;
        ospf::ProcessConfig pc;
        pc.tag = 1;
        // The reference's `Router ID` default is Auto Assigned, which takes IP's router id - the
        // first interface address. Spelling it out here makes our side independent of that
        // derivation; nothing this case compares depends on the value (no DR election, no
        // equal-cost tie), which the case notes record.
        pc.router_id_text = cfg.interfaces.front().address;
        pc.start_time_fixed.reset();
        pc.start_time_spec = "uniform (" + std::to_string(start_lo) + ", " + std::to_string(start_hi) + ")";
        pc.reference_bandwidth = ref_bw;
        pc.spf_lsa_driven = true;
        pc.spf_delay = spf_delay;
        pc.spf_hold_time = spf_hold;
        setup.processes = {pc};
        for (std::size_t k = 0; k < cfg.interfaces.size(); ++k) {
            ospf::InterfaceConfig ic;
            ic.name = cfg.interfaces[k].name;
            ic.iface_index = static_cast<std::int32_t>(k);
            ic.area = netaddr::Ipv4Address{};  // 0.0.0.0
            ic.type = ospf::InterfaceType::PtToPt;
            ic.router_priority = 1;
            ic.hello_interval = hello;
            ic.router_dead_interval = dead;
            ic.transmit_delay = transmit_delay;
            ic.retransmit_interval = rxmt;
            setup.interfaces.push_back(ic);
        }
        ospf::set_ospf_setup(nodes[i].ospf, std::move(setup));
    }

    // The links themselves: a stream pair between the two ip modules, carrying the propagation
    // delay. There is no transmission delay on our side; the case notes bound what that costs.
    const SimTime delay = SimTime::from_seconds(prop_delay);
    for (const OspfConvLink& l : kLinks) {
        const Node& a = nodes[static_cast<std::size_t>(l.a)];
        const Node& b = nodes[static_cast<std::size_t>(l.b)];
        auto s1 = net.add_stream(a.ip, b.ip,
                                 pr::StreamAttrs{l.a_if + 1, l.b_if + 1, delay, pr::IntrptMethod::Scheduled});
        auto s2 = net.add_stream(b.ip, a.ip,
                                 pr::StreamAttrs{l.b_if + 1, l.a_if + 1, delay, pr::IntrptMethod::Scheduled});
        if (!s1 || !s2) return fail(Errc::Run, "cannot connect two routers");
        net.set_attr(*s1, "ip addr index", pr::AttrValue{static_cast<std::int64_t>(l.a_if)});
        net.set_attr(*s2, "ip addr index", pr::AttrValue{static_cast<std::int64_t>(l.b_if)});
        net.set_attr(*s1, "ip addr index dest", pr::AttrValue{static_cast<std::int64_t>(l.b_if)});
        net.set_attr(*s2, "ip addr index dest", pr::AttrValue{static_cast<std::int64_t>(l.a_if)});
    }

    // The re-convergence event: the failed link goes down at `fail_time`, from both ends, exactly
    // as the reference's Failure Recovery utility fails a duplex link.
    const OspfConvLink& bad = kLinks[kOspfConvFailedLink];
    (void)ip::post_iface_event(net, nodes[static_cast<std::size_t>(bad.a)].ip, bad.a_if, true,
                               SimTime::from_seconds(fail_time));
    (void)ip::post_iface_event(net, nodes[static_cast<std::size_t>(bad.b)].ip, bad.b_if, true,
                               SimTime::from_seconds(fail_time));

    if (auto r = net.run_until(SimTime::from_seconds(c.duration_s)); !r)
        return fail(Errc::Run, "the OSPF run was refused by the engine");
    const auto errors = net.errors();
    if (!errors.empty()) return fail(Errc::Run, "the OSPF run reported an error: " + errors.front().message);

    auto w = make_run_writer(rq);
    if (!w) return std::unexpected(w.error());
    if (auto r = net.write_results(*w); !r) return fail(Errc::Io, "writing results failed: " + r.error().message);
    if (auto r = w->close(); !r) return fail(Errc::Io, "closing the run directory failed: " + r.error().message);

    RunOutcome out;
    out.seed = rq.seed;
    out.dir = rq.out_dir;
    out.events = net.sim().events_executed();
    out.partitions = static_cast<std::uint32_t>(
        std::set<kernel::PartitionId>(placed.begin(), placed.end()).size());
    out.threads = rq.threads == 0 ? 1u : rq.threads;

    // The three structural numbers: they are not statistics any module publishes, they are the
    // converged state of r1 read out of the model at the end of the run, so they are handed over
    // as derived values and the case declares them derived.
    {
        pr::ProcessorModule* m = net.module(nodes[0].ospf);
        if (m == nullptr || m->modmem() == nullptr) return fail(Errc::Run, "r1 has no OSPF module data");
        auto* md = static_cast<ospf::OspfModuleData*>(m->modmem());
        ospf::OspfRouter* r = md->router_at(0);
        if (r == nullptr) return fail(Errc::Run, "r1 has no OSPF router");
        double lsas = 0;
        if (ospf::OspfArea* area = r->find_area(netaddr::Ipv4Address{}); area != nullptr) {
            lsas = static_cast<double>(area->router_lsas.size());
        }
        double routes = 0;
        double cost_sum = 0;
        for (const ospf::RteEntry& e : r->table.current) {
            if (e.route_dest_type != ospf::RouteDestType::Network) continue;
            ++routes;
            cost_sum += static_cast<double>(e.cost);
        }
        out.derived[derived_key(kStatRouterLsas, Reduction::Last)] = lsas;
        out.derived[derived_key(kStatRouteCount, Reduction::Last)] = routes;
        out.derived[derived_key(kStatCostSum, Reduction::Last)] = cost_sum;
    }
    ospf::clear_ospf_setups();
    return out;
}

// ---- the case ---------------------------------------------------------------------------------

ValidationCase ospf_convergence_case() {
    ValidationCase c;
    c.id = "ospf-convergence";
    c.title = "OSPF adjacency, convergence and re-convergence on a single area";
    c.description =
        "Four routers in one OSPF area 0, joined by five point-to-point links whose rates make "
        "every auto cost an exact small integer (10, 16, 20, 50, 40) and leave no equal-cost tie. "
        "Each router starts its OSPF process at a uniform (5, 10) s draw, forms an adjacency on "
        "every interface, exchanges databases and runs SPF; at 120 s one link (r2-r3) fails from "
        "both ends and the network re-converges. What is compared: the OSPF control traffic a "
        "router sends and receives in the window, both as bits and as packets, so that a wrong "
        "packet size and a wrong packet count are different failures; the re-convergence duration "
        "the reference model's own routing-convergence package measures, at a router adjacent to "
        "the failure and at one two hops away; and the converged database and routing table - the "
        "number of router-LSAs, the number of network routes and the sum of their costs - which "
        "are exact integers and are recomputed from the topology by the tests.";
    c.model.kind = ModelKind::Builtin;
    c.model.builder = "ospf-convergence";
    c.model.params = {
        {"reference_bandwidth_bps", 1e8},
        {"rate_l12_bps", kLinks[0].rate_bps},
        {"rate_l23_bps", kLinks[1].rate_bps},
        {"rate_l34_bps", kLinks[2].rate_bps},
        {"rate_l41_bps", kLinks[3].rate_bps},
        {"rate_l13_bps", kLinks[4].rate_bps},
        {"prop_delay_s", 1e-3},
        {"fail_time_s", 120.0},
        {"start_lo_s", 5.0},
        {"start_hi_s", 10.0},
        {"hello_interval_s", 10.0},
        {"dead_interval_s", 40.0},
        {"retransmit_interval_s", 5.0},
        {"transmit_delay_s", 1.0},
        {"spf_delay_s", 5.0},
        {"spf_hold_s", 10.0},
        {"idle_timer_s", 5.0},
        {"ospf_stop_time_s", 260.0},
        {"mtu_bytes", 1500.0},
    };
    // Ten widely separated seeds, the same list on both sides so the replications are paired.
    // The quantities here are genuinely random - every router draws its start time from
    // uniform (5, 10) and every Hello carries uniform (0, HelloInterval/10) of jitter - so the
    // seeds are averaging, not proving determinism as the coax case's are.
    c.seeds = {1, 9001, 17001, 25001, 33001, 41001, 49001, 57001, 65001, 73001};
    // The lattice gate of `validate()` (sim/docs/validation.md section 12.1) binds this case, and
    // the answer cannot be "nothing here has a spread": three of its eight numbers do. So the
    // bound, and the open item.
    c.seeds_arithmetic_ok =
        "MEASURED, and the measurement is this case's own: over the nine seeds from 9001 r1's "
        "first OSPF write instant - which IS that router's uniform (5, 10) s process-start draw - "
        "rises monotonically and is affine in the seed (5.8548 + 3.6034e-05 x seed, R^2 = "
        "0.99952), so on the reference side these ten runs sweep the start phase instead of "
        "sampling it. The three compared numbers that have a spread are nevertheless not that "
        "draw: they are counts and sums over a 180 s window holding about 17 or 18 Hellos per "
        "interface plus one re-convergence, so the start phase enters them only through which "
        "Hello falls inside the window, and their observed spread (sd/mean of 0.86 %, 1.63 % and "
        "1.54 %) sits 2.5x to 4.6x inside the 4 % bands. The other five are exact on both sides. "
        "What this list cannot support is a claim about the DISTRIBUTION of a start time or of a "
        "convergence instant, and this case makes none. The open item is the same as "
        "eth-coax-collisions': re-capture over a sampled seed list, which is also the only way to "
        "turn these ten runs into ten replications. `seed_order_check` exists so that the next "
        "capture says this out loud instead of being found by hand.";
    // The window opens well after the bring-up transient has closed (the last bring-up
    // convergence cycle ends within ~30 s of the latest start time of 10 s) and closes before the
    // OSPF stop time of 260 s, past which the model deliberately goes quiet. Both ends are offset
    // off the Hello grid by 5 ms, which is the rule step 4 of "adding a case" asks for.
    c.duration_s = 240.005;
    c.warmup_s = 60.005;
    // Four routers over two partitions, so the gate runs the parallel engine on a stochastic
    // model with cross-partition streams; the 1 ms propagation delay is the lookahead.
    c.partitions = 2;
    c.threads = 2;

    const EquivalenceBand kBitsBand{.relative = 0.04};
    const EquivalenceBand kCountBand{.relative = 0.04};
    const EquivalenceBand kConvBand{.absolute = 1e-3};
    const EquivalenceBand kExact{.absolute = 1e-9};

    c.stats = {
        mk_no_theory("r1.ospf", std::string(ospf::stat_name::traffic_sent), Reduction::Sum,
                      "control bits sent by r1", "bits", kBitsBand,
                      "...r1.ospf.OSPF.Traffic Sent (bits/sec)",
                      "The total size of every OSPF packet r1 sent in the window. Both models "
                      "write this statistic as a value followed by 0.0 at the same instant, so the "
                      "sum of the values is the number of bits. In this window that is the Hellos "
                      "of three interfaces plus the LS Updates and acknowledgements of the "
                      "re-convergence, which makes it a direct test of the Hello packet size, the "
                      "jittered Hello interval and the flooding."),
        mk_no_theory("r1.ospf", std::string(ospf::stat_name::traffic_sent), Reduction::Count,
                      "packet writes by r1", "writes", kCountBand,
                      "...r1.ospf.OSPF.Traffic Sent (bits/sec)",
                      "The same series counted instead of summed: exactly TWO samples per packet, "
                      "because of the value-then-0.0 rate convention both models follow. Comparing "
                      "it beside the sum separates a wrong packet size from a wrong packet count - "
                      "a bits-only comparison cannot tell them apart."),
        mk_no_theory("r1.ospf", std::string(ospf::stat_name::traffic_received), Reduction::Sum,
                      "control bits received by r1", "bits", kBitsBand,
                      "...r1.ospf.OSPF.Traffic Received (bits/sec)",
                      "The receiving side of the same traffic: r1 has three neighbours, so it "
                      "receives three Hello streams. Paired with the sent sum it says that nothing "
                      "is lost and nothing is duplicated on the way through IP."),
        mk("r2.ospf", std::string(ospf::stat_name::router_convergence_duration), Reduction::Mean,
                      "re-convergence at r2 (link endpoint)", "sec", kConvBand,
                      "...r2.ospf.OSPF.Router Convergence Duration",
                      "Exactly one convergence cycle falls in the window - the one the link "
                      "failure at 120 s opens - so the mean is that cycle's duration. r2 is an "
                      "endpoint of the failed link, so its cycle starts at the failure itself. The "
                      "quantity is the reference model's own measure of convergence: from the first "
                      "LSA installation of the disturbance to the last SPF run it scheduled."),
        mk("r1.ospf", std::string(ospf::stat_name::router_convergence_duration), Reduction::Mean,
                      "re-convergence at r1 (two hops away)", "sec", kConvBand,
                      "...r1.ospf.OSPF.Router Convergence Duration",
                      "The same cycle seen by a router that is not attached to the failed link: it "
                      "starts when the first flooded LS Update arrives instead of at the failure, "
                      "so the pair of numbers also compares the flooding delay."),
        mk_derived(kDerivedOwner, kStatRouterLsas, Reduction::Last, "router-LSAs in r1's database", "LSAs",
                         kExact,
                         "Read out of r1's area 0 database at the end of the run: one router-LSA "
                         "per router, so exactly 4. Not a statistic either model publishes, and "
                         "analytic-only: the reference's database does come out as text, but "
                         "through a per-router promoted compound attribute the 2026-12-10 capture "
                         "did not open, which the case notes record under 'what is NOT compared'."),
        mk_derived(kDerivedOwner, kStatRouteCount, Reduction::Last, "network routes at r1", "routes", kExact,
                         "r1's OSPF routing table after re-convergence: the four surviving link "
                         "prefixes. The failed link's prefix must be gone, which is what makes the "
                         "withdrawal checkable rather than assumed - and on the reference side it "
                         "is measured, the failed link's prefix being absent from every router's "
                         "exported table in all ten runs. The COUNT itself is analytic-only: the "
                         "reference exports its IP forwarding table, where a router's own "
                         "interface prefixes are Direct routes of metric 0, not the OSPF table "
                         "this counts. See the case notes."),
        mk_derived(kDerivedOwner, kStatCostSum, Reduction::Last, "sum of r1's route costs", "cost", kExact,
                         "The sum of those four costs, 10 + 60 + 50 + 40 = 160, recomputed from the "
                         "link rates and the reference bandwidth by the case's own Dijkstra in "
                         "tests/test_cases.cpp. Analytic-only for the same reason as the route "
                         "count, but the COSTS themselves are compared: all eighteen OSPF-learned "
                         "per-prefix costs in the reference's own exported routing tables - eight "
                         "after the failure in all ten runs, ten in the intact network - agree "
                         "exactly with this case's table. Both tables are in "
                         "sim/validation/cases/ospf-convergence.md."),
    };

    c.opnet_scenario = "NLOSPF-conv4";
    c.opnet_probe = "NLOSPF-conv4";
    c.opnet_record_gstats = false;
    // MEASURED 2026-12-10: a router interface's own `Routing Protocol(s)` defaults to RIP, so the
    // scenario would run RIP and no OSPF at all without this. The simulation attribute overrides
    // every interface's setting and goes on the batch runner's own command line; the same
    // scenario runs 758 events without it and 5003 with it.
    // The second one is not needed for any statistic this case compares: it makes every router
    // write its converged IP common route table into the run's own OT report, which is how the
    // per-prefix costs - the numbers that must agree EXACTLY, being a deterministic function of
    // the reference bandwidth and the link rates - are read on the reference side. 1 is that
    // attribute's EXPORT value in the installed model's own header (0 = not used, 2 = import).
    c.opnet_sim_attrs = {{"IP Dynamic Routing Protocol", "OSPF"},
                         {"IP Routing Table Export/Import", "1"}};
    c.opnet_note =
        "The reference scenario is built by an EMA program, not in the GUI: `nlospf.em.c` under "
        "~/netlab-oracles/opnet/ema/ writes NLOSPF-conv4.nt.m and NLOSPF-conv4.pb.m into the "
        "simulator's model directory. What it builds: a fixed subnet 'net' with four "
        "`ethernet4_slip8_gtwy` routers r1..r4 joined by five `PPP_DS1` point-to-point duplex "
        "links whose `data rate` is overridden per link (1e7, 6.25e6, 5e6, 2e6, 2.5e6 bit/s) and "
        "whose `delay` - which is a propagation delay in SECONDS for a point-to-point link, not "
        "the per-metre figure a bus link takes - is set to 1 ms; a `Failure Recovery` utility node "
        "whose Link Failure/Recovery Specification fails the link named 'l23' at 120 s - one row "
        "{Name, Time, Status}, with Status a plain toggle set to Fail and `Failure/Recovery "
        "Modeling` left at the node model's own default of Enabled, because a promoted attribute "
        "whose declaration does not match what the node model promotes is discarded in silence - "
        "measured, in the run's own statistics: the link never failed. See the case notes, which "
        "also say why the mechanism beyond that is a hypothesis; and a probe list of the same base name whose probes all carry capture mode "
        "\"normal\". The converged routing tables come out of the IP module's own OT report, "
        "which `IP Routing Table Export/Import` = 1, given as a simulation attribute, turns on and "
        "`op_res_to_xml` converts to text; they are not statistics and are quoted in the case "
        "notes rather than in opnet.ref. OSPF is enabled on every "
        "interface through the simulation attribute `IP Dynamic Routing Protocol` = OSPF, which "
        "overrides the per-interface default of RIP. Everything else is left at the model's own "
        "defaults, which is the point: Hello 10 s, Router Dead 40 s, Retransmission 5 s, "
        "Interface Transmission Delay 1 s, Router Priority 1, Area 0.0.0.0, Cost Auto Calculate, "
        "Reference Bandwidth 100 Mbps, SPF Delay 5 s, SPF Hold Time 10 s, Start Time "
        "uniform (5, 10) s, OSPF Sim Efficiency enabled with a 260 s stop time, Routing Activity "
        "Idle Timer 5 s - and our side is configured with the same numbers one by one.";
    return c;
}

}  // namespace netlab::validate
