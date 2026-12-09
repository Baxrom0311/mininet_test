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
    class NdStub final : public Process {
    public:
        explicit NdStub(std::shared_ptr<int> n) : invocations_(std::move(n)) {
            def_.model = "ipv6_nd";
            def_.initial = "idle";
            def_.states = {{"idle", false, "", "handle", ""}};
            def_.transitions = {{"idle", "idle", "", "", "tr_0"}};
        }
        const FsmDef& fsm() const override { return def_; }
        void bind(Binder& b) override { b.exec("handle", &NdStub::handle); }

    private:
        void handle() { ++*invocations_; }
        std::shared_ptr<int> invocations_;
        FsmDef def_;
    };

    auto invocations = std::make_shared<int>(0);
    Fixture fx;
    fx.set_sim_efficiency(false);
    (void)fx.net().models().add("ipv6_nd", [invocations] {
        return std::unique_ptr<Process>(std::make_unique<NdStub>(invocations));
    });
    HostSpec sa;
    sa.name = "A";
    sa.ip = ip("10.0.0.1");
    sa.mac = 1;
    sa.ipv6 = true;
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
    CHECK(*invocations == 2);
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

TEST_CASE("a shut-down interface destroys everything arriving from below",
          "[arp][acceptance]") {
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
    fx.script(b, {IpRequest{sec(1.0), ip("10.0.0.3"), 400}});  // a broadcast request B sends out
    fx.script(a, {});
    a.table->interfaces[0].shutdown = true;
    REQUIRE(fx.run(sec(2.0)));
    IpArpV4* arp = fx.arp_of(a);
    REQUIRE(arp);
    // The ARP frame is still parsed (it is not an IP datagram) but it is not for us.
    CHECK(arp->counters().to_ip == 0);
    CHECK(a.ip_hooks->up.empty());
}
