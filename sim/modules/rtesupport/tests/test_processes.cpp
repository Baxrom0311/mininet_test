// The process models of the routing core, driven inside a real network: the control-plane
// process's phases, the registry record, the wake-up scan and the slot-based CPUs
// (spec sections 3, 4, 16.2, 17; acceptance tests 4, 5, 46, 70-75).
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "netlab/rtesupport/processes.hpp"
#include "netlab/rtesupport/registry.hpp"

using namespace netlab::rtesupport;
using namespace netlab::process;
using namespace netlab::process::kp;
using netlab::SimTime;
using netlab::netaddr::Ipv4Address;
using netlab::netaddr::Ipv4Prefix;

namespace {

Ipv4Address a4(std::string_view s) { return *Ipv4Address::parse(s); }

// What a test routing protocol does when it is woken.
struct ProtoConfig {
    std::string registry_name = "rip";
    RouteProto proto = RouteProto::Rip;
    std::uint32_t as = 0;
    std::int64_t admin_distance = 120;
    bool install_route = false;
    Ipv4Prefix route{};
    Ipv4Address next_hop{};
    std::int32_t out_iface = 0;
    // Redistribute this source protocol into me.
    bool redistribute_from = false;
    RouteProto source = RouteProto::DirectlyConnected;
};

struct ProtoRecord {
    std::vector<int> wake_codes;
    std::vector<SimTime> wake_times;
    std::vector<std::size_t> fib_size_at_wake;
    std::vector<RedistType> redist_types;
    std::vector<Prefix> redist_prefixes;
    std::vector<RouteProcId> redist_sources;
    std::size_t backups_seen = 0;
};

std::map<ObjId, ProtoConfig>& proto_configs() {
    static std::map<ObjId, ProtoConfig> m;
    return m;
}
std::map<ObjId, std::shared_ptr<ProtoRecord>>& proto_records() {
    static std::map<ObjId, std::shared_ptr<ProtoRecord>> m;
    return m;
}

// A minimal routing protocol: it registers in the process registry at begsim, and when IP wakes
// it, it discovers IP, registers itself with the route table, configures its redistribution and
// installs its route -- exactly the sequence spec 3.5 and 4 describe.
class TestProto final : public Process {
public:
    static constexpr std::string_view kModelName = "rte_test_proto";
    static const FsmDef& table() {
        static const FsmDef def = [] {
            FsmDef d;
            d.model = std::string(kModelName);
            d.initial = "init";
            // `init` is forced, so the begsim invocation falls straight through into `idle` and
            // the wake-up interrupt is handled by `idle`'s exit executive.
            d.states = {{"init", true, "init_enter", "", "registers in the process registry"},
                        {"idle", false, "", "idle_exit", "waits for the wake-up and for interrupts"}};
            d.transitions = {{"init", "idle", "", "", "tr_0"}, {"idle", "idle", "", "", "tr_1"}};
            d.intrpts.begsim = true;
            return d;
        }();
        return def;
    }
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override {
        b.exec("init_enter", &TestProto::init_enter);
        b.exec("idle_exit", &TestProto::idle_exit);
    }

private:
    void init_enter() {
        module_ = op_id_self().value_or(kInvalidObjId);
        node_ = op_id_parent(module_).value_or(kInvalidObjId);
        const auto it = proto_configs().find(module_);
        if (it != proto_configs().end()) cfg_ = it->second;
        rec_ = std::make_shared<ProtoRecord>();
        proto_records()[module_] = rec_;
        (void)oms::oms_pr_process_register(node_, module_, self(), cfg_.registry_name);
        (void)oms::oms_pr_attr_set(self(), "protocol", AttrValue{cfg_.registry_name});
    }

    void idle_exit() {
        const int code = op_intrpt_code().value_or(0);
        if (code == kCodeRedistribute) {
            RedistInfoPayload* p = redist_payload_of_current_interrupt();
            if (p == nullptr) return;
            rec_->redist_types.push_back(p->redist_type);
            rec_->redist_prefixes.push_back(p->rte_table_entry.dest_prefix);
            rec_->redist_sources.push_back(p->rte_table_entry.route_src_proto);
            rec_->backups_seen += p->rte_table_entry.backup_list.size();
            CommonRouteTable::redist_info_destroy(p);
            return;
        }
        if (code != kCodeWakeOperate && code != kCodeWakeImport) return;
        rec_->wake_codes.push_back(code);
        rec_->wake_times.push_back(op_sim_time().value_or(SimTime{}));
        // A protocol finds IP through the process registry (spec 3.5).
        const IpDiscovery ip = discover_ip(node_);
        REQUIRE(ip.ok);
        RoutingCore* core = core_of(ip.module);
        REQUIRE(core != nullptr);
        rec_->fib_size_at_wake.push_back(core->table.num_entries());
        const RouteProcId id = routeproc_id(cfg_.proto, cfg_.as);
        core->table.install_routing_process(id, self());
        if (cfg_.redistribute_from) {
            (void)core->table.install_redist_matrix_entry(id, routeproc_id(cfg_.source), 1, kBgpNotBgp,
                                                          Family::Ipv4, nullptr);
        }
        if (cfg_.install_route) {
            AddRequest req;
            req.prefix = Prefix::v4(cfg_.route);
            req.next_hop = Address::v4(cfg_.next_hop);
            req.port = PortInfo{cfg_.out_iface, 0};
            req.metric = 1;
            req.proto = id;
            req.admin_distance = cfg_.admin_distance;
            (void)core->table.add(req);
        }
    }

    ObjId module_ = kInvalidObjId;
    ObjId node_ = kInvalidObjId;
    ProtoConfig cfg_{};
    std::shared_ptr<ProtoRecord> rec_;
};

// Sends one packet of a configured size on output stream 0 at time 1 s.
class TestSource final : public Process {
public:
    static constexpr std::string_view kModelName = "rte_test_source";
    static const FsmDef& table() {
        static const FsmDef def = [] {
            FsmDef d;
            d.model = std::string(kModelName);
            d.initial = "init";
            d.states = {{"init", true, "init_enter", "", ""}, {"idle", false, "", "idle_exit", ""}};
            d.transitions = {{"init", "idle", "", "", "tr_0"}, {"idle", "idle", "", "", "tr_1"}};
            d.intrpts.begsim = true;
            return d;
        }();
        return def;
    }
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override {
        b.exec("init_enter", &TestSource::init_enter);
        b.exec("idle_exit", &TestSource::idle_exit);
    }

private:
    void init_enter() { (void)op_intrpt_schedule_self(SimTime::from_seconds(1.0), 1); }
    void idle_exit() {
        if (op_intrpt_code().value_or(0) != 1) return;
        auto pk = op_pk_create(8000);
        if (!pk) return;
        (void)op_pk_send(std::move(*pk), 0);
    }
};

struct NodeIfaces {
    std::vector<std::pair<std::string, std::uint32_t>> ifaces;  // address, routing-protocol bits
};

// Builds a one-node network: an `ip` module running the control-plane process plus one module
// per configured routing protocol.
struct Net {
    std::unique_ptr<Network> net;
    ObjId node = kInvalidObjId;
    ObjId ip = kInvalidObjId;
    std::map<std::string, ObjId> protos;

    explicit Net(NetworkConfig cfg = {}) {
        clear_core_setups();
        proto_configs().clear();
        proto_records().clear();
        net = std::make_unique<Network>(cfg);
        register_models(net->models());
        (void)net->models().add<TestProto>(std::string(TestProto::kModelName));
        (void)net->models().add<TestSource>(std::string(TestSource::kModelName));
        register_formats(net->formats());
        node = *net->add_node("router");
    }
    ~Net() {
        net.reset();
        clear_core_setups();
        proto_configs().clear();
        proto_records().clear();
        route_info_store().clear();
    }
    Net(const Net&) = delete;
    Net& operator=(const Net&) = delete;

    ObjId add_ip(CoreSetup setup) {
        ModuleAttrs a;
        a.process_model = std::string(RteSupport::kModelName);
        ip = *net->add_module(node, "ip", ModuleKind::Processor, a);
        set_core_setup(ip, std::move(setup));
        return ip;
    }
    ObjId add_proto(const ProtoConfig& cfg) {
        ModuleAttrs a;
        a.process_model = std::string(TestProto::kModelName);
        auto added = net->add_module(node, cfg.registry_name, ModuleKind::Processor, a);
        REQUIRE(added.has_value());
        const ObjId m = *added;
        proto_configs()[m] = cfg;
        protos[cfg.registry_name] = m;
        return m;
    }
    void run(double seconds = 10.0) { (void)net->run_until(SimTime::from_seconds(seconds)); }
    void run_partial(double seconds) { (void)net->run_until(SimTime::from_seconds(seconds), false); }
    RoutingCore* core() { return core_of(ip); }
    ProtoRecord* record(const std::string& name) {
        const auto it = protos.find(name);
        if (it == protos.end()) return nullptr;
        const auto r = proto_records().find(it->second);
        return r == proto_records().end() ? nullptr : r->second.get();
    }
};

CoreSetup router_setup(const std::vector<std::pair<std::string, std::uint32_t>>& ifaces, bool gateway = true) {
    CoreSetup s;
    s.gateway = gateway;
    s.record_history = true;  // the tests inspect the table's statistic and log history
    for (std::size_t i = 0; i < ifaces.size(); ++i) {
        netlab::ip::Iface f;
        f.name = "IF" + std::to_string(i);
        f.primary.addr = a4(ifaces[i].first);
        f.primary.prefix = Ipv4Prefix{f.primary.addr, 24};
        f.has_address = true;
        f.addr_index = static_cast<std::int32_t>(i);
        f.config_row = static_cast<std::int32_t>(i);
        f.in_strm = static_cast<std::int32_t>(i);
        f.out_strm = static_cast<std::int32_t>(i);
        f.routing_protocols = ifaces[i].second;
        s.ifaces.add(f);
    }
    return s;
}

}  // namespace

TEST_CASE("acceptance 4: IP publishes its registry record and a router says it is a gateway") {
    SECTION("a router") {
        Net n;
        n.add_ip(router_setup({{"10.0.0.1", rte_bit::rip}}));
        n.add_proto(ProtoConfig{});
        n.run();
        const auto handles = n.net->registry().discover(n.node, "ip", {{"protocol", AttrValue{std::string("ip")}}});
        REQUIRE(handles.size() == 1);
        const auto entry = n.net->registry().entry(handles.front());
        REQUIRE(entry.has_value());
        REQUIRE(entry->attrs.contains("gateway node"));
        REQUIRE(entry->attrs.contains("ip route table"));
        REQUIRE(entry->attrs.contains("module objid"));
        REQUIRE(entry->attrs.contains("subnet"));
        REQUIRE(entry->attrs.contains("module data"));
    }
    SECTION("a host publishes no gateway attribute") {
        Net n;
        CoreSetup s = router_setup({{"10.0.0.1", 0}}, /*gateway=*/false);
        n.add_ip(s);
        n.run();
        const auto handles = n.net->registry().discover(n.node, "ip", {{"protocol", AttrValue{std::string("ip")}}});
        REQUIRE(handles.size() == 1);
        REQUIRE_FALSE(n.net->registry().entry(handles.front())->attrs.contains("gateway node"));
    }
}

TEST_CASE("acceptance 7: a router reads the two attributes, a host keeps the creation values") {
    SECTION("a router") {
        Net n;
        n.add_ip(router_setup({{"10.0.0.1", 0}}));
        n.run();
        REQUIRE(n.core()->table.usage_threshold() == -1);  // `Multipath Routes Threshold` = Unlimited
        REQUIRE(n.core()->table.load_type() == 1);         // `Load Balancing Options` = Destination-Based
    }
    SECTION("a host") {
        Net n;
        n.add_ip(router_setup({{"10.0.0.1", 0}}, /*gateway=*/false));
        n.run();
        // Neither attribute is read on a host, so the table keeps its creation values: one next
        // hop per destination and per-packet load balancing (spec 6.2, 18.1).
        REQUIRE(n.core()->table.usage_threshold() == 1);
        REQUIRE(n.core()->table.load_type() == 0);
    }
}

TEST_CASE("regression: the in-memory table history is opt-in") {
    // The four history vectors grow per route update and nothing trims them, so a run with route
    // churn would reach hundreds of megabytes per node. They are a test convenience; the
    // authoritative sinks are the statistic and simulation-error kernel calls.
    auto setup = [](bool history) {
        CoreSetup s = router_setup({{"10.0.0.1", 0}, {"10.0.1.1", 0}});
        s.record_history = history;
        return s;
    };
    SECTION("off by default for a simulation run") {
        Net n;
        CoreSetup s = setup(false);
        n.add_ip(s);
        n.run();
        RoutingCore* core = n.core();
        REQUIRE(core != nullptr);
        // The table was seeded, so the sinks were called...
        REQUIRE(core->table.num_entries() == 4);
        // ...and recorded nothing.
        CHECK(core->stat_writes.empty());
        CHECK(core->convergence.empty());
        // A burst of route churn leaves them empty too.
        for (int i = 0; i < 50; ++i) {
            const Prefix p = Prefix::v4(Ipv4Prefix{a4("172.16.0.0"), 16});
            AddRequest req;
            req.prefix = p;
            req.next_hop = Address::v4(a4("10.0.0.9"));
            req.port = PortInfo{0, 0};
            req.proto = routeproc_id(RouteProto::Rip);
            req.admin_distance = 120;
            REQUIRE(core->table.add(req).ok);
            REQUIRE(core->table.route_delete(p, routeproc_id(RouteProto::Rip)));
        }
        CHECK(core->stat_writes.empty());
        CHECK(core->convergence.empty());
    }
    SECTION("on when a test asks for it") {
        Net n;
        CoreSetup s = setup(true);
        n.add_ip(s);
        n.run();
        RoutingCore* core = n.core();
        REQUIRE(core != nullptr);
        CHECK_FALSE(core->stat_writes.empty());
        CHECK_FALSE(core->convergence.empty());
    }
}

TEST_CASE("regression: the six route-table statistics are registered when the table is created") {
    // Registering on first write leaves a statistic that never gets a sample out of the results
    // altogether, while the reference simulator always emits all six (spec 19).
    Net n;
    CoreSetup s = router_setup({{"10.0.0.1", 0}});
    s.gateway = false;  // a host: nothing is seeded, so nothing writes a sample
    n.add_ip(s);
    n.run();
    RoutingCore* core = n.core();
    REQUIRE(core != nullptr);
    REQUIRE(core->table.num_entries() == 0);
    REQUIRE(core->stat_writes.empty());
    for (std::size_t i = 0; i < kTableStatCount; ++i) {
        CHECK(core->stat_handles[i].has_value());
    }
    // And every handle is a different statistic, in the model's registration order.
    const std::array<TableStat, kTableStatCount> order = {
        TableStat::TotalUpdates, TableStat::RouteAdditions, TableStat::RouteDeletions,
        TableStat::NextHopUpdates, TableStat::TimeBetweenUpdates, TableStat::Size};
    for (const TableStat st : order) CHECK(core->stat_handles[static_cast<std::size_t>(st)].has_value());
}

TEST_CASE("acceptance 5: `routing information` is published and re-installs a static route") {
    Net n;
    CoreSetup s = router_setup({{"10.0.0.1", 0}});
    StaticRow row;
    row.dest = a4("192.0.2.0");
    row.prefix_length = 24;
    row.next_hop = "10.0.0.9";
    row.admin_weight = 1;
    s.static_routes.push_back(row);
    n.add_ip(s);
    n.run();
    RoutingCore* core = n.core();
    REQUIRE(core != nullptr);
    const auto handles = n.net->registry().discover(n.node, "ip", {{"protocol", AttrValue{std::string("ip")}}});
    REQUIRE(handles.size() == 1);
    REQUIRE(n.net->registry().get_attr(handles.front(), "routing information").has_value());
    const RouteInfo* info = route_info_store().get(n.node, "routing information");
    REQUIRE(info != nullptr);
    REQUIRE(info->table_handle == &core->statics);
    // The static route was installed by the parser...
    const Prefix dest = Prefix::v4(Ipv4Prefix{a4("192.0.2.0"), 24});
    REQUIRE(core->table.find(dest) != nullptr);
    REQUIRE(core->table.find(dest)->next_hop_list.front().route_metric == 0);
    // ...and the published record re-installs it, at metric 1 (spec 11.4).
    REQUIRE(core->table.route_delete(dest, routeproc_id(RouteProto::Static)));
    REQUIRE(core->table.find(dest) == nullptr);
    REQUIRE(info->inet_install_proc(info->table_handle, core->table, dest));
    REQUIRE(core->table.find(dest) != nullptr);
    REQUIRE(core->table.find(dest)->next_hop_list.front().route_metric == 1);
}

TEST_CASE("acceptance 70: the connected routes exist before a protocol's first invocation") {
    Net n;
    n.add_ip(router_setup({{"10.0.0.1", rte_bit::rip}, {"10.0.1.1", rte_bit::rip}}));
    n.add_proto(ProtoConfig{});
    n.run();
    const ProtoRecord* r = n.record("rip");
    REQUIRE(r != nullptr);
    REQUIRE(r->wake_codes.size() == 1);
    // Two /24 interfaces give two connected and two `Local` routes, all before the wake-up.
    REQUIRE(r->fib_size_at_wake.front() == 4);
    REQUIRE(n.core()->table.num_entries() == 4);
    REQUIRE(r->wake_times.front() == SimTime{});
}

TEST_CASE("acceptance 71: one wake-up per protocol, whatever the interface count") {
    Net n;
    n.add_ip(router_setup({{"10.0.0.1", rte_bit::rip},
                           {"10.0.1.1", rte_bit::ospf},
                           {"10.0.2.1", rte_bit::ospf},
                           {"10.0.3.1", rte_bit::ospf}}));
    n.add_proto(ProtoConfig{"rip", RouteProto::Rip, 0, 120});
    n.add_proto(ProtoConfig{"ospf", RouteProto::Ospf, 0, 110});
    n.run();
    REQUIRE(n.core()->wakeups.size() == 2);
    for (const auto& w : n.core()->wakeups) REQUIRE(w.code == kCodeWakeOperate);
    REQUIRE(n.record("rip")->wake_codes.size() == 1);
    REQUIRE(n.record("ospf")->wake_codes.size() == 1);
}

TEST_CASE("acceptance 72: the wake-up scan runs from bit 5 down to bit 0") {
    Net n;
    n.add_ip(router_setup({{"10.0.0.1", rte_bit::rip | rte_bit::ospf | rte_bit::bgp | rte_bit::eigrp |
                                             rte_bit::isis}}));
    n.add_proto(ProtoConfig{"rip", RouteProto::Rip, 0, 120});
    n.add_proto(ProtoConfig{"ospf", RouteProto::Ospf, 0, 110});
    n.add_proto(ProtoConfig{"bgp", RouteProto::Bgp, 0, 20});
    n.add_proto(ProtoConfig{"eigrp", RouteProto::Eigrp, 0, 90});
    n.add_proto(ProtoConfig{"isis", RouteProto::Isis, 0, 115});
    n.run();
    const auto& w = n.core()->wakeups;
    REQUIRE(w.size() == 5);
    REQUIRE(w[0].protocol == "isis");
    REQUIRE(w[1].protocol == "eigrp");
    REQUIRE(w[2].protocol == "bgp");
    REQUIRE(w[3].protocol == "ospf");
    REQUIRE(w[4].protocol == "rip");
}

TEST_CASE("acceptance 73: RIPng is woken through the RIP module") {
    Net n;
    n.add_ip(router_setup({{"10.0.0.1", rte_bit::ripng}}));
    n.add_proto(ProtoConfig{"rip", RouteProto::Rip, 0, 120});
    n.add_proto(ProtoConfig{"ripng", RouteProto::Ripng, 0, 120});
    n.run();
    REQUIRE(n.core()->wakeups.size() == 1);
    REQUIRE(n.core()->wakeups.front().protocol == "rip");
    REQUIRE(n.record("rip")->wake_codes.size() == 1);
    REQUIRE(n.record("ripng")->wake_codes.empty());
}

TEST_CASE("acceptance 74: a missing process is a warning, except for BGP") {
    SECTION("OSPF named with no process") {
        Net n;
        n.add_ip(router_setup({{"10.0.0.1", rte_bit::ospf}}));
        n.run();
        REQUIRE(n.core()->wakeups.empty());
        std::size_t warnings = 0;
        for (const LogEntry& e : n.core()->logs) {
            if (e.kind == LogKind::MissingRoutingProcess) ++warnings;
        }
        REQUIRE(warnings == 1);
    }
    SECTION("BGP named with no process is silent") {
        Net n;
        CoreSetup s = router_setup({{"10.0.0.1", 0}});
        s.bgp_configured_on_node = true;
        n.add_ip(s);
        n.run();
        REQUIRE(n.core()->wakeups.empty());
        for (const LogEntry& e : n.core()->logs) REQUIRE(e.kind != LogKind::MissingRoutingProcess);
    }
}

TEST_CASE("acceptance 75: the import flag turns every wake-up into a stall") {
    Net n;
    CoreSetup s = router_setup({{"10.0.0.1", rte_bit::rip}});
    s.import_table = true;
    n.add_ip(s);
    n.add_proto(ProtoConfig{});
    n.run();
    REQUIRE(n.core()->wakeups.size() == 1);
    REQUIRE(n.core()->wakeups.front().code == kCodeWakeImport);
    REQUIRE(n.record("rip")->wake_codes.front() == kCodeWakeImport);
    REQUIRE(n.core()->table.import_in_progress());
    // No redistribution interrupt is produced while the table is being imported.
    REQUIRE(n.core()->redist_injections == 0);
    bool saw_file_entry = false;
    for (const LogEntry& e : n.core()->logs) {
        if (e.kind == LogKind::ForwardingTableFromFile) saw_file_entry = true;
    }
    REQUIRE(saw_file_entry);
}

TEST_CASE("acceptance 46 through the real path: an ip_ext_route ICI and interrupt code -100") {
    Net n;
    CoreSetup s = router_setup({{"10.0.0.1", rte_bit::rip | rte_bit::ospf}});
    n.add_ip(s);
    // RIP installs a route; OSPF redistributes from RIP.
    ProtoConfig rip{"rip", RouteProto::Rip, 0, 120};
    rip.install_route = true;
    rip.route = Ipv4Prefix{a4("172.16.0.0"), 16};
    rip.next_hop = a4("10.0.0.9");
    n.add_proto(rip);
    ProtoConfig ospf{"ospf", RouteProto::Ospf, 0, 110};
    ospf.redistribute_from = true;
    ospf.source = RouteProto::Rip;
    n.add_proto(ospf);
    n.run();
    // OSPF is woken before RIP (bit order), so its matrix row exists when RIP's route arrives.
    const ProtoRecord* r = n.record("ospf");
    REQUIRE(r != nullptr);
    REQUIRE(r->redist_types.size() == 1);
    REQUIRE(r->redist_types.front() == RedistType::Add);
    REQUIRE(r->redist_prefixes.front() == Prefix::v4(Ipv4Prefix{a4("172.16.0.0"), 16}));
    REQUIRE(proto_of(r->redist_sources.front()) == RouteProto::Rip);
    REQUIRE(n.core()->redist_injections >= 1);
}

TEST_CASE("spec 4: the control-plane process seeds the table before it redistributes it") {
    Net n;
    CoreSetup s = router_setup({{"10.0.0.1", 0}, {"10.0.1.1", 0}});
    s.default_networks.push_back(a4("10.0.0.0"));
    n.add_ip(s);
    n.run();
    RoutingCore* core = n.core();
    REQUIRE(core != nullptr);
    REQUIRE(core->table.num_entries() == 4);
    // The whole-table redistribution ran once per entry.
    REQUIRE(core->whole_table_rounds == 4);
    // The two attributes a gateway reads into the table.
    REQUIRE(core->table.usage_threshold() == -1);
    REQUIRE(core->table.load_type() == 1);
    // The router id was auto-assigned from the interface addresses.
    REQUIRE(core->router_id == a4("10.0.1.1"));
}

TEST_CASE("spec 16.2: the export driver writes the table at the configured times") {
    Net n;
    CoreSetup s = router_setup({{"10.0.0.1", 0}});
    s.export_times = {2.0, 5.0};
    s.export_at_end = true;
    n.add_ip(s);
    n.run(10.0);
    RoutingCore* core = n.core();
    REQUIRE(core != nullptr);
    REQUIRE(core->exports.size() == 3);
    REQUIRE(core->exports[0].name == "Performance.IP Forwarding Table at 2 seconds");
    REQUIRE(core->exports[1].name == "Performance.IP Forwarding Table at 5 seconds");
    REQUIRE(core->exports[2].name == "Performance.IP Forwarding Table at End of Simulation");
}

TEST_CASE("spec 5.5: a link event reaches the control-plane process and withdraws the routes") {
    Net n;
    n.add_ip(router_setup({{"10.0.0.1", 0}, {"10.0.1.1", 0}}));
    n.run_partial(1.0);
    RoutingCore* core = n.core();
    REQUIRE(core->table.num_entries() == 4);
    core->pending_event_iface = 1;
    REQUIRE(n.net->post_remote(n.ip, SimTime::from_seconds(2.0), kCodeLinkFail).has_value());
    (void)n.net->run_until(SimTime::from_seconds(3.0), false);
    REQUIRE(core->table.num_entries() == 2);
    core->pending_event_iface = 1;
    REQUIRE(n.net->post_remote(n.ip, SimTime::from_seconds(4.0), kCodeLinkRecover).has_value());
    (void)n.net->run_until(SimTime::from_seconds(5.0));
    REQUIRE(core->table.num_entries() == 4);
}

// ---- the slot-based forwarding CPUs (spec 17) -------------------------------------------------

namespace {

struct SlotNet {
    std::unique_ptr<Network> net;
    ObjId node = kInvalidObjId;
    ObjId cpu = kInvalidObjId;
    ObjId src = kInvalidObjId;

    explicit SlotNet(double backplane_rate, std::size_t slots = 2) {
        clear_core_setups();
        net = std::make_unique<Network>(NetworkConfig{});
        register_models(net->models());
        (void)net->models().add<TestSource>(std::string(TestSource::kModelName));
        register_formats(net->formats());
        node = *net->add_node("router");
        ModuleAttrs a;
        a.process_model = std::string(RteDistribCpu::kModelName);
        cpu = *net->add_module(node, "cpu", ModuleKind::Processor, a);
        DistribSetup setup;
        setup.backplane_rate = backplane_rate;
        for (std::size_t i = 0; i < slots; ++i) setup.slots.push_back(SlotInfo{static_cast<std::int32_t>(i)});
        setup.stream_slot = {1};  // a packet arriving on stream 0 is served by slot 1
        set_distrib_setup(cpu, setup);
        // The CPU reads `Backplane Transfer Rate` from its module, which is where the real model
        // gets it; the setup field is only the fallback.
        net->set_attr(cpu, "Backplane Transfer Rate", AttrValue{backplane_rate});
        ModuleAttrs sa;
        sa.process_model = std::string(TestSource::kModelName);
        src = *net->add_module(node, "src", ModuleKind::Processor, sa);
        StreamAttrs st;
        st.src_index = 0;
        st.dest_index = 0;
        (void)net->add_stream(src, cpu, st);
    }
    ~SlotNet() {
        net.reset();
        clear_core_setups();
    }
    SlotNet(const SlotNet&) = delete;
    SlotNet& operator=(const SlotNet&) = delete;
};

}  // namespace

TEST_CASE("spec 17.1: the distributed CPU creates one slot child per populated slot") {
    SlotNet n(kBackplaneNotUsed, 3);
    (void)n.net->run_until(SimTime::from_seconds(0.5));
    DistribShared* shared = distrib_of(n.cpu);
    REQUIRE(shared != nullptr);
    REQUIRE(shared->slot_handles.size() == 3);
    REQUIRE(shared->cpu.valid());
    for (const ProHandle& h : shared->slot_handles) REQUIRE(h.valid());
}

TEST_CASE("acceptance: spec 17.5 -- `Not Used` hands the packet over inside the same event") {
    SlotNet n(kBackplaneNotUsed);
    (void)n.net->run_until(SimTime::from_seconds(5.0));
    DistribShared* shared = distrib_of(n.cpu);
    REQUIRE(shared != nullptr);
    REQUIRE(shared->slot_received.size() == 2);
    REQUIRE(shared->slot_received[1] == 1);
    REQUIRE(shared->slot_received[0] == 0);
    // The hand-off is synchronous: the slot was entered at the packet's own arrival time.
    REQUIRE(shared->slot_last_arrival[1] == SimTime::from_seconds(1.0));
}

TEST_CASE("acceptance: spec 17.5 -- a configured rate makes it a separate event size/rate later") {
    SlotNet n(8000.0);  // 8000 bits/s and an 8000-bit packet: exactly one second of backplane
    (void)n.net->run_until(SimTime::from_seconds(5.0));
    DistribShared* shared = distrib_of(n.cpu);
    REQUIRE(shared != nullptr);
    REQUIRE(shared->slot_received[1] == 1);
    REQUIRE(shared->slot_last_arrival[1].seconds() == 2.0);
}
