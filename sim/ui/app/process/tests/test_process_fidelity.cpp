// What the user sees against what the document holds, and what an edit MEANS against what the
// user did. Written by a reviewer who did not write the editor, so every case here is a thing
// that was wrong rather than a thing that was built.
#include <QElapsedTimer>
#include <catch2/catch_test_macros.hpp>
#include <memory>
#include <string>
#include <vector>

#include "netlab/ui/fsm_commands.hpp"
#include "process_fixture.hpp"

namespace netlab::ui::proc::test {
namespace {

// Two transitions out of one state that are IDENTICAL in every field the format carries: same
// `from`, same `to`, same condition, same executive, no name. Nothing in `FsmDef` forbids it and
// a user draws it with two drags of the same arrow, so an editor that identifies a transition by
// its contents has to survive it.
process::FsmDef twins() {
    process::FsmDef def;
    def.model = "twin_proc";
    def.initial = "a";
    def.states = {
        process::StateDef{"a", false, "", "", ""},
        process::StateDef{"b", false, "", "", ""},
    };
    def.transitions = {
        process::TransitionDef{"a", "b", "ready", "", ""},
        process::TransitionDef{"a", "b", "ready", "", ""},
        process::TransitionDef{"b", "a", "done", "", ""},
    };
    return def;
}

model::Model twin_document() {
    model::Model m;
    m.name = "twin_sample";
    model::ProcessModel pm;
    pm.name = "twin_proc";
    pm.state_table = ui::encode_fsm(twins());
    m.process_models = {pm};
    return m;
}

// A document with one process model whose state table is exactly this machine.
model::Model document_of(const process::FsmDef& def, const char* pm_name = "src_proc") {
    model::Model m;
    m.name = "fidelity_sample";
    model::ProcessModel pm;
    pm.name = pm_name;
    pm.state_table = ui::encode_fsm(def);
    m.process_models = {pm};
    return m;
}

std::vector<std::string> conditions(const process::FsmDef& def) {
    std::vector<std::string> out;
    for (const process::TransitionDef& t : def.transitions) out.push_back(t.condition);
    return out;
}

}  // namespace

TEST_CASE("editing the selected transition keeps it selected") {
    Fixture f;
    f.diagram()->select_transition(1);
    REQUIRE(f.editor()->transition_panel()->isVisible());

    SECTION("a new condition") {
        type_code(f.editor()->condition_field(), QStringLiteral("queue_empty"));
        REQUIRE(f.stored().transitions[1].condition == "queue_empty");
        const DiagramSelection sel = f.diagram()->selection();
        REQUIRE(sel.kind == DiagramSelection::Kind::Transition);
        CHECK(sel.transition == 1);
        CHECK(f.editor()->transition_panel()->isVisible());
        CHECK(f.editor()->condition_field()->toPlainText() == QStringLiteral("queue_empty"));
    }
    SECTION("a new executive") {
        type_code(f.editor()->executive_field(), QStringLiteral("note_it();"));
        REQUIRE(f.stored().transitions[1].executive == "note_it();");
        const DiagramSelection sel = f.diagram()->selection();
        REQUIRE(sel.kind == DiagramSelection::Kind::Transition);
        CHECK(sel.transition == 1);
        CHECK(f.editor()->transition_panel()->isVisible());
    }
    SECTION("and the order list still numbers it") {
        type_code(f.editor()->condition_field(), QStringLiteral("queue_empty"));
        REQUIRE(f.editor()->order_list()->count() == 2);  // one ordered, one fallback
        CHECK(f.editor()->order_list()->currentRow() == 0);
    }
    SECTION("an undo of it either keeps the same transition or lets go, never a different one") {
        type_code(f.editor()->condition_field(), QStringLiteral("queue_empty"));
        REQUIRE(f.host().undo());
        // Whatever it does, the panel and the document agree about what it is showing. Rule (3)
        // of ui-process.md section 5 - letting go - is the acceptable other answer, because an
        // `Edited` notification does not say what changed.
        const DiagramSelection sel = f.diagram()->selection();
        if (sel.kind == DiagramSelection::Kind::Transition) {
            CHECK(f.editor()->condition_field()->toPlainText().toStdString() ==
                  f.stored().transitions[sel.transition].condition);
            CHECK(f.editor()->executive_field()->toPlainText().toStdString() ==
                  f.stored().transitions[sel.transition].executive);
        } else {
            CHECK(sel.empty());
            CHECK_FALSE(f.editor()->transition_panel()->isVisible());
        }
    }
}

TEST_CASE("one of two identical transitions is edited twice, and it is the same one twice") {
    Fixture f(twin_document());
    REQUIRE(f.editor()->process_model() == "twin_proc");
    REQUIRE(f.editor()->banner().isEmpty());
    f.diagram()->select_transition(0);
    REQUIRE(f.editor()->condition_field()->toPlainText() == QStringLiteral("ready"));

    // The first edit names transition 0.
    type_code(f.editor()->condition_field(), QStringLiteral("first"));
    REQUIRE(conditions(f.stored("twin_proc")) ==
            std::vector<std::string>{"first", "ready", "done"});

    // The panel must still be loaded for transition 0: that is the arrow the user is looking at,
    // and its twin is a different arrow that they have not touched.
    const DiagramSelection sel = f.diagram()->selection();
    REQUIRE(sel.kind == DiagramSelection::Kind::Transition);
    CHECK(sel.transition == 0);
    CHECK(f.editor()->condition_field()->toPlainText() == QStringLiteral("first"));

    // The second edit is the same gesture on the same arrow, so it must land on the same one.
    type_code(f.editor()->condition_field(), QStringLiteral("second"));
    CHECK(conditions(f.stored("twin_proc")) ==
          std::vector<std::string>{"second", "ready", "done"});
}

// A state whose name is the EMPTY STRING. `ui::check_name` refuses to make one, so this can only
// come from another tool - which is exactly the kind of table the editor has to show. The panel
// opens for it, because the diagram draws it and a click selects it; what must not happen is that
// the panel shows an edit the document did not take, and says nothing about it.
TEST_CASE("a state whose name is empty is still a state the panel edits") {
    process::FsmDef def;
    def.states = {process::StateDef{"", false, "was_enter", "was_exit", ""},
                  process::StateDef{"b", false, "", "", ""}};
    def.transitions = {process::TransitionDef{"", "b", "", "", ""},
                       process::TransitionDef{"b", "", "", "", ""}};
    Fixture f(document_of(def));
    REQUIRE(f.editor()->banner().isEmpty());
    REQUIRE(f.diagram()->layout().states.size() == 2);
    click(f.sheet(), f.pixel_of(""));
    REQUIRE(f.diagram()->selection().kind == DiagramSelection::Kind::State);
    REQUIRE(f.editor()->state_panel()->isVisible());
    REQUIRE(f.editor()->enter_field()->toPlainText() == QStringLiteral("was_enter"));

    SECTION("its enter executive can be typed, and the document takes it") {
        type_code(f.editor()->enter_field(), QStringLiteral("typed();"));
        CHECK(f.stored().states[0].enter_exec == "typed();");
        // Whatever the answer, the widget shows what the document holds and nothing else.
        CHECK(f.editor()->enter_field()->toPlainText().toStdString() ==
              f.stored().states[0].enter_exec);
    }
    SECTION("its exit executive too") {
        type_code(f.editor()->exit_field(), QStringLiteral("gone();"));
        CHECK(f.stored().states[0].exit_exec == "gone();");
        CHECK(f.editor()->exit_field()->toPlainText().toStdString() ==
              f.stored().states[0].exit_exec);
    }
    SECTION("and it can be given a name, which is the way out of such a table") {
        type_into(f.editor()->name_field(), QStringLiteral("named"));
        CHECK(f.stored().states[0].name == "named");
        CHECK(f.editor()->name_field()->text().toStdString() == f.stored().states[0].name);
        // The rename follows into the transitions that named it, as `RenameState` promises.
        CHECK(f.stored().transitions[0].from == "named");
        CHECK(f.stored().transitions[1].to == "named");
    }
}

// The order list builds a `QListWidget` row per transition out of the selected transition's
// source state. The warning list is capped at 200 for exactly this reason (ui-process.md 4.2);
// this one was not, and a table another tool wrote can hold thousands of transitions out of one
// state. What must hold whatever the cap is: the selected transition is in the list, and every row
// carries its TRUE position in the engine's order.
TEST_CASE("a state with thousands of transitions out of it still opens a readable order list") {
    process::FsmDef def;
    def.states = {process::StateDef{"a", false, "", "", ""},
                  process::StateDef{"b", false, "", "", ""}};
    for (std::size_t i = 0; i < 8000; ++i) {
        def.transitions.push_back(
            process::TransitionDef{"a", "b", "c" + std::to_string(i), "", ""});
    }
    def.transitions.push_back(process::TransitionDef{"b", "a", "", "", ""});
    Fixture f(document_of(def));
    REQUIRE(f.editor()->banner().isEmpty());

    f.diagram()->select_transition(4000);
    QListWidget* list = f.editor()->order_list();
    // Capped the way the warning list is, plus at most one row at each end saying how many are
    // not shown.
    CHECK(list->count() <= 202);
    // And the selected transition is one of the rows that IS shown, numbered 4001 of 8000 -
    // a window that left out the row the panel is about would be a list with no purpose.
    REQUIRE(list->currentItem() != nullptr);
    CHECK(list->currentItem()->text().startsWith(QStringLiteral("4001.")));
    CHECK(list->currentItem()->text().contains(QStringLiteral("c4000")));
    CHECK(f.editor()->condition_field()->toPlainText() == QStringLiteral("c4000"));

    // A row that stands for the transitions NOT shown must not select transition 0, which is
    // what an unset `Qt::UserRole` reads as.
    for (int i = 0; i < list->count(); ++i) {
        if (list->item(i)->data(Qt::UserRole).isValid()) continue;
        click_at_row(list, i);
        const DiagramSelection sel = f.diagram()->selection();
        REQUIRE(sel.kind == DiagramSelection::Kind::Transition);
        CHECK(sel.transition == 4000);
    }

    // Laying out the panel is what costs, so it is timed with the events drained.
    QElapsedTimer clock;
    clock.start();
    QApplication::processEvents();
    const qint64 ms = clock.elapsed();
    WARN("[fidelity] laying out the order list of an 8000-transition state: " << ms << " ms");
    CHECK(ms < 1000);
}

// `ui::DeleteState` refuses to delete the state the machine starts in, with `EditError::InUse`,
// whose generic words are "something else still refers to it". Nothing else refers to it: it is
// where the machine STARTS, and the user cannot act on the generic message - the thing to do is
// name another initial state first. The status line is the only read-out this editor has, so it
// has to say the reason it knows.
TEST_CASE("refusing to delete the state the machine starts in says why") {
    Fixture f;
    REQUIRE(f.diagram()->layout().initial == "init");
    click(f.sheet(), f.pixel_of("init"));
    REQUIRE(f.diagram()->selection().state == "init");
    press_key(f.sheet(), Qt::Key_Delete);

    CHECK(f.stored().states.size() == 3);  // nothing was deleted
    const QString said = f.editor()->status();
    INFO("status line: " << said.toStdString());
    CHECK(said.contains(QStringLiteral("not done")));  // the prefix every refusal carries
    CHECK(said.contains(QStringLiteral("starts")));
    CHECK(said.contains(QStringLiteral("Start here")));  // and what to do about it
    CHECK_FALSE(said.contains(QStringLiteral("refers to it")));

    SECTION("and once another state starts the machine, it goes") {
        click(f.sheet(), f.pixel_of("idle"));
        click_button(f.editor()->initial_button());
        REQUIRE(f.stored().initial == "idle");
        click(f.sheet(), f.pixel_of("init"));
        press_key(f.sheet(), Qt::Key_Delete);
        CHECK(f.stored().states.size() == 2);
    }
}

}  // namespace netlab::ui::proc::test
