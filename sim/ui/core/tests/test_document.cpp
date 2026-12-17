// The document: the undo stack, the modified flag, and continuous validation.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "netlab/model/io.hpp"
#include "netlab/ui/commands.hpp"
#include "netlab/ui/document.hpp"
#include "netlab/ui/fsm_codec.hpp"
#include "netlab/ui/fsm_layout.hpp"
#include "netlab/ui/node_layout.hpp"
#include "sample.hpp"
#include "scratch.hpp"

using namespace netlab;
using netlab::ui::EditError;

namespace {

model::Model two_nodes() {
    model::Model m;
    m.name = "doc";
    model::NodeModel nm;
    nm.name = "station";
    m.node_models.push_back(nm);
    model::LinkModel lm;
    lm.name = "10baseT";
    lm.rate_bps = 1e7;
    m.link_models.push_back(lm);
    for (const char* n : {"a", "b"}) {
        model::Node node;
        node.name = n;
        node.node_model = "station";
        m.nodes.push_back(node);
    }
    return m;
}

}  // namespace

TEST_CASE("undo and redo walk the history and nothing else", "[ui][document]") {
    ui::Document doc(two_nodes());
    REQUIRE_FALSE(doc.modified());
    REQUIRE_FALSE(doc.can_undo());

    REQUIRE(doc.run(std::make_unique<ui::AddNode>("c", "station", 1.0, 2.0)) == EditError::Ok);
    CHECK(doc.modified());
    CHECK(doc.can_undo());
    CHECK(doc.undo_text() == "add c");
    CHECK(doc.model().nodes.size() == 3);

    REQUIRE(doc.undo());
    CHECK(doc.model().nodes.size() == 2);
    CHECK(doc.can_redo());
    CHECK(doc.redo_text() == "add c");
    // Back where it started, so it is no longer modified.
    CHECK_FALSE(doc.modified());

    REQUIRE(doc.redo());
    CHECK(doc.model().nodes.size() == 3);
    CHECK(doc.modified());
    CHECK_FALSE(doc.can_redo());
}

TEST_CASE("a refused command touches neither the model nor the stacks", "[ui][document]") {
    ui::Document doc(two_nodes());
    REQUIRE(doc.run(std::make_unique<ui::AddNode>("c", "station", 0.0, 0.0)) == EditError::Ok);
    const model::Model before = doc.model();

    CHECK(doc.run(std::make_unique<ui::AddNode>("c", "station", 9.0, 9.0)) == EditError::NameInUse);
    CHECK(doc.model() == before);
    // The refused command must not have become the thing undo would take back.
    CHECK(doc.undo_text() == "add c");
    REQUIRE(doc.undo());
    CHECK(doc.model().nodes.size() == 2);
}

TEST_CASE("a new edit discards the redo branch", "[ui][document]") {
    ui::Document doc(two_nodes());
    REQUIRE(doc.run(std::make_unique<ui::AddNode>("c", "station", 0.0, 0.0)) == EditError::Ok);
    REQUIRE(doc.undo());
    REQUIRE(doc.can_redo());

    REQUIRE(doc.run(std::make_unique<ui::AddNode>("d", "station", 0.0, 0.0)) == EditError::Ok);
    CHECK_FALSE(doc.can_redo());
    CHECK(doc.model().nodes.size() == 3);
    CHECK(doc.model().nodes.back().name == "d");
}

TEST_CASE("undoing back to the last save makes the document clean again", "[ui][document]") {
    ui::Document doc(two_nodes());
    REQUIRE(doc.run(std::make_unique<ui::AddNode>("c", "station", 0.0, 0.0)) == EditError::Ok);
    doc.mark_saved();
    CHECK_FALSE(doc.modified());

    REQUIRE(doc.run(std::make_unique<ui::AddNode>("d", "station", 0.0, 0.0)) == EditError::Ok);
    CHECK(doc.modified());
    REQUIRE(doc.undo());
    CHECK_FALSE(doc.modified());  // back at the saved point
    REQUIRE(doc.redo());
    CHECK(doc.modified());
}

TEST_CASE("an edit that branches away from the saved point leaves the document modified",
          "[ui][document]") {
    // Saved after two edits, undone once, then a DIFFERENT edit: the file on disk is no longer
    // reachable by undoing, so the document must stay modified however far it is undone.
    ui::Document doc(two_nodes());
    REQUIRE(doc.run(std::make_unique<ui::AddNode>("c", "station", 0.0, 0.0)) == EditError::Ok);
    REQUIRE(doc.run(std::make_unique<ui::AddNode>("d", "station", 0.0, 0.0)) == EditError::Ok);
    doc.mark_saved();

    REQUIRE(doc.undo());
    CHECK(doc.modified());
    REQUIRE(doc.run(std::make_unique<ui::AddNode>("e", "station", 0.0, 0.0)) == EditError::Ok);
    CHECK(doc.modified());
    REQUIRE(doc.undo());
    CHECK(doc.modified());
    REQUIRE(doc.undo());
    CHECK(doc.modified());
}

TEST_CASE("the document is allowed to be invalid while it is being built", "[ui][document]") {
    // A link cannot be drawn before the node it ends on exists, so an invalid model is a state
    // to report, not an edit to refuse. What must NOT happen is the document going quiet about
    // it until save time.
    ui::Document doc(two_nodes());
    REQUIRE(doc.validity().valid);

    // A node whose node model is not in the document: a model a user reaches by deleting the
    // model a node was using, which is an ordinary thing to do mid-edit.
    REQUIRE(doc.run(std::make_unique<ui::AddNode>("c", "no-such-model", 0.0, 0.0)) == EditError::Ok);
    CHECK_FALSE(doc.validity().valid);
    CHECK_FALSE(doc.validity().message.empty());

    REQUIRE(doc.undo());
    CHECK(doc.validity().valid);
    CHECK(doc.validity().message.empty());
}

TEST_CASE("the selection never names an object the document no longer holds", "[ui][document]") {
    // A selection is not an edit and goes on no undo stack - but it has to follow the model, or
    // a property sheet shows a deleted node and the delete command reports `NoSuchObject` for
    // something the user can see highlighted.
    ui::Document doc(two_nodes());
    doc.selection().add(ui::ObjectRef{ui::ObjectKind::Node, "a"});
    doc.selection().add(ui::ObjectRef{ui::ObjectKind::Node, "b"});
    CHECK(doc.selection().size() == 2);

    REQUIRE(doc.run(std::make_unique<ui::DeleteNode>("b")) == EditError::Ok);
    CHECK(doc.selection().size() == 1);
    CHECK(doc.selection().contains(ui::ObjectRef{ui::ObjectKind::Node, "a"}));

    // An undo brings the node back, but not the selection: what was selected before the delete
    // is not something the document remembers, and inventing it would be guessing.
    REQUIRE(doc.undo());
    CHECK(doc.selection().size() == 1);
    CHECK(doc.selection().add(ui::ObjectRef{ui::ObjectKind::Node, "b"}));

    // A redo of the delete prunes it again.
    REQUIRE(doc.redo());
    CHECK(doc.selection().size() == 1);
}

// --- the starting arrangement, on the way in ------------------------------------------------
//
// `sim/docs/model-authoring.md` 4a: the computed layout is what a model read out of a document
// that carries no positions is GIVEN, so there is never a model being drawn whose geometry is
// unknown. Opening a file is where that happens.

namespace {
const netlab::ui::test::Scratch kGeomScratch("geometry");

model::Model one_node_model() {
    model::Model m;
    m.name = "geom";
    model::ProcessModel pm;
    pm.name = "p";
    m.process_models.push_back(pm);
    model::NodeModel nm;
    nm.name = "station";
    for (const auto& [name, kind] :
         {std::pair{"proc", model::ModuleKind::Processor}, std::pair{"q", model::ModuleKind::Queue},
          std::pair{"tx", model::ModuleKind::Transmitter}}) {
        model::Module mod;
        mod.name = name;
        mod.kind = kind;
        if (kind == model::ModuleKind::Processor) mod.process_model = "p";
        nm.modules.push_back(mod);
    }
    m.node_models.push_back(nm);
    return m;
}
}  // namespace

TEST_CASE("opening a document with no module positions gives it the computed arrangement") {
    const std::string path = kGeomScratch.file("unplaced.nlm");
    {
        // Written the way a build before positions existed would have: minor 0, nothing placed.
        model::Model m = one_node_model();
        m.format_minor = 0;
        REQUIRE(model::write_file(m, path).has_value());
    }
    auto doc = ui::Document::open(path);
    REQUIRE(doc.has_value());
    CHECK(doc->arranged_on_open() == 3);
    const std::vector<ui::Point> want = ui::computed_module_positions(doc->model(), "station");
    REQUIRE(want.size() == 3);
    for (std::size_t i = 0; i < want.size(); ++i) {
        const model::Module& mod = doc->model().node_models[0].modules[i];
        CHECK(mod.has_position);
        CHECK(mod.x == want[i].x);
        CHECK(mod.y == want[i].y);
    }
    // Reading a file is not an edit: the document is clean and there is nothing to undo. The
    // arrangement rides along with the next save the user makes for a reason of their own.
    CHECK_FALSE(doc->modified());
    CHECK_FALSE(doc->can_undo());
    CHECK(doc->validity().valid);

    // ... and it is then WRITTEN BACK, which is the other half of the sentence. Opening the
    // document a second time gives nothing an arrangement, because it has one.
    REQUIRE(doc->save().has_value());
    auto again = ui::Document::open(path);
    REQUIRE(again.has_value());
    CHECK(again->arranged_on_open() == 0);
    CHECK(again->model() == doc->model());
}

TEST_CASE("a document that carries positions is opened untouched") {
    const std::string path = kGeomScratch.file("placed.nlm");
    model::Model m = one_node_model();
    for (model::Module& mod : m.node_models[0].modules) {
        mod.x = 11.0;
        mod.y = 22.0;
        mod.has_position = true;
    }
    REQUIRE(model::write_file(m, path).has_value());
    auto doc = ui::Document::open(path);
    REQUIRE(doc.has_value());
    CHECK(doc->arranged_on_open() == 0);
    CHECK(doc->model() == m);
}

TEST_CASE("a half-arranged document keeps what it has and is given the rest") {
    const std::string path = kGeomScratch.file("half.nlm");
    model::Model m = one_node_model();
    m.node_models[0].modules[1].x = -500.0;
    m.node_models[0].modules[1].y = 500.0;
    m.node_models[0].modules[1].has_position = true;
    REQUIRE(model::write_file(m, path).has_value());
    auto doc = ui::Document::open(path);
    REQUIRE(doc.has_value());
    // The two that had none, and not the one that had: a position is optional per MODULE.
    CHECK(doc->arranged_on_open() == 2);
    CHECK(doc->model().node_models[0].modules[1].x == -500.0);
    CHECK(doc->model().node_models[0].modules[1].y == 500.0);
    for (const model::Module& mod : doc->model().node_models[0].modules) CHECK(mod.has_position);
}

TEST_CASE("opening a document whose states are unplaced gives them the layering") {
    const std::string path = kGeomScratch.file("unplaced_fsm.nlm");
    process::FsmDef def = ui::test::sample_fsm();
    REQUIRE(def.states.size() == 3);
    {
        model::Model m = one_node_model();
        m.process_models.front().state_table = ui::encode_fsm(def);
        // Written the way a build before stored geometry would have: the table re-labelled
        // version 2, with no position on any state.
        model::Value& table = m.process_models.front().state_table;
        for (model::NamedValue& nv : table.fields) {
            if (nv.name == "fsm_version") nv.value = model::Value::integer(2);
            if (nv.name != "states") continue;
            for (model::Value& it : nv.value.items) {
                std::erase_if(it.fields, [](const model::NamedValue& f) {
                    return f.name == "x" || f.name == "y" || f.name == "has_position";
                });
            }
        }
        REQUIRE(model::write_file(m, path).has_value());
    }
    auto doc = ui::Document::open(path);
    REQUIRE(doc.has_value());
    // Three modules and three states.
    CHECK(doc->arranged_on_open() == 6);
    const auto back = ui::decode_fsm(doc->model().process_models.front());
    REQUIRE(back.has_value());
    const std::vector<ui::Point> want = ui::computed_state_positions(*back);
    REQUIRE(want.size() == back->states.size());
    for (std::size_t i = 0; i < want.size(); ++i) {
        CHECK(back->states[i].has_position);
        CHECK(back->states[i].x == want[i].x);
        CHECK(back->states[i].y == want[i].y);
    }
    // Everything else about the machine came through the decode-and-re-encode untouched.
    CHECK(back->initial == def.initial);
    CHECK(back->transitions.size() == def.transitions.size());
    CHECK(back->states[0].name == def.states[0].name);
    // Opening is not an edit.
    CHECK_FALSE(doc->modified());
    CHECK_FALSE(doc->can_undo());
    // And saving it and opening it again arranges nothing, because there is nothing left to
    // arrange: the second open is the fixed point of the first.
    REQUIRE(doc->save().has_value());
    auto again = ui::Document::open(path);
    REQUIRE(again.has_value());
    CHECK(again->arranged_on_open() == 0);
    CHECK(again->model() == doc->model());
}

TEST_CASE("a state table this build cannot read is not rewritten on the way in") {
    const std::string path = kGeomScratch.file("future_fsm.nlm");
    {
        model::Model m = one_node_model();
        model::Value table = ui::encode_fsm(ui::test::sample_fsm());
        for (model::NamedValue& nv : table.fields) {
            if (nv.name == "fsm_version") {
                nv.value = model::Value::integer(ui::kFsmEncodingVersion + 1);
            }
        }
        m.process_models.front().state_table = table;
        REQUIRE(model::write_file(m, path).has_value());
    }
    auto doc = ui::Document::open(path);
    REQUIRE(doc.has_value());
    // The modules were placed; the machine was left exactly as it was found, for the editor to
    // complain about. Re-encoding a table this build did not understand would destroy it.
    CHECK(doc->arranged_on_open() == 3);
    CHECK_FALSE(ui::decode_fsm(doc->model().process_models.front()).has_value());
}

TEST_CASE("a process model with no machine at all keeps its empty state table") {
    const std::string path = kGeomScratch.file("no_fsm.nlm");
    {
        model::Model m = one_node_model();  // its process model's state table is an empty value
        REQUIRE(model::write_file(m, path).has_value());
    }
    auto doc = ui::Document::open(path);
    REQUIRE(doc.has_value());
    CHECK(doc->arranged_on_open() == 3);  // the modules only
    CHECK(doc->model().process_models.front().state_table ==
          one_node_model().process_models.front().state_table);
}
