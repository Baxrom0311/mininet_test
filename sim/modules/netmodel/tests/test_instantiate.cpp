// Instantiation of a Network from a .nlm model: attribute lookup, promotion, overrides, round trip.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "netlab/model/io.hpp"
#include "netlab/netmodel/instantiate.hpp"
#include "test_helpers.hpp"

using namespace nmtest;
using namespace netlab::model;
using Catch::Matchers::WithinRel;

namespace {
AttrDef promoted(AttrDef d) {
    d.promoted = true;
    return d;
}

Model make_model() {
    ModelBuilder b("netmodel-sample");
    ProcessModel src;
    src.name = "src_proc";
    src.attributes.push_back(AttrDef::make("interval", ValueKind::Double, Value::real(0.01)));
    src.attributes.push_back(AttrDef::make("size", ValueKind::Int, Value::integer(8000)));
    src.attributes.push_back(AttrDef::make("count", ValueKind::Int, Value::integer(0)));
    b.process_model(src);
    ProcessModel sink;
    sink.name = "sink_proc";
    b.process_model(sink);

    NodeModel host = make_node_model("host");
    host.attributes.push_back(promoted(AttrDef::make("altitude", ValueKind::Double, Value::real(0.0))));
    host.attributes.push_back(promoted(AttrDef::make("tx.data rate", ValueKind::Double, Value::real(0.0))));
    host.attributes.push_back(promoted(AttrDef::make("src.count", ValueKind::Int, Value::integer(0))));
    AttrDef traj = promoted(AttrDef::make("trajectory", ValueKind::List, Value::list({})));
    traj.element_kind = ValueKind::Compound;
    traj.fields.push_back(AttrDef::make("time", ValueKind::Double, Value::real(0.0)));
    traj.fields.push_back(AttrDef::make("x", ValueKind::Double, Value::real(0.0)));
    traj.fields.push_back(AttrDef::make("y", ValueKind::Double, Value::real(0.0)));
    traj.fields.push_back(AttrDef::make("altitude", ValueKind::Double, Value::real(0.0)));
    host.attributes.push_back(traj);
    host.modules.push_back(Module{"src", ModuleKind::Processor, "src_proc", {{"interval", Value::real(0.01)}}});
    host.modules.push_back(Module{"tx", ModuleKind::Transmitter, "", {{"channel count", Value::integer(1)}, {"packet formats", Value::string("unformatted, eth")}}});
    host.modules.push_back(Module{"rx", ModuleKind::Receiver, "", {{"ecc threshold", Value::real(1.0)}}});
    host.modules.push_back(Module{"sink", ModuleKind::Processor, "sink_proc", {}});
    host.connections.push_back(Connection{"s_src_tx", ConnKind::Stream, "src", 0, "tx", 0, "", ""});
    host.connections.push_back(Connection{"s_rx_sink", ConnKind::Stream, "rx", 0, "sink", 0, "", ""});
    host.connections.push_back(Connection{"w_busy", ConnKind::StatWire, "tx", 0, "src", 0, "channel [0] point-to-point transmitter.busy", "busy"});
    b.node_model(host);

    LinkModel ppp;
    ppp.name = "ppp";
    ppp.rate_bps = 1e6;
    ppp.delay = SimTime::from_ms(2);
    ppp.error_kind = ErrorKind::BitErrorRate;
    ppp.error_rate = 0.0;
    ppp.attributes.push_back(promoted(AttrDef::make("delay", ValueKind::Double, Value::real(0.002))));
    ppp.attributes.push_back(promoted(AttrDef::make("ber", ValueKind::Double, Value::real(0.0))));
    b.link_model(ppp);

    b.node("h1", "host", "", 0, 0);
    b.node("h2", "host", "", 3000, 4000);
    b.node_attr("h2", "altitude", Value::real(10.0));
    b.node_attr("h2", "tx.data rate", Value::real(2e6));
    b.node_attr("h2", "trajectory", Value::list({Value::compound({{"time", Value::real(1.0)}, {"x", Value::real(3000.0)}, {"y", Value::real(5000.0)}, {"altitude", Value::real(10.0)}})}));
    b.link("l1", "ppp", "h1", "h2");
    b.raw().links[0].a_module = "tx";

    Scenario s;
    s.name = "base";
    s.seed = 4242;
    s.duration = SimTime::from_seconds(1);
    s.overrides.push_back(Override{TargetKind::Link, "l1", "delay", Value::real(0.005)});
    s.overrides.push_back(Override{TargetKind::Node, "h1", "src.count", Value::integer(3)});
    s.statistics.push_back(StatSelection{"*", "point-to-point.throughput (bits/sec) -->", StatMode::Normal, true});
    s.statistics.push_back(StatSelection{"h2", "Traffic Sink.End-to-End Delay (seconds)", StatMode::Normal, true});
    s.statistics.push_back(StatSelection{"h1", "Traffic Sink.End-to-End Delay (seconds)", StatMode::Disabled, true});
    b.scenario(s);
    auto m = b.build();
    if (!m) FAIL(m.error().to_string());
    return *m;
}

ProcessRegistry make_registry() {
    ProcessRegistry reg;
    reg.add("src_proc", [](const ProcessSpec& spec) -> std::unique_ptr<ProcessBehaviour> {
        double interval = 0.01;
        std::int64_t size = 8000, count = 0;
        for (const auto& a : spec.attrs) {
            if (a.name == "interval") interval = a.value.d;
            if (a.name == "size") size = a.value.i;
            if (a.name == "count") count = a.value.i;
        }
        return std::make_unique<behaviours::PeriodicSource>(SimTime::from_seconds(interval), SimTime::from_seconds(interval),
                                                            static_cast<std::uint64_t>(size), static_cast<std::uint64_t>(count));
    });
    reg.add("sink_proc", [](const ProcessSpec&) -> std::unique_ptr<ProcessBehaviour> { return std::make_unique<behaviours::Sink>(); });
    return reg;
}
}  // namespace

TEST_CASE("instantiate: round trip through .nlm bytes, attribute lookup, promotion and overrides", "[instantiate]") {
    Model m0 = make_model();
    auto bytes = write(m0);
    REQUIRE(bytes.has_value());
    auto loaded = load(*bytes);
    REQUIRE(loaded.has_value());
    const Model& m = *loaded;  // the canonical writer sorts attribute lists by name; semantics are unchanged
    REQUIRE(m.nodes.size() == m0.nodes.size());
    REQUIRE(m.nodes[1].attrs.size() == 3);

    const Scenario* sc = &m.scenarios[0];
    // link: override > instance > default
    auto d = effective_link_attr(m, m.links[0], sc, "delay");
    REQUIRE(d.has_value());
    REQUIRE(d->d == 0.005);
    REQUIRE(effective_link_attr(m, m.links[0], nullptr, "delay")->d == 0.002);
    REQUIRE_FALSE(effective_link_attr(m, m.links[0], sc, "nonexistent").has_value());
    // node: instance > default; promotion of module attrs
    REQUIRE(effective_node_attr(m, m.nodes[1], sc, "altitude")->d == 10.0);
    REQUIRE(effective_node_attr(m, m.nodes[0], sc, "altitude")->d == 0.0);
    const auto& host = m.node_models[0];
    REQUIRE(effective_module_attr(m, m.nodes[1], host.modules[1], sc, "data rate")->d == 2e6);
    REQUIRE(effective_module_attr(m, m.nodes[0], host.modules[1], sc, "data rate")->d == 0.0);  // node-model default of the promoted attr
    REQUIRE(effective_module_attr(m, m.nodes[0], host.modules[1], nullptr, "data rate")->d == 0.0);
    REQUIRE(effective_module_attr(m, m.nodes[0], host.modules[0], sc, "count")->i == 3);  // scenario override of a promoted module attr
    REQUIRE(effective_module_attr(m, m.nodes[0], host.modules[0], sc, "interval")->d == 0.01);

    auto inst = instantiate(m, make_registry());
    REQUIRE(inst.has_value());
    REQUIRE(inst->seed == 4242);
    REQUIRE(inst->duration == SimTime::from_seconds(1));
    REQUIRE(inst->scenario == "base");
    Network& net = *inst->network;
    REQUIRE(net.node_count() == 2);
    REQUIRE(net.link_count() == 1);
    auto h1 = *net.find_node("h1");
    auto h2 = *net.find_node("h2");
    REQUIRE(net.position(h2, SimTime{}) == Position{3000, 4000, 10});
    REQUIRE(net.position(h2, SimTime::from_ms(500)) == Position{3000, 4500, 10});
    const auto& la = net.link_attrs(0);
    REQUIRE(la.delay == SimTime::from_ms(5));
    REQUIRE(la.data_rate_bps == 1e6);
    REQUIRE(la.ber == 0.0);
    auto tx2 = *net.find_module(h2, "tx");
    REQUIRE(net.tx_channel(h2, tx2, 0).attrs.data_rate_bps == 2e6);
    REQUIRE(net.tx_channel(h2, tx2, 0).attrs.packet_formats == std::vector<std::string>{"unformatted", "eth"});
    auto tx1 = *net.find_module(h1, "tx");
    REQUIRE(net.tx_channel(h1, tx1, 0).attrs.data_rate_bps == 0.0);
    auto rx1 = *net.find_module(h1, "rx");
    REQUIRE(net.rx_channel(h1, rx1, 0).attrs.ecc_threshold == 1.0);
    REQUIRE(net.module_type(h1, *net.find_module(h1, "src")) == ModuleType::Processor);

    REQUIRE(run_network(net, inst->duration, 2, 2));
    // h1 sends 3 packets (count override) at 10 ms intervals over 1 Mbit/s + 5 ms; h2 sends 99 packets at 2 Mbit/s.
    REQUIRE(net.rx_channel(h2, *net.find_module(h2, "rx"), 0).packets_accepted == 3);
    REQUIRE(net.rx_channel(h1, rx1, 0).packets_accepted == 99);
    auto* thr = net.stats().find("l1", "point-to-point.throughput (bits/sec) -->");
    REQUIRE(thr != nullptr);
    REQUIRE(thr->vector_enabled());
    REQUIRE_THAT(thr->scalar(net.run_start(), net.run_end()), WithinRel(24000.0, 1e-12));
    auto* back = net.stats().find("l1", "point-to-point.throughput (bits/sec) <--");
    REQUIRE_FALSE(back->vector_enabled());
    REQUIRE(net.stats().find("h2.sink", "Traffic Sink.End-to-End Delay (seconds)")->vector_enabled());
    REQUIRE_FALSE(net.stats().find("h1.sink", "Traffic Sink.End-to-End Delay (seconds)")->vector_enabled());
    REQUIRE_THAT(net.stats().find("h2.sink", "Traffic Sink.End-to-End Delay (seconds)")->samples().mean(), WithinRel(0.013, 1e-9));
}

TEST_CASE("instantiate: options and errors", "[instantiate]") {
    Model m = make_model();
    // unknown scenario
    InstantiateOptions o;
    o.scenario = "nope";
    REQUIRE_FALSE(instantiate(m, make_registry(), o).has_value());
    // missing factory -> error, or inert behaviour when allowed
    ProcessRegistry empty;
    REQUIRE_FALSE(instantiate(m, empty).has_value());
    InstantiateOptions allow;
    allow.allow_missing_processes = true;
    allow.seed = 99;
    auto inst = instantiate(m, empty, allow);
    REQUIRE(inst.has_value());
    REQUIRE(inst->seed == 99);
    REQUIRE(run_network(*inst->network, SimTime::from_ms(10)));
    // bus and radio kinds from the link model / transceiver attribute
    Model mb = make_model();
    mb.link_models[0].kind = netlab::model::LinkKind::Bus;
    mb.link_models[0].delay = SimTime::from_ns(5);  // 5 ns per metre
    mb.scenarios[0].overrides.erase(mb.scenarios[0].overrides.begin());  // drop the delay override
    mb.links[0].a_module.clear();
    REQUIRE(validate(mb).has_value());
    auto ib = instantiate(mb, make_registry());
    REQUIRE(ib.has_value());
    auto& nb = *ib->network;
    REQUIRE(nb.link_count() == 1);
    REQUIRE(nb.link_kind(0) == netlab::netmodel::LinkKind::Bus);
    REQUIRE_THAT(nb.link_attrs(0).bus_delay_s_per_m, WithinRel(0.002, 1e-12));  // link-model default attr "delay" = 0.002 s/m
    auto h1 = *nb.find_node("h1");
    REQUIRE(nb.module_kind(h1, *nb.find_module(h1, "tx")) == netlab::netmodel::LinkKind::Bus);
    REQUIRE(run_network(nb, SimTime::from_ms(100)));
    REQUIRE(nb.rx_channel(h1, *nb.find_module(h1, "rx"), 0).packets_received > 0);

    Model mr = make_model();
    mr.node_models[0].modules[1].attrs.push_back({"transceiver", Value::enumerated("radio")});
    mr.node_models[0].modules[1].attrs.push_back({"power", Value::real(0.1)});
    mr.node_models[0].modules[1].attrs.push_back({"bandwidth", Value::real(1e6)});
    mr.node_models[0].modules[1].attrs.push_back({"min frequency", Value::real(1e9)});
    mr.node_models[0].modules[1].attrs.push_back({"data rate", Value::real(1e6)});
    mr.node_models[0].modules[2].attrs.push_back({"transceiver", Value::enumerated("radio")});
    mr.node_models[0].modules[2].attrs.push_back({"bandwidth", Value::real(1e6)});
    mr.node_models[0].modules[2].attrs.push_back({"min frequency", Value::real(1e9)});
    mr.node_models[0].modules[2].attrs.push_back({"data rate", Value::real(1e6)});
    mr.links.clear();
    mr.scenarios[0].overrides.erase(mr.scenarios[0].overrides.begin());
    // the promoted node attribute "tx.data rate" wins over the module attribute: make both radios 1 Mbit/s
    mr.nodes[0].attrs.push_back({"tx.data rate", Value::real(1e6)});
    for (auto& a : mr.nodes[1].attrs)
        if (a.name == "tx.data rate") a.value = Value::real(1e6);
    REQUIRE(validate(mr).has_value());
    auto ir = instantiate(mr, make_registry());
    REQUIRE(ir.has_value());
    auto& nr = *ir->network;
    auto r1 = *nr.find_node("h1");
    REQUIRE(nr.module_kind(r1, *nr.find_module(r1, "tx")) == netlab::netmodel::LinkKind::Radio);
    REQUIRE(nr.tx_channel(r1, *nr.find_module(r1, "tx"), 0).attrs.power_w == 0.1);
    REQUIRE(run_network(nr, SimTime::from_ms(100)));
    REQUIRE(nr.rx_channel(r1, *nr.find_module(r1, "rx"), 0).packets_received > 0);
    REQUIRE(nr.rx_channel(r1, *nr.find_module(r1, "rx"), 0).packets_accepted > 0);
}

namespace {
void set_module_attr(Model& m, std::size_t module, const std::string& name, Value v) {
    for (auto& a : m.node_models[0].modules[module].attrs)
        if (a.name == name) {
            a.value = std::move(v);
            return;
        }
    m.node_models[0].modules[module].attrs.push_back({name, std::move(v)});
}
}  // namespace

TEST_CASE("instantiate: channel count must be a positive integer (no UB on huge doubles)", "[instantiate]") {
    for (Value v : {Value::real(1e300), Value::real(0.0), Value::integer(0), Value::integer(-3), Value::real(1.5), Value::string("two")}) {
        Model m = make_model();
        set_module_attr(m, 1, "channel count", v);
        auto inst = instantiate(m, make_registry());
        REQUIRE_FALSE(inst.has_value());
        REQUIRE(inst.error().code == Errc::Model);
    }
    Model m = make_model();
    set_module_attr(m, 1, "channel count", Value::real(2.0));  // integral double is fine
    set_module_attr(m, 2, "channel count", Value::integer(2));
    auto inst = instantiate(m, make_registry());
    REQUIRE(inst.has_value());
    auto h1 = *inst->network->find_node("h1");
    REQUIRE(inst->network->channel_count(h1, *inst->network->find_module(h1, "tx")) == 2);
}

TEST_CASE("instantiate: numeric 'Distance Based' sentinel, delay range and OPNET attribute spelling", "[instantiate]") {
    Model m = make_model();
    m.scenarios[0].overrides.erase(m.scenarios[0].overrides.begin());  // drop the delay override
    std::erase_if(m.nodes[1].attrs, [](const NamedValue& a) { return a.name == "trajectory" || a.name == "altitude"; });  // static h2 at (3000, 4000)
    m.links[0].attrs.push_back({"delay", Value::real(1e15)});           // OPNET's numeric "Distance Based"
    m.links[0].attrs.push_back({"Propagation Speed", Value::real(2e8)});
    auto inst = instantiate(m, make_registry());
    REQUIRE(inst.has_value());
    const auto& la = inst->network->link_attrs(0);
    REQUIRE(la.distance_based);
    REQUIRE(la.propagation_speed_mps == 2e8);
    auto cons = inst->network->partition_constraints();
    REQUIRE(cons.size() == 1);
    REQUIRE(cons[0].min_delay == SimTime::from_us(25));  // 5000 m / 2e8 m/s
    REQUIRE(run_network(*inst->network, SimTime::from_ms(50)));

    Model big = make_model();
    big.scenarios[0].overrides.erase(big.scenarios[0].overrides.begin());
    big.links[0].attrs.push_back({"delay", Value::real(1e8)});  // 3 years: does not fit int64 picoseconds
    auto bad = instantiate(big, make_registry());
    REQUIRE_FALSE(bad.has_value());
    REQUIRE(bad.error().code == Errc::Model);
}

TEST_CASE("instantiate: receiver-module attributes are scalars; radio modulation defaults to bpsk", "[instantiate]") {
    Model m = make_model();
    set_module_attr(m, 2, "ecc threshold", Value::list({Value::real(0.0), Value::real(1.0)}));
    auto bad = instantiate(m, make_registry());
    REQUIRE_FALSE(bad.has_value());
    REQUIRE(bad.error().code == Errc::Model);
    Model m2 = make_model();
    set_module_attr(m2, 2, "noise figure", Value::list({Value::real(2.0)}));
    REQUIRE_FALSE(instantiate(m2, make_registry()).has_value());
    Model m3 = make_model();
    set_module_attr(m3, 2, "channel count", Value::integer(2));
    set_module_attr(m3, 1, "channel count", Value::integer(2));
    set_module_attr(m3, 2, "noise figure", Value::real(3.0));
    set_module_attr(m3, 2, "transceiver", Value::enumerated("radio"));
    set_module_attr(m3, 1, "transceiver", Value::enumerated("radio"));
    m3.links.clear();
    auto inst = instantiate(m3, make_registry());
    REQUIRE(inst.has_value());
    auto h1 = *inst->network->find_node("h1");
    auto rx = *inst->network->find_module(h1, "rx");
    auto tx = *inst->network->find_module(h1, "tx");
    for (std::uint32_t ch = 0; ch < 2; ++ch) {
        REQUIRE(inst->network->rx_channel(h1, rx, ch).attrs.noise_figure == 3.0);
        REQUIRE(inst->network->rx_channel(h1, rx, ch).attrs.ecc_threshold == 1.0);
        REQUIRE(inst->network->rx_channel(h1, rx, ch).attrs.modulation == "bpsk");
        REQUIRE(inst->network->tx_channel(h1, tx, ch).attrs.modulation == "bpsk");
    }
}
