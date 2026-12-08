#include "test_helpers.hpp"

namespace nlmtest {
using namespace netlab::model;

namespace {
AttrDef promoted(AttrDef d) {
    d.promoted = true;
    return d;
}
}  // namespace

Model make_sample_model() {
    ModelBuilder b("sample");
    b.description("sample model covering every record kind");

    PacketFormat ip;
    ip.name = "ip_hdr";
    ip.fields.push_back(PacketField{"ttl", FieldType::Integer, 8, Value::integer(64), true, {}});
    ip.fields.push_back(PacketField{"src", FieldType::Integer, 32, {}, false, {}});
    b.packet_format(ip);
    PacketFormat frame;
    frame.name = "frame";
    frame.description = "L2 frame";
    frame.fields.push_back(PacketField{"hdr", FieldType::Packet, 0, {}, false, "ip_hdr"});
    frame.fields.push_back(PacketField{"data", FieldType::Bytes, 0, {}, false, {}});
    b.packet_format(frame);

    ProcessModel gen;
    gen.name = "gen_proc";
    gen.description = "traffic generator";
    AttrDef rate = AttrDef::make("interval", ValueKind::Double, Value::real(0.5));
    rate.has_range = true;
    rate.min = 0.0;
    rate.max = 1e6;
    rate.units = "s";
    gen.attributes.push_back(rate);
    gen.state_table = Value::compound({
        {"begin", Value::enumerated("init")},
        {"states", Value::list({Value::compound({{"name", Value::string("init")}, {"forced", Value::boolean(true)}}),
                                Value::compound({{"name", Value::string("send")}, {"forced", Value::boolean(false)}})})},
    });
    gen.packet_formats = {"frame"};
    gen.extensions.push_back({"note", Value::string("opaque")});
    b.process_model(gen);
    ProcessModel sink;
    sink.name = "sink_proc";
    b.process_model(sink);

    NodeModel host = make_node_model("host");
    host.description = "end host";
    AttrDef r = promoted(AttrDef::make("rate", ValueKind::Double, Value::real(100.0)));
    r.has_range = true;
    r.min = 0;
    r.max = 1e6;
    host.attributes.push_back(r);
    AttrDef mode = promoted(AttrDef::make("mode", ValueKind::Enum, Value::enumerated("fast")));
    mode.enum_values = {"fast", "slow"};
    host.attributes.push_back(mode);
    host.attributes.push_back(promoted(AttrDef::make("label", ValueKind::String, Value::string(""))));
    AttrDef ports = promoted(AttrDef::make("ports", ValueKind::List, Value::list({Value::integer(1), Value::integer(2)})));
    ports.element_kind = ValueKind::Int;
    host.attributes.push_back(ports);
    AttrDef cfg = promoted(AttrDef::make("cfg", ValueKind::Compound,
                                         Value::compound({{"a", Value::integer(1)}, {"b", Value::string("x")}})));
    cfg.fields.push_back(AttrDef::make("a", ValueKind::Int, Value::integer(1)));
    cfg.fields.push_back(AttrDef::make("b", ValueKind::String, Value::string("x")));
    host.attributes.push_back(cfg);
    AttrDef cap;
    cap.name = "capacity";
    cap.kind = ValueKind::Double;
    cap.derived = "rate * 2";
    host.attributes.push_back(cap);
    host.attributes.push_back(AttrDef::make("fixed", ValueKind::Bool, Value::boolean(true)));
    host.modules.push_back(Module{"gen", ModuleKind::Processor, "gen_proc", {{"copies", Value::integer(3)}}});
    host.modules.push_back(Module{"tx", ModuleKind::Transmitter, "", {}});
    host.modules.push_back(Module{"rx", ModuleKind::Receiver, "", {}});
    host.modules.push_back(Module{"sink", ModuleKind::Processor, "sink_proc", {}});
    host.connections.push_back(Connection{"s_gen_tx", ConnKind::Stream, "gen", 0, "tx", 0, "", ""});
    host.connections.push_back(Connection{"s_rx_sink", ConnKind::Stream, "rx", 0, "sink", 0, "", ""});
    host.connections.push_back(Connection{"w_busy", ConnKind::StatWire, "tx", 0, "gen", 0, "channel busy", "rate hint"});
    b.node_model(host);

    LinkModel eth;
    eth.name = "eth10";
    eth.rate_bps = 10e6;
    eth.delay = netlab::SimTime::from_us(5);
    eth.error_kind = ErrorKind::BitErrorRate;
    eth.error_rate = 1e-9;
    eth.attributes.push_back(promoted(AttrDef::make("length_m", ValueKind::Double, Value::real(100.0))));
    b.link_model(eth);

    b.subnet("campus", "", 10, 20);
    b.subnet("lab", "campus", 1.5, -2.5);
    b.node("h1", "host", "campus", 100, 200);
    b.node("h2", "host", "lab", 300, 200);
    b.node("h3", "host");
    b.node_attr("h1", "cfg", Value::compound({{"a", Value::integer(7)}}));  // sorted by name
    b.node_attr("h1", "mode", Value::enumerated("slow"));
    b.node_attr("h1", "rate", Value::real(250.0));
    b.link("l1", "eth10", "h1", "h2");
    b.link_attr("l1", "length_m", Value::real(42.0));
    b.raw().links[0].a_module = "tx";
    b.raw().links[0].b_module = "rx";
    b.link("l2", "eth10", "h2", "h3");

    Scenario s;
    s.name = "base";
    s.description = "baseline";
    s.seed = 0xDEADBEEFCAFEF00DULL;
    s.duration = netlab::SimTime::from_ms(10'000);
    s.overrides.push_back(Override{TargetKind::Node, "h2", "rate", Value::real(10.0)});
    s.overrides.push_back(Override{TargetKind::Link, "l2", "length_m", Value::real(7.0)});
    s.overrides.push_back(Override{TargetKind::Global, "", "sim.warmup", Value::real(1.0)});
    s.statistics.push_back(StatSelection{"*", "throughput", StatMode::Normal, true});
    s.statistics.push_back(StatSelection{"h1", "delay", StatMode::Sampled, false});
    b.scenario(s);
    b.extension("author", Value::string("tests"));

    auto m = b.build();
    if (!m) std::abort();
    return *m;
}

Model make_big_model(std::size_t nodes, std::size_t subnets) {
    ModelBuilder b("big");
    NodeModel router = make_node_model("router");
    router.attributes.push_back(promoted(AttrDef::make("as_number", ValueKind::Int, Value::integer(0))));
    router.attributes.push_back(promoted(AttrDef::make("name_hint", ValueKind::String, Value::string(""))));
    router.modules.push_back(Module{"tx", ModuleKind::Transmitter, "", {}});
    router.modules.push_back(Module{"rx", ModuleKind::Receiver, "", {}});
    b.node_model(router);
    LinkModel l;
    l.name = "ge";
    l.rate_bps = 1e9;
    l.delay = netlab::SimTime::from_us(50);
    b.link_model(l);
    auto& m = b.raw();
    m.subnets.reserve(subnets);
    for (std::size_t i = 0; i < subnets; ++i) m.subnets.push_back(Subnet{"subnet" + std::to_string(i), "", double(i), 0});
    m.nodes.reserve(nodes);
    for (std::size_t i = 0; i < nodes; ++i) {
        Node n;
        n.name = "r" + std::to_string(i);
        n.node_model = "router";
        n.subnet = "subnet" + std::to_string(i % subnets);
        n.x = double(i % 100);
        n.y = double(i / 100);
        n.attrs.push_back({"as_number", Value::integer(static_cast<std::int64_t>(65000 + i % 50))});
        n.attrs.push_back({"name_hint", Value::string("router number " + std::to_string(i))});
        m.nodes.push_back(std::move(n));
    }
    m.links.reserve(nodes * 2);
    for (std::size_t i = 0; i < nodes; ++i) {
        for (std::size_t k : {std::size_t{1}, std::size_t{37}}) {
            Link lk;
            lk.name = "l" + std::to_string(i) + "_" + std::to_string(k);
            lk.link_model = "ge";
            lk.a = "r" + std::to_string(i);
            lk.b = "r" + std::to_string((i + k) % nodes);
            lk.a_module = "tx";
            lk.b_module = "rx";
            m.links.push_back(std::move(lk));
        }
    }
    auto built = b.build();
    if (!built) std::abort();
    return *built;
}

}  // namespace nlmtest
