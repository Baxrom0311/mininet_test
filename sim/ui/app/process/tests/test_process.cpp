// What the process editor draws, and what each of its edits does to the document.
//
// Every edit here goes through a widget a user could have used, and every assertion is about the
// DOCUMENT - decoded afresh out of `model::ProcessModel::state_table` - rather than about what
// the diagram is showing. A view that agrees with itself proves nothing.
#include <QAction>

#include "process_fixture.hpp"

using namespace netlab;
using namespace netlab::ui::proc::test;
using netlab::ui::proc::DiagramSelection;

namespace {

std::size_t undo_all(frame::FrameHost& host) {
    std::size_t steps = 0;
    while (host.document().can_undo()) {
        REQUIRE(host.undo());
        ++steps;
        REQUIRE(steps < 100);
    }
    return steps;
}

std::vector<std::string> conditions_out_of(const process::FsmDef& def, const char* state) {
    std::vector<std::string> out;
    for (const std::size_t i : ui::transitions_in_order(def, state)) {
        out.push_back(def.transitions[i].condition);
    }
    return out;
}

}  // namespace

TEST_CASE("the editor opens on a process model and draws its machine") {
    Fixture f;
    CHECK(f.editor()->tab_title() == QStringLiteral("Process model"));
    CHECK(f.editor()->menu_title() == QStringLiteral("Process"));
    CHECK(f.editor()->process_model() == "src_proc");
    CHECK(f.editor()->banner().isEmpty());
    // Both process models are offered, by name, in the document's own order.
    REQUIRE(f.editor()->chooser()->count() == 2);
    CHECK(f.editor()->chooser()->itemText(0) == QStringLiteral("src_proc"));
    CHECK(f.editor()->chooser()->itemText(1) == QStringLiteral("sink_proc"));

    const ui::FsmLayout& l = f.diagram()->layout();
    REQUIRE(l.states.size() == 3);
    REQUIRE(l.transitions.size() == 4);
    // Forced and unforced are carried through to the thing that draws them, and the initial
    // state is marked.
    CHECK(l.state("init")->forced);
    CHECK_FALSE(l.state("idle")->forced);
    CHECK(l.state("init")->initial);
    CHECK(l.initial == "init");
}

TEST_CASE("an empty state table is a blank sheet, not a complaint") {
    Fixture f;
    f.editor()->set_process_model("sink_proc");
    CHECK(f.editor()->banner().isEmpty());
    CHECK(f.diagram()->layout().states.empty());
    CHECK(f.diagram()->warnings().empty());
    // And it is ready to be drawn on.
    REQUIRE(f.editor()->action(QStringLiteral("process.new_state"))->isEnabled());
    f.editor()->action(QStringLiteral("process.new_state"))->trigger();
    const process::FsmDef def = f.stored("sink_proc");
    REQUIRE(def.states.size() == 1);
    CHECK(def.states.front().name == "st_1");
    // The first state is where the machine starts, even with `initial` left empty.
    CHECK(def.initial.empty());
    CHECK(f.diagram()->layout().state("st_1")->initial);
}

TEST_CASE("a state is added, named, made forced and deleted, and every step is one undo entry") {
    Fixture f;
    const model::Model before = f.model();

    f.editor()->action(QStringLiteral("process.new_state"))->trigger();
    CHECK(f.stored().states.size() == 4);
    CHECK(f.stored().states.back().name == "st_1");
    CHECK_FALSE(f.stored().states.back().forced);  // a new state blocks
    CHECK(f.diagram()->selection().state == "st_1");

    SECTION("renaming it rewrites the transitions that named it") {
        // Give it a transition first, so that the rename has something to follow into.
        connect_drag(f.sheet(), f.pixel_of("st_1"), f.pixel_of("idle"));
        REQUIRE(f.stored().transitions.size() == 5);
        f.diagram()->select_state("st_1");
        type_into(f.editor()->name_field(), QStringLiteral("waiting"));
        const process::FsmDef def = f.stored();
        REQUIRE(def.states.back().name == "waiting");
        CHECK(def.transitions.back().from == "waiting");
        CHECK(f.diagram()->selection().state == "waiting");
    }
    SECTION("a name that is taken is not an edit, and the field is put back") {
        f.diagram()->select_state("st_1");
        type_into(f.editor()->name_field(), QStringLiteral("idle"));
        CHECK(f.stored().states.back().name == "st_1");
        CHECK(f.editor()->name_field()->text() == QStringLiteral("st_1"));
        CHECK(f.editor()->status().contains(QStringLiteral("not done")));
    }
    SECTION("an empty name is not an edit either") {
        f.diagram()->select_state("st_1");
        type_into(f.editor()->name_field(), QString());
        CHECK(f.stored().states.back().name == "st_1");
        CHECK(f.editor()->name_field()->text() == QStringLiteral("st_1"));
    }
    SECTION("typing the name it already has submits nothing at all") {
        f.diagram()->select_state("st_1");
        const bool could_undo = f.document().can_undo();
        const std::string text = f.document().undo_text();
        type_into(f.editor()->name_field(), QStringLiteral("st_1"));
        CHECK(f.document().can_undo() == could_undo);
        CHECK(f.document().undo_text() == text);  // the history did not move
    }
    SECTION("the forced check box is one command and one undo entry") {
        f.diagram()->select_state("st_1");
        REQUIRE_FALSE(f.editor()->forced_box()->isChecked());
        click_button(f.editor()->forced_box());
        CHECK(f.stored().states.back().forced);
        CHECK(f.document().undo_text().find("forced") != std::string::npos);
        REQUIRE(f.host().undo());
        CHECK_FALSE(f.stored().states.back().forced);
        CHECK_FALSE(f.editor()->forced_box()->isChecked());  // the view follows the document
    }
    SECTION("deleting it with the Delete key takes it away") {
        f.diagram()->select_state("st_1");
        press_key(f.sheet(), Qt::Key_Delete);
        CHECK(f.stored().states.size() == 3);
        CHECK(f.diagram()->selection().empty());
    }

    // Whatever the section did, the whole of it undoes back to the document we started with.
    undo_all(f.host());
    CHECK(f.model() == before);
}

TEST_CASE("the state the machine starts in cannot be deleted while others remain") {
    Fixture f;
    f.diagram()->select_state("init");
    press_key(f.sheet(), Qt::Key_Delete);
    CHECK(f.stored().states.size() == 3);
    // `DeleteState` answers `InUse`, and the status line says so rather than a dialog.
    CHECK(f.editor()->status().contains(QStringLiteral("not done")));
    CHECK_FALSE(f.document().can_undo());
}

TEST_CASE("the initial state is set from the panel, and the button says which one it is") {
    Fixture f;
    f.diagram()->select_state("init");
    CHECK_FALSE(f.editor()->initial_button()->isEnabled());  // it already starts here
    CHECK(f.editor()->initial_button()->text().contains(QStringLiteral("starts here")));

    f.diagram()->select_state("idle");
    REQUIRE(f.editor()->initial_button()->isEnabled());
    click_button(f.editor()->initial_button());
    CHECK(f.stored().initial == "idle");
    CHECK(f.diagram()->layout().state("idle")->initial);
    CHECK_FALSE(f.diagram()->layout().state("init")->initial);
    CHECK_FALSE(f.editor()->initial_button()->isEnabled());
}

TEST_CASE("a state's enter and exit executives are text, and the document holds exactly it") {
    Fixture f;
    f.diagram()->select_state("idle");
    CHECK(f.editor()->enter_field()->toPlainText() == QStringLiteral("enter_idle"));
    CHECK(f.editor()->exit_field()->toPlainText() == QStringLiteral("exit_idle"));

    SECTION("something that is not a C++ identifier, over two lines") {
        type_code(f.editor()->enter_field(), QStringLiteral("op_pk_get(0);\nif (n > 0) --n;"));
        CHECK(f.stored().states[1].enter_exec == "op_pk_get(0);\nif (n > 0) --n;");
        CHECK(f.stored().states[1].exit_exec == "exit_idle");  // untouched
        REQUIRE(f.host().undo());
        CHECK(f.stored().states[1].enter_exec == "enter_idle");
        CHECK(f.editor()->enter_field()->toPlainText() == QStringLiteral("enter_idle"));
    }
    SECTION("emptying it is an edit; setting it to what it holds is not") {
        type_code(f.editor()->enter_field(), QString());
        CHECK(f.stored().states[1].enter_exec.empty());
        const std::string text = f.document().undo_text();
        type_code(f.editor()->enter_field(), QString());
        CHECK(f.document().undo_text() == text);  // the history did not move
    }
    SECTION("losing the focus commits it, which is how a user leaves a field") {
        f.editor()->enter_field()->setFocus();
        f.editor()->enter_field()->setPlainText(QStringLiteral("typed_but_not_committed"));
        f.editor()->name_field()->setFocus();
        QApplication::processEvents();
        CHECK(f.stored().states[1].enter_exec == "typed_but_not_committed");
    }
}

TEST_CASE("a transition is drawn by shift-dragging from one state to another") {
    Fixture f;
    const std::size_t before = f.stored().transitions.size();
    connect_drag(f.sheet(), f.pixel_of("send"), f.pixel_of("init"));
    const process::FsmDef def = f.stored();
    REQUIRE(def.transitions.size() == before + 1);
    const process::TransitionDef& added = def.transitions.back();
    CHECK(added.from == "send");
    CHECK(added.to == "init");
    // A new transition is UNCONDITIONAL and APPENDED, so it is tried last out of its state and
    // cannot change what an existing transition does.
    CHECK(added.condition.empty());
    CHECK(conditions_out_of(def, "send") == std::vector<std::string>{"", ""});
    CHECK(f.diagram()->selection().kind == DiagramSelection::Kind::Transition);
    CHECK(f.diagram()->selection().transition == before);
    CHECK(f.editor()->status().contains(QStringLiteral("no condition")));

    SECTION("and the second one out of that state is dead, which the editor says") {
        CHECK(f.diagram()->layout().transitions.back().unreachable);
        CHECK(any_row_contains(f.editor()->warning_list(), "never evaluated"));
        CHECK(f.editor()->condition_field()->isVisible());
        CHECK(f.editor()->order_list()->count() == 2);
        CHECK(any_row_contains(f.editor()->order_list(), "[dead]"));
    }
    SECTION("undo takes it back and the model compares equal") {
        const model::Model after = f.model();
        REQUIRE(f.host().undo());
        CHECK(f.stored().transitions.size() == before);
        REQUIRE(f.host().redo());
        CHECK(f.model() == after);
    }
}

TEST_CASE("a self-transition is a drag that ends where it started, which is not a click") {
    Fixture f;
    const QPoint at = f.pixel_of("send");
    const std::size_t before = f.stored().transitions.size();
    // Out and back: the gesture moves far enough to be a drag, and ends on the same state.
    press(f.sheet(), at, Qt::ShiftModifier);
    move_to(f.sheet(), at + QPoint(60, 0));
    move_to(f.sheet(), at);
    release(f.sheet(), at);
    REQUIRE(f.stored().transitions.size() == before + 1);
    CHECK(f.stored().transitions.back().from == "send");
    CHECK(f.stored().transitions.back().to == "send");
    CHECK(f.diagram()->layout().transitions.back().self_loop);
}

TEST_CASE("a transition's condition and executive are edited as text") {
    Fixture f;
    f.diagram()->select_transition(1);
    CHECK(f.editor()->condition_field()->toPlainText() == QStringLiteral("packet_ready"));
    CHECK(f.editor()->executive_field()->toPlainText() == QStringLiteral("count_it"));

    SECTION("a condition") {
        type_code(f.editor()->condition_field(), QStringLiteral("queue_empty && !busy"));
        CHECK(f.stored().transitions[1].condition == "queue_empty && !busy");
        CHECK(f.stored().transitions[1].executive == "count_it");
    }
    SECTION("emptying a condition makes it the one that always holds, and says so") {
        type_code(f.editor()->condition_field(), QString());
        CHECK(f.stored().transitions[1].condition.empty());
        CHECK(f.diagram()->layout().transitions[1].role == ui::FsmRole::Always);
        // Still the selected transition, and still the panel's: the re-selection that used to
        // be here was working around defect 1 of sim/docs/ui-process.md section 12.
        CHECK(f.diagram()->selection().transition == 1);
        CHECK(f.editor()->condition_field()->isVisible());
    }
    SECTION("typing 'default' where the state already has one is refused") {
        type_code(f.editor()->condition_field(), QStringLiteral("default"));
        CHECK(f.stored().transitions[1].condition == "packet_ready");
        CHECK(f.editor()->status().contains(QStringLiteral("not done")));
        // The widget always shows what the document holds.
        CHECK(f.editor()->condition_field()->toPlainText() == QStringLiteral("packet_ready"));
    }
    SECTION("an executive over several lines") {
        type_code(f.editor()->executive_field(), QStringLiteral("a();\nb();"));
        CHECK(f.stored().transitions[1].executive == "a();\nb();");
    }
}

TEST_CASE("the order of a state's transitions is shown, numbered, and movable") {
    Fixture f;
    // Two more conditions out of `idle`, so that there is an order to argue about.
    f.diagram()->select_state("idle");
    connect_drag(f.sheet(), f.pixel_of("idle"), f.pixel_of("init"));
    f.diagram()->select_transition(f.stored().transitions.size() - 1);
    type_code(f.editor()->condition_field(), QStringLiteral("timed_out"));
    REQUIRE(conditions_out_of(f.stored(), "idle") ==
            std::vector<std::string>{"packet_ready", "timed_out"});

    // The list shows the evaluation order, numbered, with the fallback apart from it.
    f.diagram()->select_transition(1);
    const std::vector<std::string> list = rows(f.editor()->order_list());
    REQUIRE(list.size() == 3);
    CHECK(list[0].starts_with("1."));
    CHECK(list[0].find("packet_ready") != std::string::npos);
    CHECK(list[1].starts_with("2."));
    CHECK(list[1].find("timed_out") != std::string::npos);
    CHECK(list[2].starts_with("D."));
    CHECK(list[2].find("no position") != std::string::npos);

    SECTION("the first cannot be moved earlier, and the last not later") {
        CHECK_FALSE(f.editor()->earlier_button()->isEnabled());
        REQUIRE(f.editor()->later_button()->isEnabled());
    }
    SECTION("moving one later swaps the program, and the selection follows it") {
        click_button(f.editor()->later_button());
        CHECK(conditions_out_of(f.stored(), "idle") ==
              std::vector<std::string>{"timed_out", "packet_ready"});
        // The selection is still the SAME transition, at whatever index it now has.
        const DiagramSelection sel = f.diagram()->selection();
        REQUIRE(sel.kind == DiagramSelection::Kind::Transition);
        CHECK(f.stored().transitions[sel.transition].condition == "packet_ready");
        CHECK(f.editor()->order_list()->currentRow() == 1);
        // And back.
        click_button(f.editor()->earlier_button());
        CHECK(conditions_out_of(f.stored(), "idle") ==
              std::vector<std::string>{"packet_ready", "timed_out"});
    }
    SECTION("the fallback has no position, so neither button is offered for it") {
        f.diagram()->select_transition(2);  // the `default` out of idle
        CHECK_FALSE(f.editor()->earlier_button()->isEnabled());
        CHECK_FALSE(f.editor()->later_button()->isEnabled());
        CHECK_FALSE(f.editor()->status().contains(QStringLiteral("not done")));
    }
    SECTION("clicking a row of the list selects that transition") {
        f.editor()->order_list()->setCurrentRow(1);
        click_at_row(f.editor()->order_list(), 1);
        const DiagramSelection sel = f.diagram()->selection();
        REQUIRE(sel.kind == DiagramSelection::Kind::Transition);
        CHECK(f.stored().transitions[sel.transition].condition == "timed_out");
    }
}

TEST_CASE("the selection reaches the frame, and a transition is not something it can name") {
    Fixture f;
    // Counted by connecting to the signal rather than with QSignalSpy: that class is in Qt Test,
    // and this product's one Qt dependency is Qt 6 WIDGETS (sim/CONTRACT.md).
    int reported = 0;
    QObject::connect(f.editor(), &frame::Editor::selection_changed, f.editor(),
                     [&reported](const frame::Selection&) { ++reported; });
    click(f.sheet(), f.pixel_of("idle"));
    REQUIRE(reported >= 1);
    CHECK(f.editor()->selection().kind == frame::Selection::Kind::State);
    CHECK(f.editor()->selection().object == "idle");
    CHECK(f.editor()->selection().container == "src_proc");

    // A transition has no `Selection::Kind`, so selecting one reports nothing rather than
    // reporting something it is not.
    click(f.sheet(), f.pixel_on(1));
    REQUIRE(f.diagram()->selection().kind == DiagramSelection::Kind::Transition);
    CHECK(f.editor()->selection().kind == frame::Selection::Kind::None);
}

TEST_CASE("a state table this build cannot read opens as the path of the field it refused") {
    SECTION("a field of the wrong kind") {
        model::Model m = sample_document();
        // `states` must be a list; a document another tool wrote badly can say otherwise.
        model::Value table = ui::encode_fsm(machine());
        for (model::NamedValue& nv : table.fields) {
            if (nv.name == "states") nv.value = model::Value::integer(7);
        }
        m.process_models.front().state_table = table;
        Fixture f(std::move(m));
        CHECK(f.diagram()->layout().states.empty());
        CHECK(f.editor()->banner().contains(QStringLiteral("states")));
        CHECK(f.editor()->banner().contains(QStringLiteral("cannot be read")));
        // Nothing can be edited into a machine nobody could read.
        CHECK_FALSE(f.editor()->action(QStringLiteral("process.new_state"))->isEnabled());
        // And the other process model is still reachable.
        f.editor()->set_process_model("sink_proc");
        CHECK(f.editor()->banner().isEmpty());
    }
    SECTION("a deeper path, with an index in it") {
        model::Model m = sample_document();
        model::Value table = ui::encode_fsm(machine());
        for (model::NamedValue& nv : table.fields) {
            if (nv.name != "states") continue;
            for (model::NamedValue& field : nv.value.items[1].fields) {
                if (field.name == "forced") field.value = model::Value::string("yes");
            }
        }
        m.process_models.front().state_table = table;
        Fixture f(std::move(m));
        CHECK(f.editor()->banner().contains(QStringLiteral("states[1].forced")));
    }
    SECTION("a version this build does not read, refused by name") {
        model::Model m = sample_document();
        model::Value table = ui::encode_fsm(machine());
        for (model::NamedValue& nv : table.fields) {
            // 4, not 3: version 3 became a version this build DOES read when a state learnt
            // to carry where it is drawn, as 2 did when the table learnt to carry the user's
            // code. The number has to stay one ahead of what this build writes.
            if (nv.name == "fsm_version") nv.value = model::Value::integer(4);
        }
        m.process_models.front().state_table = table;
        Fixture f(std::move(m));
        CHECK(f.editor()->banner().contains(QStringLiteral("fsm_version")));
        CHECK(f.editor()->banner().contains(QStringLiteral("versions 1 to 3")));
        CHECK(f.editor()->banner().contains(QStringLiteral("says 4")));
        CHECK(f.diagram()->layout().states.empty());
    }
}

TEST_CASE("the warning list is what the engine will refuse or do, and it is clickable") {
    model::Model m = sample_document();
    process::FsmDef def = machine();
    def.initial = "nowhere";
    def.transitions.push_back(process::TransitionDef{"idle", "ghost", "c", "", ""});
    m.process_models.front().state_table = ui::encode_fsm(def);
    Fixture f(std::move(m));

    REQUIRE(f.editor()->warning_list()->count() >= 2);
    CHECK(any_row_contains(f.editor()->warning_list(), "not a state of it"));
    CHECK(any_row_contains(f.editor()->warning_list(), "not in this machine"));
    // Nothing is marked as the initial state, because nothing is.
    for (const ui::FsmStateItem& s : f.diagram()->layout().states) CHECK_FALSE(s.initial);
    // Clicking the row about the transition selects it, so the user lands on the problem.
    for (int i = 0; i < f.editor()->warning_list()->count(); ++i) {
        if (!f.editor()->warning_list()->item(i)->text().contains(
                QStringLiteral("not in this machine"))) {
            continue;
        }
        click_at_row(f.editor()->warning_list(), i);
        CHECK(f.diagram()->selection().kind == DiagramSelection::Kind::Transition);
        CHECK(f.stored().transitions[f.diagram()->selection().transition].to == "ghost");
    }
}

TEST_CASE("the chooser moves between process models and the selection does not travel") {
    Fixture f;
    click(f.sheet(), f.pixel_of("idle"));
    REQUIRE(f.diagram()->selection().kind == DiagramSelection::Kind::State);
    f.editor()->chooser()->setCurrentIndex(1);
    CHECK(f.editor()->process_model() == "sink_proc");
    CHECK(f.diagram()->selection().empty());
    CHECK(f.editor()->selection().kind == frame::Selection::Kind::None);
}
