// The remaining acceptance checks: the FSM table itself, the attribute compound and its
// defaults, the three lower-layer shapes ARP can sit on, the fatal-error paths, the IPv6
// hand-off that belongs to a later wave, and a cache-size-two replacement end to end.
#include <catch2/catch_test_macros.hpp>

#include <string>

#include "arpnet.hpp"

using namespace netlab;
using namespace netlab::arp;
using namespace netlab::arp::testing;

namespace {

netaddr::Ipv4Address ip(const char* s) { return *netaddr::Ipv4Address::parse(s); }

const StateDef* state(const FsmDef& d, const std::string& name) {
    for (const auto& s : d.states)
        if (s.name == name) return &s;
    return nullptr;
}

std::size_t transitions_from(const FsmDef& d, const std::string& from) {
    std::size_t n = 0;
    for (const auto& t : d.transitions)
        if (t.from == from) ++n;
    return n;
}

// A lower layer that is not a MAC but the generic interface process: it publishes
// `mac_if` = "TRUE" and has the MAC behind it.
class MacIfStub final : public Process {
public:
    MacIfStub() {
        def_.model = "test_mac_if";
        def_.initial = "init";
        def_.states = {{"init", true, "init", "", ""}, {"idle", false, "", "handle", ""}};
        def_.transitions = {{"init", "idle", "default", "", "tr_0"}, {"idle", "idle", "", "", "tr_1"}};
        def_.intrpts.begsim = true;
    }
    const FsmDef& fsm() const override { return def_; }
    void bind(Binder& b) override {
        b.exec("init", &MacIfStub::init_enter);
        b.exec("handle", &MacIfStub::handle);
    }

private:
    void init_enter() {
        const ObjId me = kp::op_id_self().value_or(kInvalidObjId);
        const ObjId node = kp::op_topo_parent(me).value_or(kInvalidObjId);
        if (auto h = oms::oms_pr_process_register(node, me, self(), "test_mac_if"); h) {
            (void)oms::oms_pr_attr_set(*h, "location", AttrValue{std::string("mac_if")});
            (void)oms::oms_pr_attr_set(*h, "mac_if", AttrValue{std::string("TRUE")});
            (void)oms::oms_pr_attr_set(*h, "module objid", AttrValue{static_cast<std::int64_t>(me)});
        }
    }
    void handle() {
        const Interrupt& in = intrpt();
        if (in.type != IntrptType::Stream) return;
        auto pk = kp::op_pk_get(in.strm);
        if (pk) (void)kp::op_pk_destroy(*pk);
    }
    FsmDef def_;
};

// An IP process that publishes a "module data" handle ARP cannot recognise - which is exactly
// what the real `ip` module does, since it publishes its own module-data record under that key.
class ForeignIp final : public Process {
public:
    ForeignIp() {
        def_.model = "test_foreign_ip";
        def_.initial = "init";
        def_.states = {{"init", true, "init", "", ""}, {"idle", false, "", "", ""}};
        def_.transitions = {{"init", "idle", "default", "", "tr_0"}, {"idle", "idle", "", "", "tr_1"}};
        def_.intrpts.begsim = true;
    }
    const FsmDef& fsm() const override { return def_; }
    void bind(Binder& b) override { b.exec("init", &ForeignIp::init_enter); }

private:
    void init_enter() {
        const ObjId me = kp::op_id_self().value_or(kInvalidObjId);
        const ObjId node = kp::op_topo_parent(me).value_or(kInvalidObjId);
        if (auto h = oms::oms_pr_process_register(node, me, self(), "test_foreign_ip"); h) {
            (void)oms::oms_pr_attr_set(*h, "protocol", AttrValue{std::string("ip")});
            (void)oms::oms_pr_attr_set(*h, "module objid", AttrValue{static_cast<std::int64_t>(me)});
            (void)oms::oms_pr_attr_set(*h, kRegAttrModuleData, AttrValue{std::int64_t{0x12345678}});
        }
    }
    FsmDef def_;
};

// Appends interfaces to IP's table while the simulation runs, which is what an `ip` module does
// when it learns of further interfaces. Every stored pointer into that vector dies here.
class TableGrower final : public Process {
public:
    TableGrower(IpInterfaceTable* table, SimTime at) : table_(table), at_(at) {
        def_.model = "test_table_grower";
        def_.initial = "init";
        def_.states = {{"init", true, "init", "", ""}, {"idle", false, "", "grow", ""}};
        def_.transitions = {{"init", "idle", "default", "", "tr_0"}, {"idle", "idle", "", "", "tr_1"}};
        def_.intrpts.begsim = true;
    }
    const FsmDef& fsm() const override { return def_; }
    void bind(Binder& b) override {
        b.exec("init", &TableGrower::init_enter);
        b.exec("grow", &TableGrower::grow);
    }

private:
    void init_enter() { (void)kp::op_intrpt_schedule_self(at_, 0); }
    void grow() {
        if (intrpt().type != IntrptType::Self) return;
        for (int i = 0; i < 8; ++i) {  // enough to force the vector to reallocate
            Interface extra;
            extra.name = "late" + std::to_string(i);
            extra.port_num = 50 + i;
            extra.physical.primary = IpAddressRange{netaddr::Ipv4Address{0x0A630000u + static_cast<std::uint32_t>(i)}, 24};
            table_->interfaces.push_back(extra);
        }
    }
    IpInterfaceTable* table_;
    SimTime at_;
    FsmDef def_;
};

// What one shut-down-interface scenario produced.
struct ShutdownOutcome {
    bool operational = false;
    std::uint64_t to_ip = 0;
    std::uint64_t replies_sent = 0;
    std::uint64_t requests_sent = 0;
    std::uint64_t sweeps = 0;
    std::size_t up = 0;
    std::size_t table_entries = 0;
};

ShutdownOutcome run_shutdown(bool shutdown, bool efficiency) {
    Fixture fx;
    fx.set_sim_efficiency(efficiency);
    HostSpec sa;
    sa.name = "A";
    sa.ip = ip("10.0.0.1");
    sa.mac = 1;
    sa.shutdown = shutdown;
    HostSpec sb;
    sb.name = "B";
    sb.ip = ip("10.0.0.2");
    sb.mac = 2;
    Host& a = fx.add_host(sa);
    Host& b = fx.add_host(sb);
    fx.connect_all(us(20));
    // B first sends a datagram to the subnet broadcast - the path that carries a plain IP
    // datagram up to A's ARP - and then asks for A's own address, which only a live A answers.
    fx.script(b, {IpRequest{sec(1.0), ip("10.0.0.255"), 400}, IpRequest{sec(2.0), ip("10.0.0.1"), 500}});
    fx.script(a, {});
    REQUIRE(fx.run(sec(12.0)));
    CHECK(fx.net().errors().empty());
    ShutdownOutcome o;
    IpArpV4* arp = fx.arp_of(a);
    REQUIRE(arp);
    o.operational = arp->operational();
    o.to_ip = arp->counters().to_ip;
    o.replies_sent = arp->counters().replies_sent;
    o.requests_sent = arp->counters().requests_sent;
    o.sweeps = arp->counters().sweeps;
    o.up = a.ip_hooks->up.size();
    o.table_entries = fx.address_table().size();
    return o;
}

}  // namespace

TEST_CASE("the FSM table is the model's six states and ten transitions", "[arp][acceptance][fsm]") {
    const FsmDef& d = IpArpV4::table();
    CHECK(d.model == "ip_arp_v4");
    CHECK(d.initial == "INIT");
    CHECK(d.states.size() == 6);
    CHECK(d.transitions.size() == 10);
    for (const char* n : {"INIT", "wait", "wait_0", "wait_1", "arp_table", "WAIT"}) {
        const StateDef* s = state(d, n);
        INFO("state " << n);
        REQUIRE(s);
        CHECK(!s->forced);  // every state of this model is unforced
    }
    // The four holding states hand control on with a single self interrupt each.
    CHECK(transitions_from(d, "INIT") == 1);
    CHECK(transitions_from(d, "wait") == 1);
    CHECK(transitions_from(d, "wait_0") == 1);
    CHECK(transitions_from(d, "wait_1") == 1);
    CHECK(transitions_from(d, "arp_table") == 1);
    // WAIT tests five conditions, in the model's order, and always returns to itself.
    const std::vector<std::string> order = {"IP_ARRIVAL", "DLL_ARRIVAL", "TIMER_EXP", "NODE_FAILREC",
                                            "UNKNOWN_PACKET"};
    std::vector<std::string> seen;
    for (const auto& t : d.transitions) {
        if (t.from != "WAIT") continue;
        CHECK(t.to == "WAIT");
        seen.push_back(t.condition);
    }
    CHECK(seen == order);
    // Verified in the shipped process model: begsim enabled, endsim disabled.
    CHECK(d.intrpts.begsim);
    CHECK(!d.intrpts.endsim);
    CHECK(d.intrpts.interval == SimTime{});
    CHECK(d.intrpts.priority == 0);
    CHECK(d.subqueue_count == 0);  // a processor, not a queue
}

TEST_CASE("the six attributes carry the installed defaults and symbol sets",
          "[arp][acceptance][attributes]") {
    // Acceptance test 47.
    const FsmDef& d = IpArpV4::table();
    REQUIRE(d.attributes.size() == 6);
    auto attr = [&](const std::string& n) -> const AttrDef* {
        for (const auto& a : d.attributes)
            if (a.name == n) return &a;
        return nullptr;
    };
    REQUIRE(attr("Cache Size"));
    CHECK(std::get<std::int64_t>(attr("Cache Size")->default_value) == 10);
    REQUIRE(attr("Request Retry Limit"));
    CHECK(std::get<std::int64_t>(attr("Request Retry Limit")->default_value) == 4);
    REQUIRE(attr("Response Wait Time"));
    CHECK(std::get<double>(attr("Response Wait Time")->default_value) == 5.0);
    CHECK(attr("Response Wait Time")->units == "sec");
    REQUIRE(attr("Age Timeout"));
    CHECK(std::get<double>(attr("Age Timeout")->default_value) == 600.0);
    REQUIRE(attr("Timer Granularity"));
    CHECK(std::get<double>(attr("Timer Granularity")->default_value) == 5.0);
    REQUIRE(attr("Maximum Queue Size"));
    CHECK(std::get<std::int64_t>(attr("Maximum Queue Size")->default_value) == 10);
    // Symbol sets: 5/10/25, 2/4/6, 2/5/10, 300/600/1000, 2/5/10, 5/10/25.
    CHECK(attr("Cache Size")->symbols.size() == 3);
    CHECK(attr("Age Timeout")->symbols[1].second == 600.0);
    CHECK(attr("Request Retry Limit")->symbols[2].second == 6.0);
}

TEST_CASE("the ARP Parameters row is what the model reads", "[arp][acceptance][attributes]") {
    CacheConfig p;
    p.cache_size = 25;
    p.request_retry_limit = 6;
    p.response_wait_time = 2.0;
    p.age_timeout = 1000.0;
    p.timer_granularity = 10.0;
    p.maximum_queue_size = 5;
    Fixture fx;
    fx.set_sim_efficiency(false);
    HostSpec sa;
    sa.name = "A";
    sa.ip = ip("10.0.0.1");
    sa.mac = 1;
    sa.arp_params = p;
    Host& a = fx.add_host(sa);
    fx.connect_all(us(20));
    fx.script(a, {});
    REQUIRE(fx.run(sec(1.0)));
    IpArpV4* arp = fx.arp_of(a);
    REQUIRE(arp);
    const CacheConfig& c = arp->cache().config();
    CHECK(c.cache_size == 25);
    CHECK(c.request_retry_limit == 6);
    CHECK(c.response_wait_time == 2.0);
    CHECK(c.age_timeout == 1000.0);
    CHECK(c.timer_granularity == 10.0);
    CHECK(c.maximum_queue_size == 5);
    CHECK(arp->cache().resolved_age() == 1000);
    CHECK(arp->cache().pending_age() == 2);
}

TEST_CASE("without a row the module keeps the installed defaults", "[arp][acceptance][attributes]") {
    Fixture fx;
    fx.set_sim_efficiency(false);
    HostSpec sa;
    sa.name = "A";
    sa.ip = ip("10.0.0.1");
    sa.mac = 1;
    Host& a = fx.add_host(sa);
    fx.connect_all(us(20));
    fx.script(a, {});
    REQUIRE(fx.run(sec(1.0)));
    const CacheConfig& c = fx.arp_of(a)->cache().config();
    CHECK(c.cache_size == kDefaultCacheSize);
    CHECK(c.request_retry_limit == kDefaultRequestRetryLimit);
    CHECK(c.response_wait_time == kDefaultResponseWaitTime);
    CHECK(c.age_timeout == kDefaultAgeTimeout);
    CHECK(c.timer_granularity == kDefaultTimerGranularity);
    CHECK(c.maximum_queue_size == kDefaultMaximumQueueSize);
}

TEST_CASE("cache size two evicts the entry nearest to expiry end to end",
          "[arp][acceptance][replacement]") {
    // Acceptance test 32 on a running network: A resolves B, then C, then sends to D.
    CacheConfig p;
    p.cache_size = 2;
    Fixture fx;
    fx.set_sim_efficiency(false);
    HostSpec sa;
    sa.name = "A";
    sa.ip = ip("10.0.0.1");
    sa.mac = 1;
    sa.arp_params = p;
    Host& a = fx.add_host(sa);
    const char* names[] = {"B", "C", "D"};
    const char* addrs[] = {"10.0.0.2", "10.0.0.3", "10.0.0.4"};
    for (int i = 0; i < 3; ++i) {
        HostSpec s;
        s.name = names[i];
        s.ip = ip(addrs[i]);
        s.mac = i + 2;
        s.arp_params = p;
        Host& h = fx.add_host(s);
        fx.script(h, {});
    }
    fx.connect_all(us(20));
    fx.script(a, {IpRequest{sec(1.0), ip("10.0.0.2"), 400},
                  IpRequest{sec(8.0), ip("10.0.0.3"), 400},
                  IpRequest{sec(12.0), ip("10.0.0.4"), 400}});
    REQUIRE(fx.run(sec(20.0)));
    CHECK(fx.net().errors().empty());
    IpArpV4* arp = fx.arp_of(a);
    REQUIRE(arp);
    REQUIRE(arp->cache().size() == 2);
    // B was created at t = 1 and C at t = 8, so B's age is the smaller one and B is evicted.
    CHECK(arp->cache().at(0).ip_addr == ip("10.0.0.3"));
    CHECK(arp->cache().at(1).ip_addr == ip("10.0.0.4"));
    CHECK(arp->cache().at(1).state == EntryState::Resolved);
    CHECK(arp->counters().entries_created == 3);
}

TEST_CASE("ARP sits on a generic lower-layer interface process too",
          "[arp][acceptance][lowerlayer]") {
    // Shape 2 of the three: ARP finds a process publishing `mac_if` = "TRUE" and takes the MAC
    // address from the MAC behind it.
    Network net(NetworkConfig{});
    register_arp(net);
    (void)net.models().add("test_mac_if", [] { return std::unique_ptr<Process>(std::make_unique<MacIfStub>()); });
    auto ip_hooks = std::make_shared<IpHooks>();
    auto mac_hooks = std::make_shared<MacHooks>();
    mac_hooks->address = 42;
    (void)net.models().add("test_ip", [ip_hooks] {
        return std::unique_ptr<Process>(std::make_unique<IpStub>(ip_hooks));
    });
    (void)net.models().add("test_mac", [mac_hooks] {
        return std::unique_ptr<Process>(std::make_unique<MacStub>(mac_hooks));
    });
    net.set_sim_attr(kSimAttrSimEfficiency, AttrValue{std::string("Disabled")});

    IpInterfaceTable table;
    Interface intf;
    intf.name = "IF0";
    intf.port_num = 0;
    intf.physical.primary = IpAddressRange{ip("10.0.0.1"), 24};
    table.interfaces.push_back(intf);
    ip_hooks->table = &table;

    const ObjId node = *net.add_node("A");
    ModuleAttrs a;
    a.process_model = "test_ip";
    const ObjId ipm = *net.add_module(node, "ip", ModuleKind::Processor, a);
    a.process_model = kModelName;
    const ObjId arpm = *net.add_module(node, "arp", ModuleKind::Processor, a);
    a.process_model = "test_mac_if";
    const ObjId ifm = *net.add_module(node, "mac_if", ModuleKind::Processor, a);
    a.process_model = "test_mac";
    const ObjId macm = *net.add_module(node, "mac", ModuleKind::Processor, a);
    (void)net.add_stream(ipm, arpm, StreamAttrs{0, 0, SimTime{}, IntrptMethod::Scheduled});
    (void)net.add_stream(arpm, ipm, StreamAttrs{0, 0, SimTime{}, IntrptMethod::Scheduled});
    (void)net.add_stream(arpm, ifm, StreamAttrs{1, 0, SimTime{}, IntrptMethod::Scheduled});
    (void)net.add_stream(ifm, arpm, StreamAttrs{0, 1, SimTime{}, IntrptMethod::Scheduled});
    (void)net.add_stream(ifm, macm, StreamAttrs{1, 0, SimTime{}, IntrptMethod::Scheduled});
    (void)net.add_stream(macm, ifm, StreamAttrs{0, 1, SimTime{}, IntrptMethod::Scheduled});

    REQUIRE(net.run_until(sec(1.0)));
    CHECK(net.errors().empty());
    ProcessorModule* m = net.module(arpm);
    REQUIRE(m);
    auto* arp = dynamic_cast<IpArpV4*>(m->process(m->root()));
    REQUIRE(arp);
    CHECK(arp->operational());
    // The MAC is two hops down, so its address came through the interface process.
    CHECK(arp->hardware_address() == 42);
    // The streams point at the interface process, not at the MAC.
    CHECK(arp->stream_to_mac() == 1);
    CHECK(arp->stream_from_mac() == 1);
}

TEST_CASE("ARP sits on a bridge process too", "[arp][acceptance][lowerlayer]") {
    // Shape 3 of the three: an RSM switch, where the lower layer publishes protocol = "bridge"
    // and location = "mac_if" and carries the address itself.
    class BridgeStub final : public Process {
    public:
        BridgeStub() {
            def_.model = "test_bridge";
            def_.initial = "init";
            def_.states = {{"init", true, "init", "", ""}, {"idle", false, "", "handle", ""}};
            def_.transitions = {{"init", "idle", "default", "", "tr_0"}, {"idle", "idle", "", "", "tr_1"}};
            def_.intrpts.begsim = true;
        }
        const FsmDef& fsm() const override { return def_; }
        void bind(Binder& b) override {
            b.exec("init", &BridgeStub::init_enter);
            b.exec("handle", &BridgeStub::handle);
        }

    private:
        void init_enter() {
            const ObjId me = kp::op_id_self().value_or(kInvalidObjId);
            const ObjId node = kp::op_topo_parent(me).value_or(kInvalidObjId);
            if (auto h = oms::oms_pr_process_register(node, me, self(), "test_bridge"); h) {
                (void)oms::oms_pr_attr_set(*h, "protocol", AttrValue{std::string("bridge")});
                (void)oms::oms_pr_attr_set(*h, "location", AttrValue{std::string("mac_if")});
                (void)oms::oms_pr_attr_set(*h, "module objid", AttrValue{static_cast<std::int64_t>(me)});
                (void)oms::oms_pr_attr_set(*h, "address", AttrValue{std::int64_t{777}});
            }
        }
        void handle() {
            const Interrupt& in = intrpt();
            if (in.type != IntrptType::Stream) return;
            auto pk = kp::op_pk_get(in.strm);
            if (pk) (void)kp::op_pk_destroy(*pk);
        }
        FsmDef def_;
    };

    Network net(NetworkConfig{});
    register_arp(net);
    auto ip_hooks = std::make_shared<IpHooks>();
    (void)net.models().add("test_ip", [ip_hooks] {
        return std::unique_ptr<Process>(std::make_unique<IpStub>(ip_hooks));
    });
    (void)net.models().add("test_bridge", [] { return std::unique_ptr<Process>(std::make_unique<BridgeStub>()); });
    net.set_sim_attr(kSimAttrSimEfficiency, AttrValue{std::string("Disabled")});

    IpInterfaceTable table;
    Interface intf;
    intf.name = "RSM";
    intf.port_num = 0;
    intf.physical.primary = IpAddressRange{ip("10.0.0.1"), 24};
    table.interfaces.push_back(intf);
    ip_hooks->table = &table;

    const ObjId node = *net.add_node("RSM");
    ModuleAttrs a;
    a.process_model = "test_ip";
    const ObjId ipm = *net.add_module(node, "ip", ModuleKind::Processor, a);
    a.process_model = kModelName;
    const ObjId arpm = *net.add_module(node, "arp", ModuleKind::Processor, a);
    a.process_model = "test_bridge";
    const ObjId brm = *net.add_module(node, "eth_switch", ModuleKind::Processor, a);
    (void)net.add_stream(ipm, arpm, StreamAttrs{0, 0, SimTime{}, IntrptMethod::Scheduled});
    (void)net.add_stream(arpm, ipm, StreamAttrs{0, 0, SimTime{}, IntrptMethod::Scheduled});
    (void)net.add_stream(arpm, brm, StreamAttrs{1, 0, SimTime{}, IntrptMethod::Scheduled});
    (void)net.add_stream(brm, arpm, StreamAttrs{0, 1, SimTime{}, IntrptMethod::Scheduled});

    REQUIRE(net.run_until(sec(1.0)));
    CHECK(net.errors().empty());
    ProcessorModule* m = net.module(arpm);
    REQUIRE(m);
    auto* arp = dynamic_cast<IpArpV4*>(m->process(m->root()));
    REQUIRE(arp);
    CHECK(arp->operational());
    CHECK(arp->hardware_address() == 777);
}

TEST_CASE("a node with no lower layer at all leaves ARP idle", "[arp][acceptance][lowerlayer]") {
    Network net(NetworkConfig{});
    register_arp(net);
    auto ip_hooks = std::make_shared<IpHooks>();
    (void)net.models().add("test_ip", [ip_hooks] {
        return std::unique_ptr<Process>(std::make_unique<IpStub>(ip_hooks));
    });
    net.set_sim_attr(kSimAttrSimEfficiency, AttrValue{std::string("Disabled")});
    IpInterfaceTable table;
    Interface intf;
    intf.port_num = 0;
    intf.physical.primary = IpAddressRange{ip("10.0.0.1"), 24};
    table.interfaces.push_back(intf);
    ip_hooks->table = &table;
    const ObjId node = *net.add_node("A");
    ModuleAttrs a;
    a.process_model = "test_ip";
    const ObjId ipm = *net.add_module(node, "ip", ModuleKind::Processor, a);
    a.process_model = kModelName;
    const ObjId arpm = *net.add_module(node, "arp", ModuleKind::Processor, a);
    (void)net.add_stream(ipm, arpm, StreamAttrs{0, 0, SimTime{}, IntrptMethod::Scheduled});
    (void)net.add_stream(arpm, ipm, StreamAttrs{0, 0, SimTime{}, IntrptMethod::Scheduled});
    REQUIRE(net.run_until(sec(1.0)));
    ProcessorModule* m = net.module(arpm);
    REQUIRE(m);
    auto* arp = dynamic_cast<IpArpV4*>(m->process(m->root()));
    REQUIRE(arp);
    CHECK(!arp->operational());
    CHECK(arp->hardware_address() == kMacInvalid);
    CHECK(!net.sim_ended());  // an unconnected node is not an error
}

TEST_CASE("a node with no IP process ends the simulation", "[arp][acceptance][errors]") {
    Network net(NetworkConfig{});
    register_arp(net);
    const ObjId node = *net.add_node("A");
    ModuleAttrs a;
    a.process_model = kModelName;
    (void)net.add_module(node, "arp", ModuleKind::Processor, a);
    REQUIRE(net.run_until(sec(1.0)));
    CHECK(net.sim_ended());
    CHECK(net.end_message().find("exactly one ip process") != std::string::npos);
}

TEST_CASE("two MAC processes below one ARP end the simulation", "[arp][acceptance][errors]") {
    Fixture fx;
    fx.set_sim_efficiency(false);
    HostSpec sa;
    sa.name = "A";
    sa.ip = ip("10.0.0.1");
    sa.mac = 1;
    Host& a = fx.add_host(sa);
    // A second MAC process, also a stream neighbour of the ARP module.
    auto extra = std::make_shared<MacHooks>();
    extra->address = 9;
    (void)fx.net().models().add("test_mac_extra", [extra] {
        return std::unique_ptr<Process>(std::make_unique<MacStub>(extra));
    });
    ModuleAttrs ma;
    ma.process_model = "test_mac_extra";
    const ObjId second = *fx.net().add_module(a.node, "mac2", ModuleKind::Processor, ma);
    (void)fx.net().add_stream(a.arp, second, StreamAttrs{2, 0, SimTime{}, IntrptMethod::Scheduled});
    (void)fx.net().add_stream(second, a.arp, StreamAttrs{0, 2, SimTime{}, IntrptMethod::Scheduled});
    fx.script(a, {});
    REQUIRE(fx.run(sec(1.0)));
    CHECK(fx.net().sim_ended());
    CHECK(fx.net().end_message().find("more than one mac process") != std::string::npos);
}

TEST_CASE("an IPv6 next hop is handed off, and dropped while there is no child model",
          "[arp][acceptance][ipv6]") {
    // The real model spawns an `ipv6_nd` child process when an interface has IPv6 enabled and
    // hands every IPv6 next hop and every ICMPv6 datagram to it. That model belongs to a later
    // wave; until it is registered the hand-off points destroy the traffic instead.
    Fixture fx;
    fx.set_sim_efficiency(false);
    HostSpec sa;
    sa.name = "A";
    sa.ip = ip("10.0.0.1");
    sa.mac = 1;
    sa.ipv6 = true;
    Host& a = fx.add_host(sa);
    fx.connect_all(us(20));
    IpRequest r;
    r.at = sec(1.0);
    r.next_hop = ip("10.0.0.2");
    r.size_bits = 400;
    r.family = kAddrFamilyV6;
    fx.script(a, {r});
    REQUIRE(fx.run(sec(2.0)));
    IpArpV4* arp = fx.arp_of(a);
    REQUIRE(arp);
    CHECK(arp->counters().from_ip == 1);
    CHECK(arp->counters().ipv6_handoffs == 0);
    CHECK(arp->counters().ipv6_dropped == 1);
    CHECK(arp->cache().empty());
    CHECK(a.mac_hooks->sent.empty());
    CHECK(!fx.net().sim_ended());
}

TEST_CASE("a packet on any other stream is destroyed", "[arp][acceptance][fsm]") {
    // The UNKNOWN_PACKET transition: a stream that is neither the one from IP nor the one from
    // the lower layer. Here a second IP-like module is wired into ARP's input stream 2.
    Fixture fx;
    fx.set_sim_efficiency(false);
    HostSpec sa;
    sa.name = "A";
    sa.ip = ip("10.0.0.1");
    sa.mac = 1;
    Host& a = fx.add_host(sa);
    auto stray = std::make_shared<IpHooks>();
    stray->script = {IpRequest{sec(1.0), ip("10.0.0.2"), 123}};
    (void)fx.net().models().add("test_stray", [stray] {
        return std::unique_ptr<Process>(std::make_unique<IpStub>(stray));
    });
    ModuleAttrs ma;
    ma.process_model = "test_stray";
    const ObjId other = *fx.net().add_module(a.node, "stray", ModuleKind::Processor, ma);
    (void)fx.net().add_stream(other, a.arp, StreamAttrs{0, 2, SimTime{}, IntrptMethod::Scheduled});
    fx.connect_all(us(20));
    fx.script(a, {});
    REQUIRE(fx.run(sec(2.0)));
    CHECK(fx.net().errors().empty());
    IpArpV4* arp = fx.arp_of(a);
    REQUIRE(arp);
    CHECK(arp->counters().unknown_stream_drops == 1);
    CHECK(arp->counters().from_ip == 0);
    CHECK(arp->cache().empty());
    CHECK(a.mac_hooks->sent.empty());
}

TEST_CASE("a node failure or recovery interrupt reaches the neighbour-discovery child",
          "[arp][acceptance][fsm][ipv6]") {
    // The NODE_FAILREC transition. A stub registered under the name `ipv6_nd` stands in for the
    // real child model: ARP spawns it because the interface has IPv6 enabled, and hands it the
    // remote interrupt.
    struct NdSeen {
        int invocations = 0;
        bool had_init_record = false;
        Ipv6NdInitInfo first{};
    };
    class NdStub final : public Process {
    public:
        explicit NdStub(std::shared_ptr<NdSeen> n) : seen_(std::move(n)) {
            def_.model = "ipv6_nd";
            def_.initial = "idle";
            def_.states = {{"idle", false, "enter", "handle", ""}};
            def_.transitions = {{"idle", "idle", "", "", "tr_0"}};
        }
        const FsmDef& fsm() const override { return def_; }
        void bind(Binder& b) override {
            b.exec("enter", &NdStub::enter);
            b.exec("handle", &NdStub::handle);
        }

    private:
        // The very first invocation enters the initial state: that is the child's own
        // initialisation, and the record ARP hands it arrives as the invocation argument.
        void enter() {
            if (const auto* info = static_cast<const Ipv6NdInitInfo*>(argmem())) {
                seen_->had_init_record = true;
                seen_->first = *info;
            }
        }
        void handle() { ++seen_->invocations; }
        std::shared_ptr<NdSeen> seen_;
        FsmDef def_;
    };

    auto seen = std::make_shared<NdSeen>();
    Fixture fx;
    fx.set_sim_efficiency(false);
    (void)fx.net().models().add("ipv6_nd", [seen] {
        return std::unique_ptr<Process>(std::make_unique<NdStub>(seen));
    });
    HostSpec sa;
    sa.name = "A";
    sa.ip = ip("10.0.0.1");
    sa.mac = 1;
    sa.ipv6 = true;
    Subinterface s0;
    s0.primary = IpAddressRange{ip("10.1.0.1"), 24};
    s0.vid = 10;
    sa.subinterfaces = {s0};
    Host& a = fx.add_host(sa);
    fx.connect_all(us(20));
    // An IPv6 next hop and a remote interrupt both go to the child.
    IpRequest r;
    r.at = sec(1.0);
    r.next_hop = ip("10.0.0.2");
    r.size_bits = 300;
    r.family = kAddrFamilyV6;
    fx.script(a, {r});
    REQUIRE(fx.net().post_remote(a.arp, sec(2.0), 17));
    REQUIRE(fx.run(sec(3.0)));
    CHECK(fx.net().errors().empty());
    IpArpV4* arp = fx.arp_of(a);
    REQUIRE(arp);
    CHECK(arp->counters().ipv6_handoffs == 2);  // the next hop and the failure interrupt
    CHECK(arp->counters().ipv6_dropped == 0);
    // The child's first invocation is the one ARP makes right after creating it (its own
    // initialisation, which enters the initial state and blocks); the two hand-offs then each
    // run its exit executive.
    CHECK(seen->invocations == 2);
    // That first invocation carries the initialisation record, as the reference model's does.
    CHECK(seen->had_init_record);
    CHECK(seen->first.table == a.table);
    CHECK(seen->first.interface_index == 0);
    CHECK(seen->first.strm_to_ip == arp->stream_to_ip());
    CHECK(seen->first.strm_to_mac == arp->stream_to_mac());
    REQUIRE(seen->first.subintf_to_vlan);
    REQUIRE(seen->first.subintf_to_vlan->size() == 1);
    CHECK((*seen->first.subintf_to_vlan)[0] == 10);
    CHECK(seen->first.mac_ici != nullptr);
    // The child's handle is stored in the physical interface and in every sub-interface, so
    // another model can find the process that serves them.
    REQUIRE(arp->interface());
    CHECK(arp->interface()->physical.nd_prohandle.valid());
    REQUIRE(arp->interface()->subinterfaces.size() == 1);
    CHECK(arp->interface()->subinterfaces[0].nd_prohandle ==
          arp->interface()->physical.nd_prohandle);
}

TEST_CASE("no neighbour-discovery child when only a sub-interface has IPv6",
          "[arp][acceptance][ipv6]") {
    // The reference model tests the *physical* interface's IPv6 flag alone, because its
    // interface table sets that flag whenever a sub-interface has IPv6. A hand-built table that
    // breaks the invariant must not spawn a child the reference would not spawn.
    auto invocations = std::make_shared<int>(0);
    class Counter final : public Process {
    public:
        explicit Counter(std::shared_ptr<int> n) : n_(std::move(n)) {
            def_.model = "ipv6_nd";
            def_.initial = "idle";
            def_.states = {{"idle", false, "", "handle", ""}};
            def_.transitions = {{"idle", "idle", "", "", "tr_0"}};
        }
        const FsmDef& fsm() const override { return def_; }
        void bind(Binder& b) override { b.exec("handle", &Counter::handle); }

    private:
        void handle() { ++*n_; }
        std::shared_ptr<int> n_;
        FsmDef def_;
    };
    Fixture fx;
    fx.set_sim_efficiency(false);
    (void)fx.net().models().add("ipv6_nd", [invocations] {
        return std::unique_ptr<Process>(std::make_unique<Counter>(invocations));
    });
    HostSpec sa;
    sa.name = "A";
    sa.ip = ip("10.0.0.1");
    sa.mac = 1;
    sa.ipv6 = false;  // the physical interface has no IPv6 ...
    Subinterface s0;
    s0.primary = IpAddressRange{ip("10.1.0.1"), 24};
    s0.vid = 10;
    s0.ipv6_active = true;  // ... but a sub-interface claims it
    sa.subinterfaces = {s0};
    Host& a = fx.add_host(sa);
    fx.connect_all(us(20));
    fx.script(a, {});
    REQUIRE(fx.run(sec(1.0)));
    CHECK(*invocations == 0);
    REQUIRE(fx.arp_of(a)->interface());
    CHECK(!fx.arp_of(a)->interface()->physical.nd_prohandle.valid());
}

TEST_CASE("a link-aggregation PDU goes straight up to IP", "[arp][acceptance]") {
    // The first thing the lower-layer handler does is let an `lac_pdu` past without any ARP
    // processing at all: no VLAN classification, no format check, no indication ICI.
    // The lower layer here is a module that publishes itself as the MAC and sends one lac_pdu.
    class LacpMac final : public Process {
    public:
        LacpMac() {
            def_.model = "test_lacp_mac";
            def_.initial = "init";
            def_.states = {{"init", true, "init", "", ""}, {"idle", false, "", "handle", ""}};
            def_.transitions = {{"init", "idle", "default", "", "tr_0"}, {"idle", "idle", "", "", "tr_1"}};
            def_.intrpts.begsim = true;
        }
        const FsmDef& fsm() const override { return def_; }
        void bind(Binder& b) override {
            b.exec("init", &LacpMac::init_enter);
            b.exec("handle", &LacpMac::handle);
        }

    private:
        void init_enter() {
            const ObjId me = kp::op_id_self().value_or(kInvalidObjId);
            const ObjId node = kp::op_topo_parent(me).value_or(kInvalidObjId);
            if (auto h = oms::oms_pr_process_register(node, me, self(), "test_lacp_mac"); h) {
                (void)oms::oms_pr_attr_set(*h, "protocol", AttrValue{std::string("mac")});
                (void)oms::oms_pr_attr_set(*h, "module objid", AttrValue{static_cast<std::int64_t>(me)});
                (void)oms::oms_pr_attr_set(*h, "address", AttrValue{std::int64_t{5}});
            }
            (void)kp::op_intrpt_schedule_self(sec(1.0), 0);
        }
        void handle() {
            const Interrupt& in = intrpt();
            if (in.type == IntrptType::Stream) {
                auto pk = kp::op_pk_get(in.strm);
                if (pk) (void)kp::op_pk_destroy(*pk);
                return;
            }
            if (in.type != IntrptType::Self) return;
            auto pk = kp::op_pk_create_fmt("lac_pdu");
            Network* net = kp::op_kp_network();
            if (!pk || !net) return;
            packet::Ici ici = make_eth_mac_ind(net->formats());
            (void)kp::op_ici_attr_set_int64(ici, ici_attr::dest_addr, 5);
            (void)kp::op_ici_attr_set_int64(ici, ici_attr::src_addr, 9);
            (void)kp::op_ici_install(std::move(ici));
            (void)kp::op_pk_send(std::move(*pk), 0);
            (void)kp::op_ici_install(std::nullopt);
        }
        FsmDef def_;
    };

    Network net(NetworkConfig{});
    register_arp(net);
    (void)net.formats().add(packet::FormatDef{"lac_pdu", {packet::FieldDef::uint_("subtype", 24)}});
    net.set_sim_attr(kSimAttrSimEfficiency, AttrValue{std::string("Disabled")});
    auto ip_hooks = std::make_shared<IpHooks>();
    (void)net.models().add("test_ip", [ip_hooks] {
        return std::unique_ptr<Process>(std::make_unique<IpStub>(ip_hooks));
    });
    (void)net.models().add("test_lacp_mac", [] { return std::unique_ptr<Process>(std::make_unique<LacpMac>()); });
    IpInterfaceTable table;
    Interface intf;
    intf.port_num = 0;
    intf.physical.primary = IpAddressRange{ip("10.0.0.1"), 24};
    // A VLAN sub-interface, so that the VLAN classification would have had something to say if
    // the lac_pdu were not let past before it.
    Subinterface s;
    s.primary = IpAddressRange{ip("10.1.0.1"), 24};
    s.vid = 10;
    intf.subinterfaces.push_back(s);
    table.interfaces.push_back(intf);
    ip_hooks->table = &table;
    const ObjId node = *net.add_node("A");
    ModuleAttrs attrs;
    attrs.process_model = "test_ip";
    const ObjId ipm = *net.add_module(node, "ip", ModuleKind::Processor, attrs);
    attrs.process_model = kModelName;
    const ObjId arpm = *net.add_module(node, "arp", ModuleKind::Processor, attrs);
    attrs.process_model = "test_lacp_mac";
    const ObjId lacpm = *net.add_module(node, "mac", ModuleKind::Processor, attrs);
    (void)net.add_stream(ipm, arpm, StreamAttrs{0, 0, SimTime{}, IntrptMethod::Scheduled});
    (void)net.add_stream(arpm, ipm, StreamAttrs{0, 0, SimTime{}, IntrptMethod::Scheduled});
    (void)net.add_stream(arpm, lacpm, StreamAttrs{1, 0, SimTime{}, IntrptMethod::Scheduled});
    (void)net.add_stream(lacpm, arpm, StreamAttrs{0, 1, SimTime{}, IntrptMethod::Scheduled});
    REQUIRE(net.run_until(sec(2.0)));
    CHECK(net.errors().empty());
    ProcessorModule* m = net.module(arpm);
    REQUIRE(m);
    auto* arp = dynamic_cast<IpArpV4*>(m->process(m->root()));
    REQUIRE(arp);
    CHECK(arp->operational());
    CHECK(arp->supported_vlan_count() == 1);
    CHECK(arp->counters().to_ip == 1);
    CHECK(arp->counters().requests_sent == 0);
    CHECK(arp->counters().vlan_drops == 0);
    REQUIRE(ip_hooks->up.size() == 1);
    CHECK(ip_hooks->up[0].size_bits == 24);
    CHECK(!ip_hooks->up[0].had_ici);  // no ip_arp_ind_v4 on this path
}

TEST_CASE("a shut-down interface is invisible to ARP", "[arp][acceptance]") {
    // `shutdown` means what it means in the reference model: IP leaves such an interface out of
    // the table it publishes, so the ARP that serves it never becomes operational. It answers no
    // request, sends no request, runs no ageing sweep, hands nothing up to IP and (in efficiency
    // mode) claims none of its addresses. The control case with the flag cleared shows that each
    // of those assertions can fail - the old version of this test passed either way, because it
    // only ever drove an ARP frame that was addressed to somebody else.
    const ShutdownOutcome down = run_shutdown(true, false);
    CHECK(!down.operational);
    CHECK(down.to_ip == 0);
    CHECK(down.up == 0);
    CHECK(down.replies_sent == 0);
    CHECK(down.requests_sent == 0);
    CHECK(down.sweeps == 0);

    const ShutdownOutcome live = run_shutdown(false, false);
    CHECK(live.operational);
    CHECK(live.to_ip == 2);  // the broadcast datagram, then the one B sent after resolving A
    CHECK(live.up == 2);
    CHECK(live.replies_sent == 1);  // B's request for 10.0.0.1 was answered
    CHECK(live.sweeps == 3);        // t = 0, 5, 10 s

    // In efficiency mode a shut-down interface must not claim its addresses network-wide either,
    // or a peer would happily send datagrams to an interface that is down.
    CHECK(run_shutdown(true, true).table_entries == 1);   // only B's address
    CHECK(run_shutdown(false, true).table_entries == 2);
}

TEST_CASE("an unrecognised ip module data record ends the simulation", "[arp][acceptance][errors]") {
    // The interface table reaches ARP as an opaque handle in a registry attribute. A publisher of
    // something else under that key (the real `ip` module publishes its own record there) must be
    // diagnosed, not dereferenced.
    NetworkConfig cfg;
    Network net(cfg);
    register_arp(net);
    (void)net.models().add("test_foreign_ip", [] { return std::unique_ptr<Process>(std::make_unique<ForeignIp>()); });
    auto mac_hooks = std::make_shared<MacHooks>();
    mac_hooks->address = 1;
    (void)net.models().add("test_mac", [mac_hooks] {
        return std::unique_ptr<Process>(std::make_unique<MacStub>(mac_hooks));
    });
    const ObjId node = *net.add_node("A");
    ModuleAttrs attrs;
    attrs.process_model = "test_foreign_ip";
    const ObjId ipm = *net.add_module(node, "ip", ModuleKind::Processor, attrs);
    attrs.process_model = kModelName;
    const ObjId arpm = *net.add_module(node, "arp", ModuleKind::Processor, attrs);
    attrs.process_model = "test_mac";
    const ObjId macm = *net.add_module(node, "mac", ModuleKind::Processor, attrs);
    (void)net.add_stream(ipm, arpm, StreamAttrs{0, 0, SimTime{}, IntrptMethod::Scheduled});
    (void)net.add_stream(arpm, ipm, StreamAttrs{0, 0, SimTime{}, IntrptMethod::Scheduled});
    (void)net.add_stream(arpm, macm, StreamAttrs{1, 0, SimTime{}, IntrptMethod::Scheduled});
    (void)net.add_stream(macm, arpm, StreamAttrs{0, 1, SimTime{}, IntrptMethod::Scheduled});
    REQUIRE(net.run_until(sec(1.0)));
    CHECK(net.sim_ended());
    CHECK(net.end_message().find("module data record") != std::string::npos);
}

TEST_CASE("a non-positive Timer Granularity ends the simulation instead of hanging",
          "[arp][acceptance][errors]") {
    // The reference model would reschedule its sweep at the current instant for ever, so the run
    // makes no progress and says nothing. A hang is not an observable simulation result, so we
    // refuse the configuration (spec section 15 item 24).
    for (double granularity : {0.0, -5.0}) {
        Fixture fx;
        fx.set_sim_efficiency(false);
        CacheConfig p;
        p.timer_granularity = granularity;
        HostSpec sa;
        sa.name = "A";
        sa.ip = ip("10.0.0.1");
        sa.mac = 1;
        sa.arp_params = p;
        Host& a = fx.add_host(sa);
        fx.connect_all(us(20));
        fx.script(a, {IpRequest{sec(0.5), ip("10.0.0.2"), 300}});
        INFO("granularity " << granularity);
        REQUIRE(fx.run(sec(10.0)));
        CHECK(fx.net().sim_ended());
        CHECK(fx.net().end_message().find("Timer Granularity") != std::string::npos);
        CHECK(fx.arp_of(a)->counters().sweeps == 0);
    }
}

TEST_CASE("a cache that can hold nothing ends the simulation when an entry is needed",
          "[arp][acceptance][errors]") {
    // The third fatal path of the model, reachable with `Cache Size` 0 (or a cache of untried
    // pending entries): the replacement scan finds no entry it may free. It was covered in the
    // cache unit test only; this is the end-to-end case.
    Fixture fx;
    fx.set_sim_efficiency(false);
    CacheConfig p;
    p.cache_size = 0;
    HostSpec sa;
    sa.name = "A";
    sa.ip = ip("10.0.0.1");
    sa.mac = 1;
    sa.arp_params = p;
    Host& a = fx.add_host(sa);
    fx.connect_all(us(20));
    fx.script(a, {IpRequest{sec(1.0), ip("10.0.0.2"), 300}});
    REQUIRE(fx.run(sec(2.0)));
    CHECK(fx.net().sim_ended());
    CHECK(fx.net().end_message().find("no entry that may be replaced") != std::string::npos);
    CHECK(fx.arp_of(a)->counters().requests_sent == 0);
    CHECK(a.mac_hooks->sent.empty());
}

TEST_CASE("ARP survives IP appending to its interface table while the run is going",
          "[arp][acceptance]") {
    // ARP must not hold the address of an element of IP's `std::vector<Interface>`: one
    // `push_back` would invalidate it and every later read and write would be a use-after-free
    // (this scenario fails under ASan when ARP keeps a pointer).
    Fixture fx;
    fx.set_sim_efficiency(false);
    HostSpec sa;
    sa.name = "A";
    sa.ip = ip("10.0.0.1");
    sa.mac = 1;
    HostSpec sb;
    sb.name = "B";
    sb.ip = ip("10.0.0.2");
    sb.mac = 2;
    Host& a = fx.add_host(sa);
    Host& b = fx.add_host(sb);
    fx.connect_all(us(20));
    IpInterfaceTable* table = a.table;
    (void)fx.net().models().add("test_table_grower", [table] {
        return std::unique_ptr<Process>(std::make_unique<TableGrower>(table, sec(0.5)));
    });
    ModuleAttrs ga;
    ga.process_model = "test_table_grower";
    (void)fx.net().add_module(a.node, "grower", ModuleKind::Processor, ga);
    // One resolution before the table grows and one after it.
    fx.script(a, {IpRequest{sec(0.2), ip("10.0.0.2"), 300}, IpRequest{sec(0.8), ip("10.0.0.2"), 400}});
    fx.script(b, {});
    REQUIRE(fx.run(sec(2.0)));
    CHECK(fx.net().errors().empty());
    IpArpV4* arp = fx.arp_of(a);
    REQUIRE(arp);
    REQUIRE(table->interfaces.size() == 9);
    // Still the interface it started with, and the record it writes is that one.
    REQUIRE(arp->interface());
    CHECK(arp->interface()->name == "A.IF0");
    CHECK(arp->interface() == &table->interfaces[0]);
    CHECK(table->interfaces[0].lower_layer_addr == 1);
    CHECK(arp->counters().requests_sent == 1);
    CHECK(arp->counters().resolutions == 1);
    CHECK(arp->counters().sent_to_mac == 3);  // the request and the two datagrams
    CHECK(b.ip_hooks->up.size() == 2);
}

TEST_CASE("a packet handed down during initialisation is diagnosed, not silently swallowed",
          "[arp][acceptance][fsm]") {
    // The four time-0 holding states leave only on a self interrupt, and each of them re-reads
    // the interrupt parameters on the way out, exactly as the reference model does. A stream
    // arrival in one of them therefore matches no transition and is reported - in the reference
    // simulator this is the fatal "no transition out of unforced state". Before the exit
    // executives were added, the stale interrupt type made the unconditional transition fire and
    // ARP advanced a holding state with the packet left sitting in its input stream.
    Fixture fx;
    fx.set_sim_efficiency(false);
    HostSpec sa;
    sa.name = "A";
    sa.ip = ip("10.0.0.1");
    sa.mac = 1;
    HostSpec sb;
    sb.name = "B";
    sb.ip = ip("10.0.0.2");
    sb.mac = 2;
    Host& a = fx.add_host(sa);
    (void)fx.add_host(sb);
    fx.connect_all(us(20));
    fx.script(a, {IpRequest{SimTime{}, ip("10.0.0.2"), 300}});
    REQUIRE(fx.run(sec(1.0)));
    const auto errors = fx.net().errors();
    REQUIRE(errors.size() == 1);
    CHECK(errors[0].message.find("has no transition") != std::string::npos);
    // One nanosecond later the same hand-down is perfectly normal.
    Fixture ok;
    ok.set_sim_efficiency(false);
    Host& a2 = ok.add_host(sa);
    (void)ok.add_host(sb);
    ok.connect_all(us(20));
    ok.script(a2, {IpRequest{SimTime::from_ps(1000), ip("10.0.0.2"), 300}});
    REQUIRE(ok.run(sec(1.0)));
    CHECK(ok.net().errors().empty());
    CHECK(ok.arp_of(a2)->counters().requests_sent == 1);
}
