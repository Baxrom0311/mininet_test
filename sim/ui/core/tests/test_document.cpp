// The document: the undo stack, the modified flag, and continuous validation.
#include <catch2/catch_test_macros.hpp>

#include <memory>

#include "netlab/ui/commands.hpp"
#include "netlab/ui/document.hpp"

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
