// The geometry of the node diagram and of the packet-field stack, and the one command the node
// editor needed that this layer did not have.
//
// Nothing here is a widget. That is the point of computing the layout in this library: the rule
// that decides which module a click lands on is checked in the same suite as the rest of the
// tree, with no display and no Qt.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "netlab/model/model.hpp"
#include "netlab/ui/document.hpp"
#include "netlab/ui/node_layout.hpp"
#include "netlab/ui/node_model_commands.hpp"
#include "netlab/ui/packet_commands.hpp"

using Catch::Approx;
using namespace netlab;

namespace {

model::Module module_of(const char* name, model::ModuleKind kind,
                        const char* process_model = "") {
    model::Module m;
    m.name = name;
    m.kind = kind;
    m.process_model = process_model;
    return m;
}

// A node model with something in every band and both kinds of wire in it.
model::Model sample() {
    model::Model m;
    m.name = "node_layout_sample";

    model::ProcessModel pm;
    pm.name = "sink_proc";
    m.process_models.push_back(pm);

    model::NodeModel nm;
    nm.name = "station";
    nm.modules.push_back(module_of("gen", model::ModuleKind::Generator, "sink_proc"));
    nm.modules.push_back(module_of("proc", model::ModuleKind::Processor, "sink_proc"));
    nm.modules.push_back(module_of("queue", model::ModuleKind::Queue));
    nm.modules.push_back(module_of("tx", model::ModuleKind::Transmitter));
    nm.modules.push_back(module_of("rx", model::ModuleKind::Receiver));
    nm.modules.push_back(module_of("drain", model::ModuleKind::Sink));

    nm.connections.push_back(
        model::Connection{"gen_proc", model::ConnKind::Stream, "gen", 0, "proc", 0, "", ""});
    nm.connections.push_back(model::Connection{"proc_queue", model::ConnKind::Stream, "proc", 0,
                                               "queue", 0, "", ""});
    nm.connections.push_back(
        model::Connection{"queue_tx", model::ConnKind::Stream, "queue", 0, "tx", 0, "", ""});
    nm.connections.push_back(
        model::Connection{"rx_proc", model::ConnKind::Stream, "rx", 0, "proc", 1, "", ""});
    nm.connections.push_back(model::Connection{"proc_drain", model::ConnKind::Stream, "proc", 1,
                                               "drain", 0, "", ""});
    nm.connections.push_back(model::Connection{"stat", model::ConnKind::StatWire, "queue", 0,
                                               "proc", 0, "queue size", "offered load"});
    m.node_models.push_back(nm);
    return m;
}

const ui::ModuleBox* box_of(const ui::NodeLayout& l, const std::string& name) {
    for (const ui::ModuleBox& b : l.modules) {
        if (b.name == name) return &b;
    }
    return nullptr;
}

const ui::WireRoute* wire_of(const ui::NodeLayout& l, const std::string& name) {
    for (const ui::WireRoute& w : l.wires) {
        if (w.name == name) return &w;
    }
    return nullptr;
}

model::PacketFormat format_of(const char* name, std::vector<model::PacketField> fields) {
    model::PacketFormat pf;
    pf.name = name;
    pf.fields = std::move(fields);
    return pf;
}

model::PacketField int_field(const char* name, std::uint32_t bits) {
    model::PacketField f;
    f.name = name;
    f.type = model::FieldType::Integer;
    f.bits = bits;
    return f;
}

model::PacketField bytes_field(const char* name, std::uint32_t bits) {
    model::PacketField f;
    f.name = name;
    f.type = model::FieldType::Bytes;
    f.bits = bits;
    return f;
}

model::PacketField packet_field(const char* name, const char* ref) {
    model::PacketField f;
    f.name = name;
    f.type = model::FieldType::Packet;
    f.bits = 0;
    f.format_ref = ref;
    return f;
}

}  // namespace

TEST_CASE("the bands are the module kinds, top to bottom", "[node_layout]") {
    const model::Model m = sample();
    const ui::NodeLayout l = ui::layout_of_node_model(m, "station");
    REQUIRE_FALSE(l.missing);
    REQUIRE(l.modules.size() == 6);

    CHECK(box_of(l, "tx")->band == 0);
    CHECK(box_of(l, "gen")->band == 1);
    CHECK(box_of(l, "proc")->band == 2);
    CHECK(box_of(l, "queue")->band == 2);
    CHECK(box_of(l, "drain")->band == 3);
    CHECK(box_of(l, "rx")->band == 4);

    // `sim/docs/spec-ui.md` 4.2's two anchors, as geometry rather than as a comment.
    CHECK(box_of(l, "tx")->box.y0 < box_of(l, "proc")->box.y0);
    CHECK(box_of(l, "rx")->box.y0 > box_of(l, "proc")->box.y0);

    // Columns are the order of `NodeModel::modules`, and the two middle-band modules are the
    // only ones that share a band.
    CHECK(box_of(l, "proc")->column == 0);
    CHECK(box_of(l, "queue")->column == 1);
    CHECK(box_of(l, "tx")->column == 0);
    CHECK(box_of(l, "proc")->box.x1 < box_of(l, "queue")->box.x0);
}

TEST_CASE("the layout is a pure function of the model", "[node_layout]") {
    const model::Model m = sample();
    CHECK(ui::layout_of_node_model(m, "station") == ui::layout_of_node_model(m, "station"));
    // And it does not depend on anything outside the node model: another node model in the
    // document moves nothing.
    model::Model m2 = m;
    model::NodeModel other;
    other.name = "router";
    other.modules.push_back(module_of("tx", model::ModuleKind::Transmitter));
    m2.node_models.push_back(other);
    CHECK(ui::layout_of_node_model(m2, "station") == ui::layout_of_node_model(m, "station"));
}

TEST_CASE("a node model that is not there has no layout", "[node_layout]") {
    const model::Model m = sample();
    const ui::NodeLayout l = ui::layout_of_node_model(m, "nothing");
    CHECK(l.missing);
    CHECK(l.modules.empty());
    CHECK(l.wires.empty());
    // Still a box with a positive extent, so a view may divide by its width.
    CHECK(l.bounds.x1 > l.bounds.x0);
    CHECK(l.bounds.y1 > l.bounds.y0);
}

TEST_CASE("a wire ends on the boundary of its boxes, not at their centres", "[node_layout]") {
    const model::Model m = sample();
    const ui::NodeLayout l = ui::layout_of_node_model(m, "station");
    const ui::WireRoute* w = wire_of(l, "queue_tx");
    REQUIRE(w != nullptr);
    REQUIRE(w->resolved);
    const ui::ModuleBox* q = box_of(l, "queue");
    const ui::ModuleBox* tx = box_of(l, "tx");
    // The end on the queue is on the queue's edge: inside the box in one axis, on it in the
    // other. The queue is below the transmitter, so the wire leaves through its top.
    CHECK(w->a.y == Approx(q->box.y0));
    CHECK(w->a.x >= q->box.x0);
    CHECK(w->a.x <= q->box.x1);
    CHECK(w->b.y == Approx(tx->box.y1));
    // Neither end is the centre.
    CHECK(w->a.y != Approx(q->centre().y));
}

TEST_CASE("the two wire kinds are not the same thing", "[node_layout]") {
    const model::Model m = sample();
    const ui::NodeLayout l = ui::layout_of_node_model(m, "station");
    const ui::WireRoute* stream = wire_of(l, "proc_queue");
    const ui::WireRoute* stat = wire_of(l, "stat");
    REQUIRE(stream != nullptr);
    REQUIRE(stat != nullptr);
    CHECK(stream->kind == model::ConnKind::Stream);
    CHECK(stat->kind == model::ConnKind::StatWire);
    // A stream's label is its two indices; a statistic wire's is its two statistic names. The
    // index of a statistic wire is always zero and saying "0 -> 0" about one would be a lie
    // dressed as information.
    CHECK(stream->label == "0 \xe2\x86\x92 0");
    CHECK(stat->label == "queue size \xe2\x86\x92 offered load");
    CHECK(wire_of(l, "rx_proc")->label == "0 \xe2\x86\x92 1");
}

TEST_CASE("parallel wires between one pair of modules do not coincide", "[node_layout]") {
    model::Model m = sample();
    model::NodeModel& nm = m.node_models.front();
    // A second stream from the queue to the transmitter, on another output index, plus a
    // statistic wire the other way round: all three share one lane.
    nm.connections.push_back(
        model::Connection{"queue_tx2", model::ConnKind::Stream, "queue", 1, "tx", 1, "", ""});
    nm.connections.push_back(model::Connection{"tx_queue_stat", model::ConnKind::StatWire, "tx", 0,
                                               "queue", 0, "busy", "ready"});
    const ui::NodeLayout l = ui::layout_of_node_model(m, "station");
    const ui::WireRoute* w1 = wire_of(l, "queue_tx");
    const ui::WireRoute* w2 = wire_of(l, "queue_tx2");
    const ui::WireRoute* w3 = wire_of(l, "tx_queue_stat");
    REQUIRE(w1 != nullptr);
    REQUIRE(w2 != nullptr);
    REQUIRE(w3 != nullptr);
    CHECK(w1->via.x != Approx(w2->via.x));
    CHECK(w2->via.x != Approx(w3->via.x));
    CHECK(w1->via.x != Approx(w3->via.x));
    // The lane is the UNORDERED pair, so the wire drawn the other way round is offset from the
    // two that run with it rather than painted down the middle of them.
    CHECK(w3->via.x != Approx((w1->via.x + w2->via.x) / 2.0));
}

TEST_CASE("a single wire between two modules is straight", "[node_layout]") {
    const model::Model m = sample();
    const ui::NodeLayout l = ui::layout_of_node_model(m, "station");
    const ui::WireRoute* w = wire_of(l, "rx_proc");
    REQUIRE(w != nullptr);
    const ui::ModuleBox* rx = box_of(l, "rx");
    const ui::ModuleBox* proc = box_of(l, "proc");
    CHECK(w->via.x == Approx((rx->centre().x + proc->centre().x) / 2.0));
    CHECK(w->via.y == Approx((rx->centre().y + proc->centre().y) / 2.0));
}

TEST_CASE("a module may stream into itself and is drawn as a loop", "[node_layout]") {
    model::Model m = sample();
    m.node_models.front().connections.push_back(
        model::Connection{"self", model::ConnKind::Stream, "proc", 2, "proc", 2, "", ""});
    m.node_models.front().connections.push_back(
        model::Connection{"self2", model::ConnKind::Stream, "proc", 3, "proc", 3, "", ""});
    const ui::NodeLayout l = ui::layout_of_node_model(m, "station");
    const ui::WireRoute* w = wire_of(l, "self");
    const ui::WireRoute* w2 = wire_of(l, "self2");
    REQUIRE(w != nullptr);
    REQUIRE(w2 != nullptr);
    CHECK(w->shape == ui::WireShape::Loop);
    const ui::ModuleBox* proc = box_of(l, "proc");
    CHECK(w->a.x == Approx(proc->box.x1));
    CHECK(w->via.x > proc->box.x1);
    // The second loop on one module reaches further out, so the two are distinguishable.
    CHECK(w2->via.x > w->via.x);
    // And the bounds include the arcs: a view that fitted to the boxes alone would clip them.
    CHECK(l.bounds.x1 > w2->via.x);
}

TEST_CASE("a connection naming a module that is not there is listed but not drawn",
          "[node_layout]") {
    model::Model m = sample();
    // The state between two commands: the model is invalid and the editor is holding it.
    m.node_models.front().connections.push_back(
        model::Connection{"dangling", model::ConnKind::Stream, "proc", 7, "ghost", 0, "", ""});
    const ui::NodeLayout l = ui::layout_of_node_model(m, "station");
    const ui::WireRoute* w = wire_of(l, "dangling");
    REQUIRE(w != nullptr);
    CHECK_FALSE(w->resolved);
    CHECK(w->a == ui::Point{});
    CHECK(w->b == ui::Point{});
    // It contributes nothing to the bounds and nothing to the hit test.
    const ui::NodeLayout without = ui::layout_of_node_model(sample(), "station");
    CHECK(l.bounds == without.bounds);
}

TEST_CASE("a click lands on the module whose box it is in", "[node_layout]") {
    const model::Model m = sample();
    const ui::NodeLayout l = ui::layout_of_node_model(m, "station");
    for (const ui::ModuleBox& b : l.modules) {
        const auto hit = ui::module_at(l, b.centre());
        REQUIRE(hit.has_value());
        CHECK(*hit == b.name);
    }
    // The gap between two boxes of one band is nobody's.
    const ui::ModuleBox* proc = box_of(l, "proc");
    const ui::ModuleBox* queue = box_of(l, "queue");
    const ui::Point gap{(proc->box.x1 + queue->box.x0) / 2.0, proc->centre().y};
    CHECK_FALSE(ui::module_at(l, gap).has_value());
}

TEST_CASE("a click near a wire finds it, and a box beats a wire", "[node_layout]") {
    const model::Model m = sample();
    const ui::NodeLayout l = ui::layout_of_node_model(m, "station");
    const ui::WireRoute* w = wire_of(l, "rx_proc");
    REQUIRE(w != nullptr);
    const auto hit = ui::wire_at(l, w->via, 6.0);
    REQUIRE(hit.has_value());
    CHECK(*hit == "rx_proc");
    // Just off it, past the tolerance.
    CHECK_FALSE(ui::wire_at(l, ui::Point{w->via.x + 40.0, w->via.y}, 6.0).has_value());
    // A point inside a box is a box hit; the caller asks for the module first, which is the
    // precedence `ui::hit_test_all` uses on the canvas.
    const ui::Point in_box = box_of(l, "proc")->centre();
    CHECK(ui::module_at(l, in_box).has_value());
}

TEST_CASE("an empty node model still has usable bounds", "[node_layout]") {
    model::Model m;
    m.name = "empty";
    model::NodeModel nm;
    nm.name = "bare";
    m.node_models.push_back(nm);
    const ui::NodeLayout l = ui::layout_of_node_model(m, "bare");
    CHECK_FALSE(l.missing);
    CHECK(l.modules.empty());
    CHECK(l.bounds.x1 > l.bounds.x0);
    CHECK(l.bounds.y1 > l.bounds.y0);
}

// --- the field stack -----------------------------------------------------------------------

TEST_CASE("a field's share of the stack is its width against the widest field",
          "[format_layout]") {
    model::Model m;
    m.name = "formats";
    m.packet_formats.push_back(format_of(
        "eth", {int_field("dst", 48), int_field("src", 48), int_field("type", 16),
                bytes_field("payload", 8 * 46)}));
    const ui::FormatLayout l = ui::layout_of_packet_format(m, "eth");
    REQUIRE(l.fields.size() == 4);
    CHECK(l.fields[0].bits == 48);
    CHECK(l.fields[3].bits == 368);
    CHECK(l.fields[3].share == Approx(1.0));
    CHECK(l.fields[0].share == Approx(48.0 / 368.0));
    CHECK(l.fields[2].share == Approx(16.0 / 368.0));
    CHECK(l.total.bits == 48 + 48 + 16 + 368);
    CHECK_FALSE(l.total.variable);
    CHECK_FALSE(l.total.cyclic);
    // Header order, which is the list order and not a sort.
    CHECK(l.fields[0].name == "dst");
    CHECK(l.fields[2].name == "type");
}

TEST_CASE("a variable-length field is flagged and the number shown is the fixed part",
          "[format_layout]") {
    model::Model m;
    m.name = "formats";
    m.packet_formats.push_back(
        format_of("frame", {int_field("length", 16), bytes_field("rest", 0)}));
    const ui::FormatLayout l = ui::layout_of_packet_format(m, "frame");
    REQUIRE(l.fields.size() == 2);
    CHECK(l.fields[1].variable);
    CHECK(l.fields[1].bits == 0);
    CHECK(l.total.bits == 16);
    CHECK(l.total.variable);
    // Everything else has zero width, so the variable field is not the widest; the ruler still
    // has a scale.
    CHECK(l.fields[0].share == Approx(1.0));
}

TEST_CASE("a carried format contributes its own width, computed once", "[format_layout]") {
    model::Model m;
    m.name = "formats";
    m.packet_formats.push_back(format_of("inner", {int_field("a", 32), int_field("b", 32)}));
    m.packet_formats.push_back(format_of(
        "outer", {int_field("tag", 8), packet_field("first", "inner"),
                  packet_field("second", "inner")}));
    const ui::FormatLayout l = ui::layout_of_packet_format(m, "outer");
    REQUIRE(l.fields.size() == 3);
    CHECK(l.fields[1].bits == 64);
    CHECK(l.fields[2].bits == 64);
    CHECK(l.total.bits == 8 + 64 + 64);
    // And the same answer as the ruler's own function, which is the point of there being one.
    CHECK(l.total == ui::format_width(m, "outer"));
}

TEST_CASE("a format that contains itself is drawn, not hung on", "[format_layout]") {
    model::Model m;
    m.name = "formats";
    // The state the editor holds between the two commands that make and break it: `SetFieldType`
    // refuses to create it, but a file could already be like this.
    m.packet_formats.push_back(format_of("a", {int_field("h", 8), packet_field("inner", "b")}));
    m.packet_formats.push_back(format_of("b", {packet_field("back", "a")}));
    const ui::FormatLayout l = ui::layout_of_packet_format(m, "a");
    REQUIRE(l.fields.size() == 2);
    CHECK(l.total.cyclic);
    CHECK(l.fields[1].cyclic);
    CHECK(l.total == ui::format_width(m, "a"));
}

TEST_CASE("a field carrying a format that is not there has no width", "[format_layout]") {
    model::Model m;
    m.name = "formats";
    m.packet_formats.push_back(format_of("a", {packet_field("inner", "gone")}));
    const ui::FormatLayout l = ui::layout_of_packet_format(m, "a");
    REQUIRE(l.fields.size() == 1);
    CHECK(l.fields[0].unresolved);
    CHECK(l.fields[0].bits == 0);
    CHECK(l.total.bits == 0);
}

TEST_CASE("a format that is not there has no stack", "[format_layout]") {
    model::Model m;
    m.name = "formats";
    const ui::FormatLayout l = ui::layout_of_packet_format(m, "nothing");
    CHECK(l.missing);
    CHECK(l.fields.empty());
}

TEST_CASE("format_widths answers for every format exactly what format_width does",
          "[format_layout]") {
    model::Model m;
    m.name = "formats";
    m.packet_formats.push_back(format_of("leaf", {int_field("a", 7)}));
    m.packet_formats.push_back(
        format_of("mid", {packet_field("l1", "leaf"), packet_field("l2", "leaf")}));
    m.packet_formats.push_back(format_of("top", {packet_field("m", "mid"), bytes_field("v", 0)}));
    m.packet_formats.push_back(format_of("loop", {packet_field("self", "loop2")}));
    m.packet_formats.push_back(format_of("loop2", {packet_field("back", "loop")}));
    const std::vector<ui::FormatWidth> all = ui::format_widths(m);
    REQUIRE(all.size() == m.packet_formats.size());
    for (std::size_t i = 0; i < m.packet_formats.size(); ++i) {
        CHECK(all[i] == ui::format_width(m, m.packet_formats[i].name));
    }
    CHECK(all[2].variable);
    CHECK(all[3].cyclic);
}

// --- ClearModuleAttr -----------------------------------------------------------------------

TEST_CASE("ClearModuleAttr applies, reverts and leaves the model exactly as it was",
          "[node_model_commands]") {
    model::Model m = sample();
    model::Module& mod = m.node_models.front().modules[2];  // "queue"
    mod.attrs.push_back(model::NamedValue{"capacity", model::Value::integer(100)});
    mod.attrs.push_back(model::NamedValue{"discipline", model::Value::string("fifo")});
    mod.attrs.push_back(model::NamedValue{"service rate", model::Value::real(1e6)});
    const model::Model before = m;

    ui::ClearModuleAttr cmd("station", "queue", "discipline");
    REQUIRE(cmd.apply(m) == ui::EditError::Ok);
    REQUIRE(m.node_models.front().modules[2].attrs.size() == 2);
    CHECK(m.node_models.front().modules[2].attrs[0].name == "capacity");
    CHECK(m.node_models.front().modules[2].attrs[1].name == "service rate");
    cmd.revert(m);
    CHECK(m == before);  // whole-model compare, which is what `operator==` is defaulted for
}

TEST_CASE("ClearModuleAttr refuses what is not there", "[node_model_commands]") {
    model::Model m = sample();
    const model::Model before = m;
    CHECK(ui::ClearModuleAttr("nope", "queue", "x").apply(m) == ui::EditError::NoSuchObject);
    CHECK(ui::ClearModuleAttr("station", "nope", "x").apply(m) == ui::EditError::NoSuchObject);
    // Not assigned: there is nothing to do, which is not a failure and not an undo entry.
    CHECK(ui::ClearModuleAttr("station", "queue", "x").apply(m) == ui::EditError::NothingToDo);
    CHECK(m == before);
}

TEST_CASE("ClearModuleAttr and SetModuleAttr are each other's inverse through the document",
          "[node_model_commands]") {
    ui::Document doc{sample()};
    const model::Model before = doc.model();
    REQUIRE(doc.run(std::make_unique<ui::SetModuleAttr>("station", "queue", "capacity",
                                                        model::Value::integer(50))) ==
            ui::EditError::Ok);
    REQUIRE(doc.run(std::make_unique<ui::ClearModuleAttr>("station", "queue", "capacity")) ==
            ui::EditError::Ok);
    CHECK(doc.model() == before);
    REQUIRE(doc.undo());
    REQUIRE(doc.undo());
    CHECK(doc.model() == before);
    // The description is written for a menu, not for a programmer.
    CHECK(ui::ClearModuleAttr("station", "queue", "capacity").describe() ==
          "clear capacity on queue");
}

TEST_CASE("the kind, type and connection-kind names have one spelling", "[node_layout]") {
    CHECK(std::string(ui::describe(model::ModuleKind::Processor)) == "processor");
    CHECK(std::string(ui::describe(model::ModuleKind::Transmitter)) == "transmitter");
    CHECK(std::string(ui::describe(model::FieldType::Bytes)) == "bytes");
    CHECK(std::string(ui::describe(model::ConnKind::StatWire)) == "statistic wire");
    // Every enumerator has a name: a view that showed "unknown" for a legal kind would be a
    // combo box the user cannot use.
    for (int i = 0; i <= static_cast<int>(model::ModuleKind::Other); ++i) {
        CHECK(std::string(ui::describe(static_cast<model::ModuleKind>(i))) != "unknown");
        CHECK(ui::band_of(static_cast<model::ModuleKind>(i)) >= 0);
        CHECK(ui::band_of(static_cast<model::ModuleKind>(i)) < ui::kBandCount);
    }
    for (int i = 0; i <= static_cast<int>(model::FieldType::Packet); ++i) {
        CHECK(std::string(ui::describe(static_cast<model::FieldType>(i))) != "unknown");
    }
    for (int b = 0; b < ui::kBandCount; ++b) {
        CHECK(std::string(ui::describe_band(b)).size() > 0);
    }
}

// --- the ruler and the boxes have to come from ONE answer -----------------------------------

TEST_CASE("format_widths and format_width agree on a cycle whose members have widths of their own",
          "[format_layout]") {
    // The two functions share one walk and one memo, and each seeds that memo in a different
    // order: `format_width` starts at the format asked for, `format_widths` at the first format
    // of the document. Inside a CYCLE that order decides which member accumulates the other's
    // bits, so the two answers can differ - for a document the validator refuses and an editor
    // holds between the two commands that make and break it.
    model::Model m;
    m.name = "formats";
    // `b` is first in the document; `a` is the one the editor has open.
    m.packet_formats.push_back(format_of("b", {int_field("bh", 16), packet_field("to_a", "a")}));
    m.packet_formats.push_back(format_of("a", {int_field("ah", 8), packet_field("to_b", "b")}));
    const std::vector<ui::FormatWidth> all = ui::format_widths(m);
    REQUIRE(all.size() == 2);
    CHECK(all[0] == ui::format_width(m, "b"));
    CHECK(all[1] == ui::format_width(m, "a"));
}

TEST_CASE("a cyclic stack's ruler does not contradict the boxes drawn under it",
          "[format_layout]") {
    // The ruler is `FormatLayout::total` and each box's number is `FieldBox::bits`: two numbers
    // on one screen. A view that took them from two different walks could say that the whole
    // format is narrower than the single field inside it.
    model::Model m;
    m.name = "formats";
    m.packet_formats.push_back(format_of("b", {int_field("bh", 16), packet_field("to_a", "a")}));
    m.packet_formats.push_back(format_of("a", {int_field("ah", 8), packet_field("to_b", "b")}));
    const ui::FormatLayout l = ui::layout_of_packet_format(m, "a");
    REQUIRE(l.fields.size() == 2);
    CHECK(l.total.cyclic);
    CHECK(l.total == ui::format_width(m, "a"));
    // And the answer does not depend on which of the two the editor has open, which is the
    // thing a user could otherwise see: open `a` and `b` is 24 bits, open `b` and `a` is 8.
    const ui::FormatLayout other = ui::layout_of_packet_format(m, "b");
    CHECK(other.total == ui::format_width(m, "b"));
    CHECK(l.fields[1].bits == other.total.bits);   // `a`'s view of `b`
    CHECK(other.fields[1].bits == l.total.bits);   // `b`'s view of `a`
    // A format with no finite size reports no width at all rather than the partial sum the walk
    // happened to reach, and the field that closes the cycle is marked so the view can say it.
    CHECK(l.total.bits == 0);
    CHECK(l.fields[1].cyclic);
}

// --- stored positions -----------------------------------------------------------------------
//
// `sim/docs/model-authoring.md` 4a: a module carries the position it is drawn at, and this
// layout is the STARTING arrangement rather than the only answer. These are the properties that
// sentence has to mean something.

namespace {

// `sample()` with `name` placed at (x, y).
model::Model placed(const char* name, double x, double y) {
    model::Model m = sample();
    for (model::Module& mod : m.node_models[0].modules) {
        if (mod.name == name) {
            mod.x = x;
            mod.y = y;
            mod.has_position = true;
        }
    }
    return m;
}

}  // namespace

TEST_CASE("a node model nobody has placed lays out exactly as it always did", "[node_layout]") {
    const model::Model m = sample();
    const ui::NodeLayout stored = ui::layout_of_node_model(m, "station");
    const ui::NodeLayout computed =
        ui::layout_of_node_model(m, "station", {}, ui::LayoutMode::Computed);
    // Not merely equivalent: the same layout. Nothing about reading positions changes the answer
    // for a model that carries none, which is what a document written by an older build gets.
    CHECK(stored.modules == computed.modules);
    CHECK(stored.wires == computed.wires);
    CHECK(stored.bounds == computed.bounds);
    CHECK(stored.placed == 0);
    CHECK(stored.unplaced == 6);
    for (const ui::ModuleBox& b : stored.modules) CHECK_FALSE(b.placed);
}

TEST_CASE("a placed module is drawn where the model says", "[node_layout]") {
    const model::Model m = placed("queue", -300.0, 480.0);
    const ui::NodeLayout l = ui::layout_of_node_model(m, "station");
    const ui::ModuleBox* q = box_of(l, "queue");
    REQUIRE(q != nullptr);
    CHECK(q->placed);
    // The stored coordinate is the CENTRE of the box.
    CHECK(q->centre().x == Approx(-300.0));
    CHECK(q->centre().y == Approx(480.0));
    CHECK(l.placed == 1);
    CHECK(l.unplaced == 5);
    // The band stays - it is the module's KIND and not where it happens to be - while the column
    // is only what the engine would have used.
    CHECK(q->band == 2);
    // The wires follow it: geometry has one source and it is this layout.
    const ui::WireRoute* w = wire_of(l, "queue_tx");
    REQUIRE(w != nullptr);
    CHECK(w->a.x >= q->box.x0);
    CHECK(w->a.x <= q->box.x1);
    // And a click lands on it where it now is, not where it was.
    CHECK(ui::module_at(l, ui::Point{-300.0, 480.0}) == std::optional<std::string>("queue"));
}

TEST_CASE("unplaced modules keep their own arrangement, below the placed ones", "[node_layout]") {
    model::Model m = placed("tx", 0.0, 0.0);
    // `rx` is placed too, a long way down; `gen`, `proc`, `queue` and `drain` are not.
    for (model::Module& mod : m.node_models[0].modules) {
        if (mod.name == "rx") {
            mod.x = 240.0;
            mod.y = 900.0;
            mod.has_position = true;
        }
    }
    const ui::NodeLayout l = ui::layout_of_node_model(m, "station");
    CHECK(l.placed == 2);
    CHECK(l.unplaced == 4);
    const double lowest_placed = std::max(box_of(l, "tx")->box.y1, box_of(l, "rx")->box.y1);
    for (const ui::ModuleBox& b : l.modules) {
        if (b.placed) continue;
        // Below everything the author placed: a module nobody has put anywhere is visible, in a
        // block of its own, and never on top of a neighbour.
        CHECK(b.box.y0 > lowest_placed);
    }
    // The block keeps the engine's own arrangement inside it: `proc` is still left of `queue`
    // and still above `drain`.
    CHECK(box_of(l, "proc")->box.x1 < box_of(l, "queue")->box.x0);
    CHECK(box_of(l, "proc")->box.y0 < box_of(l, "drain")->box.y0);
}

TEST_CASE("a placed neighbour does not move an unplaced module's own column", "[node_layout]") {
    // The column counter advances for every module, placed or not, so dragging `proc` does not
    // slide `queue` left into the gap it left behind.
    const ui::NodeLayout before = ui::layout_of_node_model(sample(), "station");
    const model::Model after_model = placed("proc", 1000.0, 1000.0);
    const ui::NodeLayout after = ui::layout_of_node_model(after_model, "station");
    CHECK(box_of(before, "queue")->column == box_of(after, "queue")->column);
}

TEST_CASE("a module added to an arranged node model is placed by the engine", "[node_layout]") {
    model::Model m = sample();
    for (std::size_t i = 0; i < m.node_models[0].modules.size(); ++i) {
        model::Module& mod = m.node_models[0].modules[i];
        mod.x = static_cast<double>(i) * 40.0;
        mod.y = 0.0;
        mod.has_position = true;
    }
    // The state an `AddModule` leaves behind: everything placed but the new one.
    m.node_models[0].modules.push_back(module_of("extra", model::ModuleKind::Queue));
    const ui::NodeLayout l = ui::layout_of_node_model(m, "station");
    CHECK(l.placed == 6);
    CHECK(l.unplaced == 1);
    const ui::ModuleBox* extra = box_of(l, "extra");
    REQUIRE(extra != nullptr);
    CHECK_FALSE(extra->placed);
    // Visible, under the arrangement, and nowhere near column 2 of a 200-wide band.
    for (const ui::ModuleBox& b : l.modules) {
        if (b.placed) CHECK(extra->box.y0 > b.box.y1);
    }
    // There is never a module being drawn whose geometry is unknown: every box has an extent.
    for (const ui::ModuleBox& b : l.modules) {
        CHECK(b.box.x1 > b.box.x0);
        CHECK(b.box.y1 > b.box.y0);
    }
}

TEST_CASE("a non-finite stored coordinate leaves the module to the layout engine",
          "[node_layout][hostile]") {
    model::Model m = placed("queue", std::numeric_limits<double>::quiet_NaN(), 10.0);
    ui::NodeLayout l = ui::layout_of_node_model(m, "station");
    const ui::ModuleBox* q = box_of(l, "queue");
    REQUIRE(q != nullptr);
    CHECK_FALSE(q->placed);
    CHECK(std::isfinite(q->box.x0));
    CHECK(std::isfinite(q->box.y0));
    CHECK(std::isfinite(l.bounds.x0));
    CHECK(std::isfinite(l.bounds.x1));
    // And it is still clickable, which is the reason it is laid out rather than culled: this
    // diagram is the only handle a module has.
    CHECK(ui::module_at(l, q->centre()) == std::optional<std::string>("queue"));

    m = placed("queue", 1.0, std::numeric_limits<double>::infinity());
    l = ui::layout_of_node_model(m, "station");
    CHECK_FALSE(box_of(l, "queue")->placed);
    CHECK(std::isfinite(l.bounds.y1));
}

TEST_CASE("a finite coordinate a very long way out is clamped, not dropped",
          "[node_layout][hostile]") {
    const model::Model m = placed("queue", 1e300, -1e300);
    const ui::NodeLayout l = ui::layout_of_node_model(m, "station");
    const ui::ModuleBox* q = box_of(l, "queue");
    REQUIRE(q != nullptr);
    CHECK(q->placed);
    CHECK(q->centre().x == Approx(ui::kLayoutCoordLimit));
    CHECK(q->centre().y == Approx(-ui::kLayoutCoordLimit));
    // Which is what keeps the rest of the diagram reachable: the bounds stay inside what a
    // scroll bar can address instead of spanning 1e300.
    CHECK(std::abs(l.bounds.x1) < ui::kLayoutCoordLimit * 1.1);
    CHECK(std::abs(l.bounds.y0) < ui::kLayoutCoordLimit * 1.1);
    // The module is at the far edge of what a pointer can reach, and can be dragged back.
    CHECK(ui::module_at(l, q->centre()) == std::optional<std::string>("queue"));
}

TEST_CASE("the computed arrangement is what Arrange would store", "[node_layout]") {
    const model::Model m = sample();
    const std::vector<ui::Point> want = ui::computed_module_positions(m, "station");
    const ui::NodeLayout l = ui::layout_of_node_model(m, "station", {}, ui::LayoutMode::Computed);
    REQUIRE(want.size() == l.modules.size());
    for (std::size_t i = 0; i < want.size(); ++i) CHECK(want[i] == l.modules[i].centre());
    // Asked of a node model whose modules are all placed somewhere else, it still answers with
    // the arrangement rather than with what is stored - that is what makes it an Arrange.
    model::Model arranged = m;
    for (model::Module& mod : arranged.node_models[0].modules) {
        mod.x = 5.0;
        mod.y = 5.0;
        mod.has_position = true;
    }
    CHECK(ui::computed_module_positions(arranged, "station") == want);
    CHECK(ui::computed_module_positions(m, "nothing").empty());
}

TEST_CASE("a two-hundred-module node model is readable once it is arranged", "[node_layout]") {
    // The case section 4a is FOR: three modules per port plus a switching processor. The
    // computed band layout is correct and unreadable - 64 columns per band, over ten thousand
    // units across, a handful of boxes on screen at the zoom the editor opens at. Arranged by
    // hand into a fan it is a diagram a person can work in, and this is that arithmetic with
    // nothing hand-waved: both widths below are measured here, not quoted from somewhere.
    model::Model m;
    m.name = "switch_doc";
    model::ProcessModel pm;
    pm.name = "sw";
    m.process_models.push_back(pm);
    model::NodeModel nm;
    nm.name = "switch64";
    constexpr int kPorts = 64;
    for (int i = 0; i < kPorts; ++i) {
        const std::string n = std::to_string(i);
        nm.modules.push_back(module_of(("rx_" + n).c_str(), model::ModuleKind::Receiver));
        nm.modules.push_back(module_of(("tx_" + n).c_str(), model::ModuleKind::Transmitter));
        nm.modules.push_back(module_of(("q_" + n).c_str(), model::ModuleKind::Queue));
    }
    nm.modules.push_back(module_of("fabric", model::ModuleKind::Processor, "sw"));
    m.node_models.push_back(nm);
    REQUIRE(nm.modules.size() == 193);

    const ui::NodeLayout band = ui::layout_of_node_model(m, "switch64");
    const double band_width = band.bounds.x1 - band.bounds.x0;
    // 64 columns of receivers at 166 units of pitch: wide enough that a 900-pixel pane shows a
    // handful of them, which is the unreadability the decision names.
    CHECK(band_width > 10000.0);

    // Now place them the way an author would: ports down both sides, the fabric in the middle.
    for (int i = 0; i < kPorts; ++i) {
        const double row = static_cast<double>(i) * 60.0;
        for (model::Module& mod : m.node_models[0].modules) {
            const auto place = [&mod, row](const std::string& want, double x) {
                if (mod.name != want) return;
                mod.x = x;
                mod.y = row;
                mod.has_position = true;
            };
            place("rx_" + std::to_string(i), -400.0);
            place("tx_" + std::to_string(i), 400.0);
            place("q_" + std::to_string(i), 0.0);
        }
    }
    for (model::Module& mod : m.node_models[0].modules) {
        if (mod.name == "fabric") { mod.x = 0.0; mod.y = -200.0; mod.has_position = true; }
    }
    const ui::NodeLayout fan = ui::layout_of_node_model(m, "switch64");
    CHECK(fan.placed == 193);
    CHECK(fan.unplaced == 0);
    const double fan_width = fan.bounds.x1 - fan.bounds.x0;
    const double fan_height = fan.bounds.y1 - fan.bounds.y0;
    CHECK(fan_width < 1000.0);
    CHECK(fan_height < 4200.0);
    // Twelve times narrower, and the ports are a column each rather than a row of 64.
    CHECK(band_width / fan_width > 10.0);
    // Every one of the 193 boxes is still addressable: the whole point of arranging it.
    for (const ui::ModuleBox& b : fan.modules) {
        CHECK(ui::module_at(fan, b.centre()) == std::optional<std::string>(b.name));
    }
}
