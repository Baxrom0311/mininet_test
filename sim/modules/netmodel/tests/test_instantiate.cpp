#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "helpers.hpp"
#include "netlab/model/io.hpp"
#include "netlab/netmodel/instantiate.hpp"

using namespace nmtest;
using namespace netlab::model;
using Catch::Approx;

namespace {
AttrDef promoted(AttrDef d) {
    d.promoted = true;
    return d;
}

// A model with a ptp pair, a radio pair and a three-station bus.
Model make_model() {
    ModelBuilder b("netmodel_rt");
    ProcessModel gen;
    gen.name = "gen_proc";
    b.process_model(gen);
    ProcessModel snk;
    snk.name = "sink_proc";
    b.process_model(snk);

    NodeModel host = make_node_model("host");
    host.attributes.push_back(promoted(AttrDef::make("altitude", ValueKind::Double, Value::real(0.0))));
    host.attributes.push_back(promoted(AttrDef::make("rtx.power", ValueKind::Double, Value::real(100.0))));
    AttrDef traj = promoted(AttrDef::make("trajectory", ValueKind::List, Value::list({})));
    traj.element_kind = ValueKind::Compound;
    traj.fields.push_back(AttrDef::make("time", ValueKind::Double, Value::real(0.0)));
    traj.fields.push_back(AttrDef::make("x", ValueKind::Double, Value::real(0.0)));
    traj.fields.push_back(AttrDef::make("y", ValueKind::Double, Value::real(0.0)));
    traj.fields.push_back(AttrDef::make("altitude", ValueKind::Double, Value::real(0.0)));
    host.attributes.push_back(traj);
    host.modules.push_back(Module{"gen", netlab::model::ModuleKind::Processor, "gen_proc", {}});
    host.modules.push_back(Module{"sink", netlab::model::ModuleKind::Processor, "sink_proc", {}});
    host.modules.push_back(Module{"tx", netlab::model::ModuleKind::Transmitter, "", {{"channel count", Value::integer(2)}, {"data rate", Value::real(5e6)}}});
    host.modules.push_back(Module{"rx", netlab::model::ModuleKind::Receiver, "", {{"channel count", Value::integer(2)}, {"ecc threshold", Value::real(0.01)}}});
    host.modules.push_back(Module{"rtx", netlab::model::ModuleKind::Transmitter, "",
                                  {{"medium", Value::enumerated("radio")}, {"min frequency", Value::real(2400.0)}, {"bandwidth", Value::real(1000.0)},
                                   {"channel [0].data rate", Value::real(2e6)}, {"modulation", Value::string("qpsk")}}});
    host.modules.push_back(Module{"rrx", netlab::model::ModuleKind::Receiver, "",
                                  {{"medium", Value::enumerated("radio")}, {"min frequency", Value::real(2400.0)}, {"bandwidth", Value::real(1000.0)},
                                   {"data rate", Value::real(2e6)}, {"modulation", Value::string("qpsk")}, {"noise figure", Value::real(2.0)},
                                   {"processing gain", Value::real(3.0)}}});
    host.modules.push_back(Module{"btx", netlab::model::ModuleKind::Transmitter, "", {{"medium", Value::enumerated("bus")}}});
    host.modules.push_back(Module{"brx", netlab::model::ModuleKind::Receiver, "", {{"medium", Value::enumerated("bus")}}});
    host.connections.push_back(Connection{"s1", ConnKind::Stream, "gen", 0, "tx", 0, "", ""});
    host.connections.push_back(Connection{"s2", ConnKind::Stream, "gen", 1, "rtx", 0, "", ""});
    host.connections.push_back(Connection{"s3", ConnKind::Stream, "gen", 2, "btx", 0, "", ""});
    host.connections.push_back(Connection{"s4", ConnKind::Stream, "rx", 0, "sink", 0, "", ""});
    host.connections.push_back(Connection{"s5", ConnKind::Stream, "rrx", 0, "sink", 1, "", ""});
    host.connections.push_back(Connection{"s6", ConnKind::Stream, "brx", 0, "sink", 2, "", ""});
    host.connections.push_back(Connection{"w1", ConnKind::StatWire, "tx", 0, "gen", 0, "channel [0].point-to-point transmitter.busy", "instat [0]"});
    b.node_model(host);

    LinkModel ptp;
    ptp.name = "ptp";
    ptp.rate_bps = 1e6;
    ptp.delay = SimTime::from_us(10);
    ptp.error_kind = ErrorKind::BitErrorRate;
    ptp.error_rate = 0.0;
    ptp.attributes.push_back(promoted(AttrDef::make("delay", ValueKind::Double, Value::real(10e-6))));
    ptp.attributes.push_back(promoted(AttrDef::make("channel count", ValueKind::Int, Value::integer(2))));
    ptp.attributes.push_back(promoted(AttrDef::make("ber", ValueKind::Double, Value::real(0.0))));
    b.link_model(ptp);
    LinkModel bus;
    bus.name = "coax";
    bus.kind = LinkKind::Bus;
    bus.rate_bps = 1e6;
    bus.attributes.push_back(promoted(AttrDef::make("delay", ValueKind::Double, Value::real(5e-9))));
    bus.attributes.push_back(promoted(AttrDef::make("a position", ValueKind::Double, Value::real(0.0))));
    bus.attributes.push_back(promoted(AttrDef::make("b position", ValueKind::Double, Value::real(100.0))));
    AttrDef taps = promoted(AttrDef::make("taps", ValueKind::List, Value::list({})));
    taps.element_kind = ValueKind::Compound;
    taps.fields.push_back(AttrDef::make("node", ValueKind::String, Value::string("")));
    taps.fields.push_back(AttrDef::make("position", ValueKind::Double, Value::real(0.0)));
    taps.fields.push_back(AttrDef::make("modules", ValueKind::String, Value::string("")));
    bus.attributes.push_back(taps);
    b.link_model(bus);

    b.node("h1", "host", "", 0, 0);
    b.node("h2", "host", "", 300, 0);
    b.node("h3", "host", "", 600, 0);
    b.node_attr("h2", "altitude", Value::real(10.0));
    b.node_attr("h2", "rtx.power", Value::real(5.0));
    b.node_attr("h3", "trajectory", Value::list({Value::compound({{"time", Value::real(0)}, {"x", Value::real(600)}, {"y", Value::real(0)}, {"altitude", Value::real(0)}}),
                                                  Value::compound({{"time", Value::real(1)}, {"x", Value::real(900)}, {"y", Value::real(0)}, {"altitude", Value::real(0)}})}));
    b.link("l12", "ptp", "h1", "h2");
    b.link_attr("l12", "delay", Value::real(20e-6));
    b.raw().links.back().a_module = "tx";
    b.link("bus", "coax", "h1", "h2");
    b.link_attr("bus", "taps", Value::list({Value::compound({{"node", Value::string("h3")}, {"position", Value::real(200.0)}, {"modules", Value::string("btx,brx")}})}));

    Scenario s;
    s.name = "base";
    s.seed = 5;
    s.duration = SimTime::from_ms(100);
    s.overrides.push_back(Override{TargetKind::Node, "h1", "rtx.power", Value::real(7.0)});
    s.overrides.push_back(Override{TargetKind::Link, "l12", "ber", Value::real(1e-6)});
    b.scenario(s);
    auto m = b.build();
    if (!m) FAIL(m.error().to_string());
    return *m;
}
}  // namespace

TEST_CASE("model round trip: write, load, instantiate; attributes reproduced; traffic flows on every medium") {
    Model m0 = make_model();
    auto bytes = write(m0);
    REQUIRE(bytes);
    auto loaded = load(*bytes);
    REQUIRE(loaded);

    std::vector<Received> got_h2, got_h3, got_h1;
    InstantiateOptions opts;
    opts.scenario = "base";
    opts.process_models["gen_proc"] = [](ProcessContext& c, const ProcessEvent& ev) {
        if (ev.kind == ProcessEvent::Kind::Begin && c.node_name() == "h1") {
            c.send(c.new_packet(1000), 0);  // ptp
            c.send(c.new_packet(1000), 1);  // radio
            c.send(c.new_packet(1000), 2);  // bus
        }
    };
    opts.process_models["sink_proc"] = [&](ProcessContext& c, const ProcessEvent& ev) {
        if (ev.kind != ProcessEvent::Kind::Stream) return;
        auto& v = c.node_name() == "h2" ? got_h2 : (c.node_name() == "h3" ? got_h3 : got_h1);
        v.push_back(Received{c.now(), ev.packet.id(), ev.packet.size_bits(), ev.index});
    };
    auto net = instantiate(*loaded, opts);
    REQUIRE(net);
    Network& n = **net;
    REQUIRE(n.node_count() == 3);
    auto h1 = *n.find_node("h1");
    auto h2 = *n.find_node("h2");
    auto h3 = *n.find_node("h3");
    CHECK(n.position(h2, SimTime{}) == Position{300, 0, 10});
    CHECK(n.position(h3, SimTime::from_ms(500)).x == Approx(750.0));
    auto tx = *n.find_module(h1, "tx");
    CHECK(n.transmitter(h1, tx).channels.size() == 2);
    CHECK(n.transmitter(h1, tx).channels[1].data_rate_bps == 5e6);
    CHECK(n.receiver(h2, *n.find_module(h2, "rx")).ecc_threshold == 0.01);
    auto rtx1 = *n.find_module(h1, "rtx");
    CHECK(n.transmitter(h1, rtx1).medium == Medium::Radio);
    CHECK(n.transmitter(h1, rtx1).channels[0].power_w == 7.0);   // scenario override
    CHECK(n.transmitter(h2, *n.find_module(h2, "rtx")).channels[0].power_w == 5.0);  // instance assignment
    CHECK(n.transmitter(h3, *n.find_module(h3, "rtx")).channels[0].power_w == 100.0);  // model default
    CHECK(n.transmitter(h1, rtx1).channels[0].data_rate_bps == 2e6);
    CHECK(n.transmitter(h1, rtx1).modulation == "qpsk");
    auto rrx = *n.find_module(h2, "rrx");
    CHECK(n.receiver(h2, rrx).noise_figure == 2.0);
    CHECK(n.receiver(h2, rrx).channels[0].processing_gain_db == 3.0);
    CHECK(n.link_count() == 2);
    CHECK(n.ptp_link_delay(0) == SimTime::from_us(20));
    CHECK(n.module_medium(h1, *n.find_module(h1, "btx")) == Medium::Bus);

    n.stats().enable_all();
    REQUIRE(n.start(run_opts(2, 2, 5)));
    REQUIRE(n.run_until(SimTime::from_ms(50)));
    REQUIRE_FALSE(n.first_error());
    // ptp: 1000 bits at the link's 1 Mbit/s + 20 us
    REQUIRE(got_h2.size() >= 2);
    bool ptp_ok = false, radio_ok = false;
    for (const auto& r : got_h2) {
        if (r.stream == 0) ptp_ok = r.time == ms(1) + us(20);
        if (r.stream == 1) radio_ok = r.time == us(500) + ps(1'000'555);  // 2 Mbit/s, sqrt(300^2+10^2)=300.1666 m / 3e8
    }
    CHECK(ptp_ok);
    CHECK(radio_ok);
    // bus: taps at 0, 100 and 200 m with 5 ns/m
    bool bus_h2 = false, bus_h3 = false, bus_self = false;
    for (const auto& r : got_h2) if (r.stream == 2) bus_h2 = r.time == ms(1) + ps(500'000);
    for (const auto& r : got_h3) if (r.stream == 2) bus_h3 = r.time == ms(1) + us(1);
    for (const auto& r : got_h1) if (r.stream == 2) bus_self = r.time == ms(1);
    CHECK(bus_h2);
    CHECK(bus_h3);
    CHECK(bus_self);
    // the stat wire of the node model delivered the transmitter's busy edges to "gen" (no handler reaction, just no error)
    CHECK(n.stats().current(Network::channel_owner("h1", "tx", 0), "throughput (bits/sec)") > 0.0);
}

TEST_CASE("instantiate rejects unknown scenarios and bad references") {
    Model m = make_model();
    InstantiateOptions opts;
    opts.scenario = "nope";
    CHECK_FALSE(instantiate(m, opts));
    Model bad = m;
    bad.links[0].a_module = "sink";  // not a transceiver: validate would reject; instantiate must too
    CHECK_FALSE(instantiate(bad, {}));
}
