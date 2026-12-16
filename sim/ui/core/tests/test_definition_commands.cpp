// Making, removing and renaming the definitions a document holds: process models, node models
// and packet formats (section 3.5 of sim/docs/model-authoring.md).
//
// Two claims are made over and over in this file and both are ASSERTED rather than described:
//
//  * what a creation command refuses, the loader refuses too - checked by putting the same
//    definition into the document by hand and asking `model::validate`, which is what a save
//    does (`loader_refuses`);
//  * what it accepts leaves a document the loader still accepts - checked with `model::validate`
//    after the apply, and in one case by writing the document and reading it back.
//
// Everything else is the rule the whole layer is held to: apply, revert, and require the model to
// compare equal to what it started as, field by field and in list order.
#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <string>
#include <vector>

#include "netlab/model/io.hpp"
#include "netlab/process/fsm.hpp"
#include "netlab/ui/definition_commands.hpp"
#include "netlab/ui/document.hpp"
#include "netlab/ui/fsm_codec.hpp"
#include "netlab/ui/packet_commands.hpp"
#include "sample.hpp"
#include "scratch.hpp"

using namespace netlab;
using netlab::ui::EditError;
using netlab::ui::test::apply_revert_equal;
using netlab::ui::test::module_of;
using netlab::ui::test::refused;
using netlab::ui::test::sample;
using netlab::ui::test::sample_fsm;

namespace {

const ui::test::Scratch scratch("definitions");

// THE claim every `DefinitionInvalid` case in this file makes: a definition this layer refuses is
// one the file format refuses as well. Putting it in the document by hand and running the
// validator is the only way to check that without restating the rule a third time.
template <typename T>
void loader_refuses(model::Model m, std::vector<T> model::Model::*list, T def) {
    (m.*list).push_back(std::move(def));
    const auto r = model::validate(m);
    CHECK_FALSE(r.has_value());
}

// A refused definition, both halves at once: the command says `DefinitionInvalid` with a message
// that names the field, and the loader agrees about the definition itself.
template <typename T, typename C>
void definition_refused(model::Model& m, std::vector<T> model::Model::*list, T def, C& c,
                        const std::string& want_path) {
    refused(m, c, EditError::DefinitionInvalid);
    INFO("problem: " << c.problem());
    CHECK(c.problem().find(want_path) == 0);  // the loader's own path, first in the message
    loader_refuses(m, list, std::move(def));
}

const model::Module* module_of_model(const model::Model& m, const std::string& node_model,
                                     const std::string& module) {
    for (const model::NodeModel& nm : m.node_models) {
        if (nm.name != node_model) continue;
        for (const model::Module& mod : nm.modules) {
            if (mod.name == module) return &mod;
        }
    }
    return nullptr;
}

// The sample with a machine in `src_proc`, which is the state a process model is in once anyone
// has drawn anything in the process editor. `sample_fsm().model` is "src_proc", so this is the
// model a rename has to move the name inside the table of.
model::Model sample_with_machine() {
    model::Model m = sample();
    m.process_models.front().state_table = ui::encode_fsm(sample_fsm());
    return m;
}

model::ProcessModel process_model_of(std::string name) {
    model::ProcessModel pm;
    pm.name = std::move(name);
    return pm;
}

model::PacketFormat format_of(std::string name) {
    model::PacketFormat pf;
    pf.name = std::move(name);
    return pf;
}

model::PacketField field_of(std::string name, model::FieldType type, std::uint32_t bits,
                            std::string format_ref = {}) {
    model::PacketField f;
    f.name = std::move(name);
    f.type = type;
    f.bits = bits;
    f.format_ref = std::move(format_ref);
    return f;
}

}  // namespace

TEST_CASE("the document the creation commands edit starts out valid") {
    // Every refusal below claims to be the loader's rule, and that claim is only worth something
    // if the document starts valid and is still valid after the edits that are accepted.
    const model::Model m = sample();
    REQUIRE(model::validate(m).has_value());
    REQUIRE(model::validate(sample_with_machine()).has_value());
}

// --- process models -----------------------------------------------------------------------

TEST_CASE("a process model is created and taken back") {
    model::Model m = sample();
    ui::AddProcessModel add("relay_proc", "forwards what arrives");
    apply_revert_equal(m, add);

    REQUIRE(add.apply(m) == EditError::Ok);
    REQUIRE(model::validate(m).has_value());
    const model::ProcessModel* pm = nullptr;
    for (const model::ProcessModel& p : m.process_models) {
        if (p.name == "relay_proc") pm = &p;
    }
    REQUIRE(pm != nullptr);
    CHECK(pm->description == "forwards what arrives");

    // The machine inside it already knows its own name. Without that, the first `AddState` on a
    // freshly created model would re-encode a table whose `model` is the empty string, and
    // `process::load_model` registers an authored model under exactly that string.
    const auto def = ui::decode_fsm(*pm);
    REQUIRE(def.has_value());
    CHECK(def->model == "relay_proc");
    CHECK(def->states.empty());
}

TEST_CASE("a created process model survives a write and a read") {
    // The strongest form of "this document can still be saved": write the file the simulator
    // reads and read it back.
    model::Model m = sample();
    ui::AddProcessModel add("relay_proc");
    REQUIRE(add.apply(m) == EditError::Ok);
    const std::string path = scratch.file("created.nlm");
    REQUIRE(model::write_file(m, path).has_value());
    const auto back = model::load_file(path);
    REQUIRE(back.has_value());
    CHECK(*back == m);
}

TEST_CASE("a process model is refused for its name") {
    model::Model m = sample();
    SECTION("an empty name") {
        ui::AddProcessModel add(std::string{});
        refused(m, add, EditError::NameInvalid);
    }
    SECTION("a control character in it") {
        ui::AddProcessModel add(std::string("bad\tname"));
        refused(m, add, EditError::NameInvalid);
    }
    SECTION("longer than the format can carry") {
        ui::AddProcessModel add(std::string(model::kMaxNameLength + 1, 'x'));
        refused(m, add, EditError::NameInvalid);
    }
    SECTION("a name the document already uses") {
        ui::AddProcessModel add("src_proc");
        refused(m, add, EditError::NameInUse);
    }
}

TEST_CASE("a process model is refused for what the definition carries") {
    model::Model m = sample();

    SECTION("a packet format it names that the document does not hold") {
        model::ProcessModel pm = process_model_of("relay_proc");
        pm.packet_formats = {"nope"};
        ui::AddProcessModel add(pm);
        definition_refused(m, &model::Model::process_models, pm, add,
                           "packet_formats[0]");
        CHECK(add.problem().find("unknown packet format") != std::string::npos);
    }
    SECTION("the same packet format named twice") {
        model::ProcessModel pm = process_model_of("relay_proc");
        pm.packet_formats = {"frame", "frame"};
        ui::AddProcessModel add(pm);
        definition_refused(m, &model::Model::process_models, pm, add,
                           "packet_formats[1]");
    }
    SECTION("an attribute definition the type system refuses") {
        model::ProcessModel pm = process_model_of("relay_proc");
        model::AttrDef d;
        d.name = "mode";
        d.kind = model::ValueKind::Enum;  // and no values, which is what the validator refuses
        pm.attributes = {d};
        ui::AddProcessModel add(pm);
        definition_refused(m, &model::Model::process_models, pm, add,
                           "attributes[0].enum_values");
    }
    SECTION("an attribute that is both promoted and derived") {
        model::ProcessModel pm = process_model_of("relay_proc");
        model::AttrDef d = model::AttrDef::make("rate", model::ValueKind::Int,
                                                model::Value::integer(1));
        d.promoted = true;
        d.derived = "2 * other";
        pm.attributes = {d};
        ui::AddProcessModel add(pm);
        definition_refused(m, &model::Model::process_models, pm, add,
                           "attributes[0].derived");
    }
    SECTION("a default value of the wrong kind") {
        model::ProcessModel pm = process_model_of("relay_proc");
        pm.attributes = {model::AttrDef::make("rate", model::ValueKind::Int,
                                              model::Value::string("fast"))};
        ui::AddProcessModel add(pm);
        definition_refused(m, &model::Model::process_models, pm, add,
                           "attributes[0].default_value");
    }
}

TEST_CASE("a process model the loader accepts is not refused") {
    // The other half of "no more and no less": an editor that refused a definition the format
    // allows would be weaker than the format for no reason.
    model::Model m = sample();
    model::ProcessModel pm = process_model_of("relay_proc");
    pm.description = "every corner of a definition at once";
    pm.packet_formats = {"frame", "ip_hdr"};
    model::AttrDef mode;
    mode.name = "mode";
    mode.kind = model::ValueKind::Enum;
    mode.enum_values = {"fast", "slow"};
    mode.has_default = true;
    mode.default_value = model::Value::enumerated("fast");
    mode.promoted = true;
    model::AttrDef derived;
    derived.name = "window";
    derived.kind = model::ValueKind::Int;
    derived.derived = "rate * delay";
    model::AttrDef ranged = model::AttrDef::make("rate", model::ValueKind::Double,
                                                 model::Value::real(1.5));
    ranged.has_range = true;
    ranged.min = 0.0;
    ranged.max = 10.0;
    ranged.units = "bits/s";
    pm.attributes = {mode, derived, ranged};
    pm.extensions = {model::NamedValue{"origin", model::Value::string("a test")}};
    pm.state_table = ui::encode_fsm(sample_fsm());

    ui::AddProcessModel add(pm);
    apply_revert_equal(m, add);
    REQUIRE(add.apply(m) == EditError::Ok);
    CHECK(add.problem().empty());
    CHECK(model::validate(m).has_value());
}

TEST_CASE("an unused process model is deleted and comes back where it was") {
    model::Model m = sample();
    // At the FRONT, so that an undo which appends instead of inserting is caught: `.nlm` keeps
    // list order and two models that differ only in it are not equal.
    m.process_models.insert(m.process_models.begin(), process_model_of("aux_proc"));
    REQUIRE(model::validate(m).has_value());

    ui::DeleteProcessModel del("aux_proc");
    apply_revert_equal(m, del);
    REQUIRE(del.apply(m) == EditError::Ok);
    CHECK(del.references() == 0);
    CHECK(del.blocked_by().empty());
    CHECK(m.process_models.front().name == "src_proc");
    CHECK(model::validate(m).has_value());
    del.revert(m);
    CHECK(m.process_models.front().name == "aux_proc");
}

TEST_CASE("a process model a module runs is not deleted") {
    model::Model m = sample();
    // A second node model running the same process model, so the count is a count and not a
    // boolean, and the module reported is a module of a named node model.
    model::NodeModel other;
    other.name = "repeater";
    other.modules = {module_of("fwd", model::ModuleKind::Processor, "src_proc")};
    m.node_models.push_back(other);
    REQUIRE(model::validate(m).has_value());

    ui::DeleteProcessModel del("src_proc");
    refused(m, del, EditError::InUse);
    CHECK(del.references() == 2);
    CHECK(del.blocked_by() == "the module 'proc' of node model 'station'");
}

TEST_CASE("deleting a process model that is not there changes nothing") {
    model::Model m = sample();
    ui::DeleteProcessModel del("ghost_proc");
    refused(m, del, EditError::NoSuchObject);
}

TEST_CASE("renaming a process model moves every reference to it") {
    model::Model m = sample_with_machine();
    ui::RenameProcessModel ren("src_proc", "source_proc");
    apply_revert_equal(m, ren);

    REQUIRE(ren.apply(m) == EditError::Ok);
    CHECK(ren.modules_rewritten() == 1);
    CHECK(ren.state_table_rewritten());
    CHECK(model::validate(m).has_value());

    const model::Module* mod = module_of_model(m, "station", "proc");
    REQUIRE(mod != nullptr);
    CHECK(mod->process_model == "source_proc");

    // The name inside the machine moved too: `process::load_model` registers an authored model
    // under it, and a module looks a process model up in that registry BY NAME. A rename that
    // left it behind would produce a document that validates, saves and loads, and whose module
    // finds no model at run time.
    const auto def = ui::decode_fsm(m.process_models.front());
    REQUIRE(def.has_value());
    CHECK(def->model == "source_proc");
    CHECK(def->states.size() == sample_fsm().states.size());
}

TEST_CASE("a process model with no machine keeps its empty table through a rename") {
    model::Model m = sample();  // `src_proc`'s state table is the default empty compound
    ui::RenameProcessModel ren("src_proc", "source_proc");
    REQUIRE(ren.apply(m) == EditError::Ok);
    CHECK_FALSE(ren.state_table_rewritten());
    // Not rewritten as a version-2 table by an edit that was only asked to move a name.
    CHECK(m.process_models.front().state_table == model::Value::compound({}));
}

TEST_CASE("a process model rename is refused") {
    model::Model m = sample();
    SECTION("onto a name another process model has") {
        ui::RenameProcessModel ren("src_proc", "sink_proc");
        refused(m, ren, EditError::NameInUse);
    }
    SECTION("from a name nothing has") {
        ui::RenameProcessModel ren("ghost_proc", "source_proc");
        refused(m, ren, EditError::NoSuchObject);
    }
    SECTION("to a name the format cannot carry") {
        ui::RenameProcessModel ren("src_proc", std::string{});
        refused(m, ren, EditError::NameInvalid);
    }
    SECTION("onto the name it already has, which is nothing to do") {
        ui::RenameProcessModel ren("src_proc", "src_proc");
        refused(m, ren, EditError::NothingToDo);
    }
}

TEST_CASE("undoing a process model rename rewrites what it wrote, not what matches") {
    // A module that ALREADY names the new name before the rename happens. The document is
    // invalid while it does - the process model is not there yet - which is a state an editor
    // passes through, exactly as `RenameNode`'s overrides do. An undo that went by name would
    // point this module at the old name too, which is silent damage to a node model the user was
    // not editing.
    model::Model m = sample();
    model::NodeModel other;
    other.name = "repeater";
    other.modules = {module_of("fwd", model::ModuleKind::Processor, "source_proc")};
    m.node_models.push_back(other);

    const model::Model before = m;
    ui::RenameProcessModel ren("src_proc", "source_proc");
    REQUIRE(ren.apply(m) == EditError::Ok);
    CHECK(ren.modules_rewritten() == 1);  // the one that said `src_proc`, not the one that did not
    ren.revert(m);
    REQUIRE(m == before);
    CHECK(module_of_model(m, "repeater", "fwd")->process_model == "source_proc");
}

// --- node models --------------------------------------------------------------------------

TEST_CASE("a node model is created and taken back") {
    model::Model m = sample();
    ui::AddNodeModel add("router", "three ports and a queue");
    apply_revert_equal(m, add);
    REQUIRE(add.apply(m) == EditError::Ok);
    // An empty node model is a valid one: a user wires it up over the next several minutes, and
    // a layer that refused the empty state would make the editor impossible to start.
    CHECK(model::validate(m).has_value());
}

TEST_CASE("a node model is refused for what the definition carries") {
    model::Model m = sample();

    SECTION("a module naming a process model that is not there") {
        model::NodeModel nm;
        nm.name = "router";
        nm.modules = {module_of("p", model::ModuleKind::Processor, "nope")};
        ui::AddNodeModel add(nm);
        definition_refused(m, &model::Model::node_models, nm, add,
                           "modules[0].process_model");
        CHECK(add.problem().find("unknown process model") != std::string::npos);
    }
    SECTION("a processor with no process model at all") {
        model::NodeModel nm;
        nm.name = "router";
        nm.modules = {module_of("p", model::ModuleKind::Processor)};
        ui::AddNodeModel add(nm);
        definition_refused(m, &model::Model::node_models, nm, add,
                           "modules[0].process_model");
    }
    SECTION("a stream out of a transmitter, which has no output stream") {
        model::NodeModel nm;
        nm.name = "router";
        nm.modules = {module_of("tx", model::ModuleKind::Transmitter),
                      module_of("q", model::ModuleKind::Queue)};
        nm.connections = {ui::test::stream_of("bad", "tx", 0, "q", 0)};
        ui::AddNodeModel add(nm);
        definition_refused(m, &model::Model::node_models, nm, add,
                           "connections[0].src_module");
    }
    SECTION("a statistic wire with no statistic on one end") {
        model::NodeModel nm;
        nm.name = "router";
        nm.modules = {module_of("q", model::ModuleKind::Queue),
                      module_of("p", model::ModuleKind::Processor, "src_proc")};
        model::Connection c;
        c.name = "wire";
        c.kind = model::ConnKind::StatWire;
        c.src_module = "q";
        c.dst_module = "p";
        c.src_stat = "queue size";
        nm.connections = {c};
        ui::AddNodeModel add(nm);
        definition_refused(m, &model::Model::node_models, nm, add,
                           "connections[0].dst_stat");
    }
    SECTION("a name the document already uses") {
        ui::AddNodeModel add("station");
        refused(m, add, EditError::NameInUse);
    }
}

TEST_CASE("a node model the loader accepts is not refused") {
    model::Model m = sample();
    model::NodeModel nm;
    nm.name = "router";
    nm.attributes = {ui::test::promoted("ports", model::ValueKind::Int, model::Value::integer(4))};
    nm.modules = {module_of("rx", model::ModuleKind::Receiver),
                  module_of("p", model::ModuleKind::Processor, "src_proc"),
                  module_of("q", model::ModuleKind::Queue, "sink_proc"),
                  module_of("tx", model::ModuleKind::Transmitter)};
    nm.connections = {ui::test::stream_of("in", "rx", 0, "p", 0),
                      ui::test::stream_of("mid", "p", 0, "q", 3),
                      ui::test::stream_of("out", "q", 0, "tx", 0)};
    ui::AddNodeModel add(nm);
    apply_revert_equal(m, add);
    REQUIRE(add.apply(m) == EditError::Ok);
    CHECK(model::validate(m).has_value());
}

TEST_CASE("an unused node model is deleted and comes back where it was") {
    model::Model m = sample();
    m.node_models.insert(m.node_models.begin(), model::make_node_model("spare"));
    REQUIRE(model::validate(m).has_value());

    ui::DeleteNodeModel del("spare");
    apply_revert_equal(m, del);
    REQUIRE(del.apply(m) == EditError::Ok);
    CHECK(del.references() == 0);
    CHECK(m.node_models.front().name == "station");
    CHECK(model::validate(m).has_value());
    del.revert(m);
    CHECK(m.node_models.front().name == "spare");
}

TEST_CASE("a node model nodes are built from is not deleted") {
    model::Model m = sample();
    ui::DeleteNodeModel del("station");
    refused(m, del, EditError::InUse);
    CHECK(del.references() == 5);
    CHECK(del.blocked_by() == "the node 'a'");
}

TEST_CASE("renaming a node model moves every node that is built from it") {
    model::Model m = sample();
    ui::RenameNodeModel ren("station", "host");
    apply_revert_equal(m, ren);

    REQUIRE(ren.apply(m) == EditError::Ok);
    CHECK(ren.nodes_rewritten() == 5);
    CHECK(model::validate(m).has_value());
    for (const model::Node& n : m.nodes) CHECK(n.node_model == "host");
}

TEST_CASE("undoing a node model rename leaves a node that already said the new name") {
    model::Model m = sample();
    m.nodes[2].node_model = "host";  // invalid for the moment, which an editor is allowed to be
    const model::Model before = m;
    ui::RenameNodeModel ren("station", "host");
    REQUIRE(ren.apply(m) == EditError::Ok);
    CHECK(ren.nodes_rewritten() == 4);
    ren.revert(m);
    REQUIRE(m == before);
    CHECK(m.nodes[2].node_model == "host");
}

// --- packet formats -----------------------------------------------------------------------

TEST_CASE("a packet format is created and taken back") {
    model::Model m = sample();
    ui::AddPacketFormat add("arp_hdr", "address resolution");
    apply_revert_equal(m, add);
    REQUIRE(add.apply(m) == EditError::Ok);
    CHECK(model::validate(m).has_value());
}

TEST_CASE("a packet format that carries another is created") {
    model::Model m = sample();
    model::PacketFormat pf = format_of("tunnel");
    pf.fields = {field_of("len", model::FieldType::Integer, 16),
                 field_of("inner", model::FieldType::Packet, 0, "frame")};
    ui::AddPacketFormat add(pf);
    apply_revert_equal(m, add);
    REQUIRE(add.apply(m) == EditError::Ok);
    CHECK(model::validate(m).has_value());
    // The ruler agrees that the carried format is counted: 16 bits plus the frame's own.
    CHECK(ui::format_width(m, "tunnel").bits == 16 + ui::format_width(m, "frame").bits);
}

TEST_CASE("a packet format is refused for what the definition carries") {
    model::Model m = sample();

    SECTION("a float that is neither 32 nor 64 bits wide") {
        model::PacketFormat pf = format_of("odd");
        pf.fields = {field_of("x", model::FieldType::Float, 37)};
        ui::AddPacketFormat add(pf);
        definition_refused(m, &model::Model::packet_formats, pf, add,
                           "fields[0].bits");
    }
    SECTION("a bytes field that is not a whole number of bytes") {
        model::PacketFormat pf = format_of("odd");
        pf.fields = {field_of("x", model::FieldType::Bytes, 7)};
        ui::AddPacketFormat add(pf);
        definition_refused(m, &model::Model::packet_formats, pf, add,
                           "fields[0].bits");
    }
    SECTION("a carried format that is not in the document") {
        model::PacketFormat pf = format_of("odd");
        pf.fields = {field_of("inner", model::FieldType::Packet, 0, "nope")};
        ui::AddPacketFormat add(pf);
        definition_refused(m, &model::Model::packet_formats, pf, add,
                           "fields[0].format_ref");
    }
    SECTION("two fields of one name") {
        model::PacketFormat pf = format_of("odd");
        pf.fields = {field_of("x", model::FieldType::Integer, 8),
                     field_of("x", model::FieldType::Integer, 8)};
        ui::AddPacketFormat add(pf);
        definition_refused(m, &model::Model::packet_formats, pf, add,
                           "fields[1].name");
    }
    SECTION("a format that carries itself, which has no finite size") {
        model::PacketFormat pf = format_of("loop");
        pf.fields = {field_of("inner", model::FieldType::Packet, 0, "loop")};
        ui::AddPacketFormat add(pf);
        refused(m, add, EditError::DefinitionInvalid);
        CHECK(add.problem().find("contains itself") != std::string::npos);
        loader_refuses(m, &model::Model::packet_formats, pf);
    }
    SECTION("a name the document already uses") {
        ui::AddPacketFormat add("frame");
        refused(m, add, EditError::NameInUse);
    }
}

TEST_CASE("an unused packet format is deleted and comes back where it was") {
    model::Model m = sample();
    m.packet_formats.insert(m.packet_formats.begin(), format_of("arp_hdr"));
    REQUIRE(model::validate(m).has_value());

    ui::DeletePacketFormat del("arp_hdr");
    apply_revert_equal(m, del);
    REQUIRE(del.apply(m) == EditError::Ok);
    CHECK(del.references() == 0);
    CHECK(m.packet_formats.front().name == "frame");
    CHECK(model::validate(m).has_value());
    del.revert(m);
    CHECK(m.packet_formats.front().name == "arp_hdr");
}

TEST_CASE("a packet format something still refers to is not deleted") {
    model::Model m = sample();
    SECTION("a field of another header carries it") {
        ui::DeletePacketFormat del("ip_hdr");
        refused(m, del, EditError::InUse);
        CHECK(del.references() == 1);
        CHECK(del.blocked_by() == "the field 'payload' of packet format 'frame'");
    }
    SECTION("a process model names it") {
        ui::DeletePacketFormat del("frame");
        refused(m, del, EditError::InUse);
        CHECK(del.references() == 1);
        CHECK(del.blocked_by() == "the process model 'src_proc'");
    }
}

TEST_CASE("a format that carries itself can still be deleted") {
    // The document is invalid while it holds one - the validator calls it "contains itself" - and
    // an editor has to be able to get out of that state. Counting a format's own field as a reason
    // not to delete it would leave the document unrepairable from the editor that made it.
    model::Model m = sample();
    model::PacketFormat pf = format_of("loop");
    pf.fields = {field_of("inner", model::FieldType::Packet, 0, "loop")};
    m.packet_formats.push_back(pf);
    REQUIRE_FALSE(model::validate(m).has_value());

    ui::DeletePacketFormat del("loop");
    apply_revert_equal(m, del);
    REQUIRE(del.apply(m) == EditError::Ok);
    CHECK(del.references() == 0);
    CHECK(model::validate(m).has_value());  // the document is repaired by the delete
}

TEST_CASE("renaming a packet format moves every reference to it") {
    SECTION("the fields that carry it") {
        model::Model m = sample();
        ui::RenamePacketFormat ren("ip_hdr", "ipv4_hdr");
        apply_revert_equal(m, ren);
        REQUIRE(ren.apply(m) == EditError::Ok);
        CHECK(ren.fields_rewritten() == 1);
        CHECK(ren.process_models_rewritten() == 0);
        CHECK(model::validate(m).has_value());
        CHECK(m.packet_formats.front().fields[1].format_ref == "ipv4_hdr");
    }
    SECTION("the process models that name it") {
        model::Model m = sample();
        ui::RenamePacketFormat ren("frame", "eth_frame");
        apply_revert_equal(m, ren);
        REQUIRE(ren.apply(m) == EditError::Ok);
        CHECK(ren.process_models_rewritten() == 1);
        CHECK(model::validate(m).has_value());
        CHECK(m.process_models.front().packet_formats.front() == "eth_frame");
    }
    SECTION("onto a name another format has") {
        model::Model m = sample();
        ui::RenamePacketFormat ren("frame", "ip_hdr");
        refused(m, ren, EditError::NameInUse);
    }
}

// --- through the document -------------------------------------------------------------------

TEST_CASE("one creation is one undo entry, and the undo puts the document back exactly") {
    ui::Document doc(sample());
    const model::Model before = doc.model();
    REQUIRE(doc.validity().valid);

    REQUIRE(doc.run(std::make_unique<ui::AddProcessModel>("relay_proc")) == EditError::Ok);
    REQUIRE(doc.run(std::make_unique<ui::AddNodeModel>("router")) == EditError::Ok);
    REQUIRE(doc.run(std::make_unique<ui::AddPacketFormat>("arp_hdr")) == EditError::Ok);
    CHECK(doc.modified());
    CHECK(doc.validity().valid);
    CHECK(doc.undo_text() == "add packet format arp_hdr");

    REQUIRE(doc.undo());
    REQUIRE(doc.undo());
    REQUIRE(doc.undo());
    CHECK_FALSE(doc.can_undo());
    CHECK(doc.model() == before);  // every list in the order it was in

    REQUIRE(doc.redo());
    REQUIRE(doc.redo());
    REQUIRE(doc.redo());
    CHECK(doc.validity().valid);
    CHECK(doc.model().process_models.size() == before.process_models.size() + 1);
}

TEST_CASE("a refused creation leaves the document and its history alone") {
    ui::Document doc(sample());
    const model::Model before = doc.model();
    REQUIRE(doc.run(std::make_unique<ui::AddProcessModel>("src_proc")) == EditError::NameInUse);
    CHECK(doc.model() == before);
    CHECK_FALSE(doc.can_undo());
    CHECK_FALSE(doc.modified());
}

TEST_CASE("a rename through the document keeps it valid and keeps the selection by name") {
    ui::Document doc(sample());
    doc.selection().add(ui::ObjectRef{ui::ObjectKind::Node, "b"});
    REQUIRE(doc.run(std::make_unique<ui::RenameNodeModel>("station", "host")) == EditError::Ok);
    CHECK(doc.validity().valid);
    // A selection in this layer is a NAME, and a node model rename moves no node's name, so the
    // selection is untouched by it - which is the whole reason references are names here.
    REQUIRE(doc.selection().size() == 1);
    CHECK(doc.selection().refs().front().name == "b");
}

TEST_CASE("every refused definition says what is wrong with it") {
    // `DefinitionInvalid` on its own is not a message a person can act on, so the contract is
    // that it never arrives alone.
    model::Model m = sample();
    model::PacketFormat pf = format_of("odd");
    pf.fields = {field_of("x", model::FieldType::Float, 37)};
    ui::AddPacketFormat add(pf);
    REQUIRE(add.apply(m) == EditError::DefinitionInvalid);
    CHECK_FALSE(add.problem().empty());
    CHECK(add.problem() == "fields[0].bits: float field needs 32 or 64 bits");
    CHECK(std::string(ui::describe(EditError::DefinitionInvalid)).find("definition") !=
          std::string::npos);
}
