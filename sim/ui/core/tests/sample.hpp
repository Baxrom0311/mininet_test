#pragma once
// The model the command tests edit, and the one check they all make.
//
// It is deliberately not minimal: lists are in an order that is not the order their references
// are in, there are two subnets one inside the other, a node model with four modules and wiring
// in both directions, a packet format that carries another one, and a scenario that names a node
// twice. A test on a model where every list has one entry passes with an undo that appends.
#include <catch2/catch_test_macros.hpp>

#include <string>
#include <utility>
#include <vector>

#include "netlab/model/model.hpp"
#include "netlab/process/fsm.hpp"
#include "netlab/ui/command.hpp"

namespace netlab::ui::test {

inline model::Module module_of(std::string name, model::ModuleKind kind,
                               std::string process_model = {}) {
    model::Module m;
    m.name = std::move(name);
    m.kind = kind;
    m.process_model = std::move(process_model);
    return m;
}

// The same model with every module unplaced again.
//
// `ui::Document::open` gives a document that carries no module positions the computed
// arrangement, once, on the way in (`sim/docs/model-authoring.md` 4a), so a model that has been
// through a file is not the model that went into it - it has coordinates now. A test that wants
// to compare the STRUCTURE either side of a save strips them with this and says so.
inline model::Model without_module_positions(model::Model m) {
    for (model::NodeModel& nm : m.node_models) {
        for (model::Module& mod : nm.modules) {
            mod.x = 0.0;
            mod.y = 0.0;
            mod.has_position = false;
        }
    }
    return m;
}

inline model::Connection stream_of(std::string name, std::string src, std::int32_t si,
                                   std::string dst, std::int32_t di) {
    model::Connection c;
    c.name = std::move(name);
    c.kind = model::ConnKind::Stream;
    c.src_module = std::move(src);
    c.src_index = si;
    c.dst_module = std::move(dst);
    c.dst_index = di;
    return c;
}

// A promoted attribute definition, which is what a scenario override needs on the other side.
inline model::AttrDef promoted(std::string name, model::ValueKind kind, model::Value def) {
    model::AttrDef d = model::AttrDef::make(std::move(name), kind, std::move(def));
    d.promoted = true;
    return d;
}

inline model::Model sample() {
    model::Model m;
    m.name = "sample";

    model::ProcessModel source;
    source.name = "src_proc";
    source.description = "a source";
    source.packet_formats = {"frame"};
    model::ProcessModel sink;
    sink.name = "sink_proc";
    m.process_models = {source, sink};

    model::PacketFormat ip;
    ip.name = "ip_hdr";
    model::PacketField ttl;
    ttl.name = "ttl";
    ttl.type = model::FieldType::Integer;
    ttl.bits = 8;
    model::PacketField src_addr;
    src_addr.name = "src";
    src_addr.type = model::FieldType::Integer;
    src_addr.bits = 32;
    ip.fields = {ttl, src_addr};

    model::PacketFormat frame;
    frame.name = "frame";
    model::PacketField preamble;
    preamble.name = "preamble";
    preamble.type = model::FieldType::Bytes;
    preamble.bits = 56;
    model::PacketField payload;
    payload.name = "payload";
    payload.type = model::FieldType::Packet;
    payload.bits = 0;
    payload.format_ref = "ip_hdr";
    frame.fields = {preamble, payload};
    // The carried format comes SECOND in the list, so a test that walks the list in order and
    // assumes a reference is already resolved will notice.
    m.packet_formats = {frame, ip};

    model::NodeModel station;
    station.name = "station";
    station.description = "a station";
    station.attributes = {promoted("priority", model::ValueKind::Int, model::Value::integer(0))};
    station.modules = {module_of("proc", model::ModuleKind::Processor, "src_proc"),
                       module_of("queue", model::ModuleKind::Queue),
                       module_of("tx", model::ModuleKind::Transmitter),
                       module_of("rx", model::ModuleKind::Receiver)};
    station.connections = {stream_of("proc_queue", "proc", 0, "queue", 0),
                           stream_of("queue_tx", "queue", 0, "tx", 0),
                           stream_of("rx_proc", "rx", 0, "proc", 0)};
    m.node_models = {station};

    model::LinkModel ptp;
    ptp.name = "ptp";
    ptp.rate_bps = 1e7;
    ptp.delay = SimTime::from_us(5);
    ptp.attributes = {promoted("cost", model::ValueKind::Int, model::Value::integer(1))};
    m.link_models = {ptp};

    model::Subnet outer;
    outer.name = "campus";
    outer.x = 100.0;
    outer.y = 100.0;
    model::Subnet inner;
    inner.name = "floor1";
    inner.parent = "campus";
    inner.x = 20.0;
    inner.y = 30.0;
    m.subnets = {outer, inner};

    const struct {
        const char* name;
        const char* subnet;
        double x, y;
    } nodes[] = {{"a", "", 0.0, 0.0}, {"b", "", 50.0, 0.0}, {"c", "campus", 10.0, 10.0},
                 {"d", "floor1", 5.0, 5.0}, {"e", "floor1", 6.0, 6.0}};
    for (const auto& n : nodes) {
        model::Node node;
        node.name = n.name;
        node.subnet = n.subnet;
        node.node_model = "station";
        node.x = n.x;
        node.y = n.y;
        m.nodes.push_back(node);
    }
    m.nodes[1].attrs.push_back(model::NamedValue{"priority", model::Value::integer(3)});

    // Not in node order, and one of them names the modules at its ends: a_module/b_module are
    // what a module rename and a module delete have to follow into.
    const struct {
        const char* name;
        const char* a;
        const char* b;
        bool ports;
    } links[] = {{"b_c", "b", "c", false}, {"a_b", "a", "b", true}, {"d_e", "d", "e", false},
                 {"a_d", "a", "d", false}};
    for (const auto& l : links) {
        model::Link link;
        link.name = l.name;
        link.link_model = "ptp";
        link.a = l.a;
        link.b = l.b;
        if (l.ports) {
            link.a_module = "tx";
            link.b_module = "rx";
        }
        m.links.push_back(link);
    }
    m.links[0].attrs.push_back(model::NamedValue{"cost", model::Value::integer(7)});

    model::Scenario base;
    base.name = "base";
    base.seed = 7;
    base.duration = SimTime::from_ms(100);
    model::Override ov;
    ov.target_kind = model::TargetKind::Node;
    ov.target = "b";
    ov.attr = "priority";
    ov.value = model::Value::integer(9);
    model::Override ov2;
    ov2.target_kind = model::TargetKind::Link;
    ov2.target = "a_b";
    ov2.attr = "cost";
    ov2.value = model::Value::integer(4);
    base.overrides = {ov, ov2};
    model::StatSelection ss;
    ss.scope = "b";
    ss.name = "throughput";
    base.statistics = {ss};

    model::Scenario loaded = base;
    loaded.name = "loaded";
    loaded.seed = 9001;
    m.scenarios = {base, loaded};
    return m;
}

// A machine with every part of `FsmDef` filled in, including the pieces an editor does not type:
// the interrupt settings, an attribute with a symbolic value, and the documentation strings.
inline process::FsmDef sample_fsm() {
    process::FsmDef def;
    def.model = "src_proc";
    def.initial = "init";
    def.doc = "a two-state source";
    def.subqueue_count = 2;
    def.states = {
        process::StateDef{"init", true, "enter_init", "", "forced start"},
        process::StateDef{"idle", false, "enter_idle", "exit_idle", "waits for a packet"},
        process::StateDef{"send", true, "enter_send", "", ""},
    };
    def.transitions = {
        process::TransitionDef{"init", "idle", "", "", "tr_0"},
        process::TransitionDef{"idle", "send", "packet_ready", "count_it", "tr_1"},
        process::TransitionDef{"idle", "idle", "default", "", ""},
        process::TransitionDef{"send", "idle", "", "", "tr_3"},
    };
    process::AttrDef gap;
    gap.name = "interarrival time";
    gap.default_value = 0.01;
    gap.units = "seconds";
    gap.doc = "mean gap";
    gap.symbols = {{"Infinity", -1.0}, {"None", 0.0}};
    process::AttrDef size;
    size.name = "packet size";
    size.default_value = std::int64_t{1024};
    process::AttrDef label;
    label.name = "label";
    label.default_value = std::string("src");
    def.attributes = {gap, size, label};
    def.state_vars = {"int packets_sent", "double last_time"};
    def.temp_vars = {"Packet* pk"};
    def.intrpts.begsim = true;
    def.intrpts.endsim = false;
    def.intrpts.failure = process::FailMode::LocalOnly;
    def.intrpts.recovery = process::FailMode::NetworkWide;
    def.intrpts.interval = SimTime::from_ms(5);
    def.intrpts.priority = -3;
    def.intrpts.super_priority = true;
    return def;
}

// THE check every command test makes: apply it, revert it, and require the model to compare
// equal to what it started as. `model.hpp` defaults `operator==` on everything, so "equal" is
// every field of every object in every list, in order - which is the strong form, and the one
// that catches an undo that restores a deleted entry to the end of a list.
inline void apply_revert_equal(model::Model& m, Command& c) {
    const model::Model before = m;
    REQUIRE(c.apply(m) == EditError::Ok);
    CHECK_FALSE(m == before);  // a command that changed nothing is a test that proves nothing
    c.revert(m);
    REQUIRE(m == before);
}

// For a command that is expected to be refused: the model must be untouched.
inline void refused(model::Model& m, Command& c, EditError want) {
    const model::Model before = m;
    REQUIRE(c.apply(m) == want);
    REQUIRE(m == before);
}

}  // namespace netlab::ui::test
