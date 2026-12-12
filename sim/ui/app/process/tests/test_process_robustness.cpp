// A machine this editor did not write, a document that is replaced under it, and the sizes
// nothing in the format bounds.
//
// The premise is the frame's: a document is allowed to be invalid while it is being built, and a
// state table may have been written by another tool or by a later version of the encoding. So
// every shape below must open as something a user can read and get out of - never as a crash, an
// empty machine pretending to be fine, or a hang. Each case is timed, so that a hang shows up as
// a failed bound rather than as a test that never ends.
#include <QAction>
#include <QElapsedTimer>
#include <QListWidget>
#include <unistd.h>

#include <cstdio>
#include <filesystem>
#include <memory>
#include <system_error>

#include "netlab/ui/fsm_commands.hpp"
#include "process_fixture.hpp"

using namespace netlab;
using namespace netlab::ui::proc::test;
using netlab::ui::proc::DiagramSelection;
using netlab::ui::proc::ProcessEditor;

namespace {

// A host of the test's own, for the states no command can produce: a process model that vanishes,
// a document swapped wholesale. The frame's own `FrameHost` cannot be put into those states
// through its command set, which is the point of having this.
class StubHost final : public frame::DocumentHost {
public:
    explicit StubHost(model::Model m) : doc_(std::move(m)) {}
    const model::Model& model() const override { return doc_.model(); }
    const ui::Validity& validity() const override { return doc_.validity(); }
    ui::EditError submit(ui::CommandPtr c) override { return doc_.run(std::move(c)); }
    ui::Document& document() { return doc_; }
    void replace(model::Model m) { doc_ = ui::Document{std::move(m)}; }

private:
    ui::Document doc_;
};

// A machine of `states` states, each with `fanout` transitions out of it, as a table some other
// tool might have produced.
process::FsmDef big_machine(std::size_t states, std::size_t fanout) {
    process::FsmDef def;
    def.model = "big";
    for (std::size_t i = 0; i < states; ++i) {
        def.states.push_back(process::StateDef{"st_" + std::to_string(i), i % 4 == 0, "", "", ""});
    }
    for (std::size_t i = 0; i < states; ++i) {
        for (std::size_t k = 1; k <= fanout; ++k) {
            def.transitions.push_back(
                process::TransitionDef{"st_" + std::to_string(i),
                                       "st_" + std::to_string((i + k) % states),
                                       "c" + std::to_string(k), "", ""});
        }
    }
    return def;
}

model::Model with_table(model::Value table) {
    model::Model m = sample_document();
    m.process_models.front().state_table = std::move(table);
    return m;
}

}  // namespace

TEST_CASE("a machine far larger than anyone would draw by hand opens, and stays usable") {
    QElapsedTimer clock;
    clock.start();
    Fixture f(with_table(ui::encode_fsm(big_machine(2000, 4))));
    const qint64 opened = clock.elapsed();
    REQUIRE(f.diagram()->layout().states.size() == 2000);
    REQUIRE(f.diagram()->layout().transitions.size() == 8000);
    CHECK(f.editor()->banner().isEmpty());

    clock.restart();
    click(f.sheet(), f.pixel_of("st_0"));
    const qint64 clicked = clock.elapsed();
    CHECK(f.diagram()->selection().state == "st_0");
    std::printf("[robustness] 2000 states / 8000 transitions: open %lld ms, one click %lld ms\n",
                static_cast<long long>(opened), static_cast<long long>(clicked));
    CHECK(opened < 60000);
    CHECK(clicked < 20000);
}

TEST_CASE("a state table that is not a compound at all is a readable complaint") {
    Fixture f(with_table(model::Value::integer(7)));
    CHECK(f.editor()->banner().contains(QStringLiteral("compound")));
    CHECK(f.diagram()->layout().states.empty());
    // And nothing can be done to it until it is fixed by whatever wrote it.
    CHECK_FALSE(f.editor()->action(QStringLiteral("process.new_state"))->isEnabled());
    CHECK_FALSE(f.editor()->action(QStringLiteral("process.delete"))->isEnabled());
    // A click on the blank sheet is still just a click.
    click(f.sheet(), QPoint(200, 200));
    CHECK(f.diagram()->selection().empty());
    CHECK_FALSE(f.document().can_undo());
}

TEST_CASE("a state table nested far deeper than the encoding allows is refused by path") {
    model::Value deep = model::Value::integer(1);
    for (int i = 0; i < 200; ++i) deep = model::Value::list({deep});
    model::Value table = ui::encode_fsm(machine());
    for (model::NamedValue& nv : table.fields) {
        if (nv.name == "states") nv.value = deep;
    }
    QElapsedTimer clock;
    clock.start();
    Fixture f(with_table(std::move(table)));
    CHECK(clock.elapsed() < 10000);
    CHECK(f.editor()->banner().contains(QStringLiteral("states[0]")));
    CHECK(f.diagram()->layout().states.empty());
}

TEST_CASE("two states of one name are both drawn, and the engine's complaint is shown") {
    process::FsmDef def;
    def.states = {process::StateDef{"a", false, "", "", ""},
                  process::StateDef{"a", true, "", "", ""},
                  process::StateDef{"b", false, "", "", ""}};
    def.transitions = {process::TransitionDef{"a", "b", "", "", ""},
                       process::TransitionDef{"b", "a", "", "", ""}};
    Fixture f(with_table(ui::encode_fsm(def)));
    REQUIRE(f.diagram()->layout().states.size() == 3);
    CHECK(f.diagram()->layout().states[1].duplicate_name);
    CHECK(any_row_contains(f.editor()->warning_list(), "more than one state called 'a'"));
    // Both circles are somewhere a pointer can reach, and both answer to the same name - which is
    // the truth about them and is why `sim/docs/ui-process.md` 9 lists the consequence.
    CHECK(f.diagram()->pixel_of_state("a").x() >= 0);
    click(f.sheet(), f.diagram()->to_pixel(f.diagram()->layout().states[1].at).toPoint());
    CHECK(f.diagram()->selection().state == "a");
}

TEST_CASE("a transition to a state that is not there is not drawn, and is complained about") {
    process::FsmDef def = machine();
    def.transitions.push_back(process::TransitionDef{"idle", "ghost", "c", "", ""});
    Fixture f(with_table(ui::encode_fsm(def)));
    REQUIRE(f.diagram()->layout().transitions.size() == 5);
    CHECK(f.diagram()->layout().transitions[4].endpoint_missing);
    CHECK(any_row_contains(f.editor()->warning_list(), "not in this machine"));
    // No part of the sheet answers for it.
    for (double u = 0.0; u <= 1.0; u += 0.1) {
        click(f.sheet(), f.pixel_on(4, u));
        const DiagramSelection sel = f.diagram()->selection();
        CHECK_FALSE((sel.kind == DiagramSelection::Kind::Transition && sel.transition == 4));
    }
    // It can still be selected from the warning list and deleted, which is the way out.
    for (int i = 0; i < f.editor()->warning_list()->count(); ++i) {
        if (!f.editor()->warning_list()->item(i)->text().contains(QStringLiteral("ghost"))) {
            continue;
        }
        click_at_row(f.editor()->warning_list(), i);
        REQUIRE(f.diagram()->selection().kind == DiagramSelection::Kind::Transition);
        press_key(f.sheet(), Qt::Key_Delete);
        CHECK(f.stored().transitions.size() == 4);
        break;
    }
}

TEST_CASE("thousands of warnings are counted rather than listed") {
    process::FsmDef def;
    def.states = {process::StateDef{"a", false, "", "", ""},
                  process::StateDef{"b", false, "", "", ""}};
    // The first is unconditional, so every one of the thousand after it is dead code.
    for (std::size_t i = 0; i < 1000; ++i) {
        def.transitions.push_back(
            process::TransitionDef{"a", "b", i == 0 ? "" : "c" + std::to_string(i), "", ""});
    }
    def.transitions.push_back(process::TransitionDef{"b", "a", "", "", ""});
    QElapsedTimer clock;
    clock.start();
    Fixture f(with_table(ui::encode_fsm(def)));
    CHECK(clock.elapsed() < 30000);
    CHECK(f.diagram()->warnings().size() > 900);
    CHECK(f.editor()->warning_list()->count() == 201);
    CHECK(any_row_contains(f.editor()->warning_list(), "more"));
}

TEST_CASE("a forced loop is reported and does not run the editor round it") {
    process::FsmDef def;
    def.states = {process::StateDef{"a", true, "", "", ""}, process::StateDef{"b", true, "", "", ""}};
    def.transitions = {process::TransitionDef{"a", "b", "", "", ""},
                       process::TransitionDef{"b", "a", "", "", ""}};
    QElapsedTimer clock;
    clock.start();
    Fixture f(with_table(ui::encode_fsm(def)));
    CHECK(clock.elapsed() < 10000);
    CHECK(any_row_contains(f.editor()->warning_list(), "never blocks"));
    // Making one of them unforced is the fix, and the warning goes.
    f.diagram()->select_state("b");
    click_button(f.editor()->forced_box());
    CHECK_FALSE(any_row_contains(f.editor()->warning_list(), "never blocks"));
}

TEST_CASE("File > New leaves the editor with nothing to show and nothing held") {
    Fixture f;
    click(f.sheet(), f.pixel_of("idle"));
    REQUIRE_FALSE(f.editor()->selection().empty());

    f.host().reset(frame::new_document());
    CHECK(f.editor()->process_model().empty());
    CHECK(f.diagram()->layout().states.empty());
    CHECK(f.diagram()->selection().empty());
    CHECK(f.editor()->selection().empty());
    CHECK(f.editor()->banner().contains(QStringLiteral("no process models")));
    CHECK(f.editor()->chooser()->count() == 0);
    // Nothing offered that cannot be done.
    CHECK_FALSE(f.editor()->action(QStringLiteral("process.new_state"))->isEnabled());
    press_key(f.sheet(), Qt::Key_Delete);
    click(f.sheet(), QPoint(100, 100));
    double_click(f.sheet(), QPoint(100, 100));
    CHECK_FALSE(f.document().can_undo());
}

TEST_CASE("a document replaced by a different one that uses the same names") {
    Fixture f;
    click(f.sheet(), f.pixel_of("idle"));
    REQUIRE(f.editor()->selection().object == "idle");

    // The same process model name, the same state names, a different machine.
    model::Model other;
    other.name = "other";
    model::ProcessModel pm;
    pm.name = "src_proc";
    process::FsmDef def;
    def.states = {process::StateDef{"idle", true, "other_enter", "", ""}};
    def.transitions = {process::TransitionDef{"idle", "idle", "", "", ""}};
    pm.state_table = ui::encode_fsm(def);
    other.process_models = {pm};
    f.host().reset(ui::Document{other});

    CHECK(f.editor()->process_model() == "src_proc");
    REQUIRE(f.diagram()->layout().states.size() == 1);
    // The selection did NOT travel: the frame drops it before telling any editor, and a name
    // that happens to match in the new document is not the same object.
    CHECK(f.editor()->selection().empty());
    CHECK(f.diagram()->selection().empty());
    // And the panel is not showing the old machine's code.
    f.diagram()->select_state("idle");
    CHECK(f.editor()->enter_field()->toPlainText() == QStringLiteral("other_enter"));
}

TEST_CASE("the process model this editor was showing can vanish under it") {
    StubHost host(sample_document());
    auto* editor = new ProcessEditor(host);
    editor->resize(900, 600);
    editor->show();
    QApplication::processEvents();
    REQUIRE(editor->process_model() == "src_proc");
    editor->diagram()->select_state("idle");

    SECTION("it falls back to another one") {
        model::Model m = host.model();
        m.process_models.erase(m.process_models.begin());
        host.replace(std::move(m));
        editor->document_changed(frame::ChangeScope::Edited);
        CHECK(editor->process_model() == "sink_proc");
        CHECK(editor->diagram()->selection().empty());
        CHECK(editor->banner().isEmpty());
    }
    SECTION("or to none at all") {
        model::Model m = host.model();
        m.process_models.clear();
        host.replace(std::move(m));
        editor->document_changed(frame::ChangeScope::Edited);
        CHECK(editor->process_model().empty());
        CHECK(editor->diagram()->layout().states.empty());
        CHECK(editor->banner().contains(QStringLiteral("no process models")));
    }
    delete editor;
}

TEST_CASE("a state name longer than the format carries is not an edit") {
    Fixture f;
    f.diagram()->select_state("idle");
    type_into(f.editor()->name_field(), QString(400, QLatin1Char('x')));
    CHECK(f.stored().states[1].name == "idle");
    CHECK(f.editor()->name_field()->text() == QStringLiteral("idle"));
    CHECK(f.editor()->status().contains(QStringLiteral("not done")));
    CHECK_FALSE(f.document().can_undo());
}

TEST_CASE("the selected transition's index is checked against what it was pointing at") {
    Fixture f;
    // Two conditions out of `idle`, so that there is something to reorder.
    drag(f.sheet(), f.pixel_of("idle"), f.pixel_of("init"));
    f.diagram()->select_transition(4);
    type_code(f.editor()->condition_field(), QStringLiteral("timed_out"));
    f.diagram()->select_transition(1);
    REQUIRE(f.editor()->condition_field()->toPlainText() == QStringLiteral("packet_ready"));

    // Move it later: the command's `to` index is where it lands, and the selection follows.
    click_button(f.editor()->later_button());
    DiagramSelection sel = f.diagram()->selection();
    REQUIRE(sel.kind == DiagramSelection::Kind::Transition);
    CHECK(f.stored().transitions[sel.transition].condition == "packet_ready");

    // Now undo it. The index the panel was loaded for holds a DIFFERENT transition afterwards,
    // and the editor follows the one it was showing rather than quietly editing the other.
    REQUIRE(f.host().undo());
    sel = f.diagram()->selection();
    if (sel.kind == DiagramSelection::Kind::Transition) {
        CHECK(f.stored().transitions[sel.transition].condition == "packet_ready");
        CHECK(f.editor()->condition_field()->toPlainText() == QStringLiteral("packet_ready"));
    } else {
        CHECK(sel.empty());  // letting go is the other acceptable answer
    }

    SECTION("and a transition that is deleted from outside drops the panel") {
        const std::size_t which = f.diagram()->selection().transition;
        REQUIRE(f.host().submit(std::make_unique<ui::DeleteTransition>("src_proc", which)) ==
                ui::EditError::Ok);
        const DiagramSelection after = f.diagram()->selection();
        if (after.kind == DiagramSelection::Kind::Transition) {
            // If it kept a selection it must be a transition that really is the one it shows.
            CHECK(f.stored().transitions[after.transition].condition ==
                  f.editor()->condition_field()->toPlainText().toStdString());
        }
        CHECK(f.stored().transitions.size() == 4);
    }
}

TEST_CASE("a machine saved to a real .nlm and opened again is the machine that is drawn") {
    // End to end, through the file format rather than through a model built in memory: this is
    // the same path `netlab-studio <file.nlm>` takes, and the one that would catch an encoding
    // the writer drops or the loader cannot bring back.
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() /
        ("netlab_ui_process_" + std::to_string(static_cast<long long>(::getpid())));
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const std::string path = (dir / "saved.nlm").string();

    {
        ui::Document doc{sample_document()};
        REQUIRE(doc.save_as(path).has_value());
    }
    auto opened = ui::Document::open(path);
    REQUIRE(opened.has_value());
    frame::FrameHost host(std::move(*opened));
    auto* editor = new ProcessEditor(host);
    editor->resize(900, 600);
    editor->show();
    QApplication::processEvents();

    CHECK(editor->process_model() == "src_proc");
    CHECK(editor->banner().isEmpty());
    const ui::FsmLayout& l = editor->diagram()->layout();
    REQUIRE(l.states.size() == 3);
    REQUIRE(l.transitions.size() == 4);
    CHECK(l.initial == "init");
    CHECK(l.state("init")->forced);
    CHECK_FALSE(l.state("idle")->forced);
    CHECK(l.transitions[0].role == ui::FsmRole::Always);
    CHECK(l.transitions[1].order == 1);
    CHECK(l.transitions[2].role == ui::FsmRole::Default);
    CHECK(editor->warning_list()->count() == 0);
    // And an edit through the reopened document reaches the file's own process model.
    editor->diagram()->select_state("idle");
    editor->action(QStringLiteral("process.initial"))->trigger();
    for (const model::ProcessModel& pm : host.model().process_models) {
        if (pm.name != "src_proc") continue;
        const auto def = ui::decode_fsm(pm);
        REQUIRE(def.has_value());
        CHECK(def->initial == "idle");
    }
    delete editor;
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("fifty edits and fifty undos leave the document exactly as it was") {
    Fixture f;
    const model::Model before = f.model();
    for (int i = 0; i < 50; ++i) {
        f.editor()->action(QStringLiteral("process.new_state"))->trigger();
    }
    CHECK(f.stored().states.size() == 53);
    int undone = 0;
    while (f.document().can_undo()) {
        REQUIRE(f.host().undo());
        ++undone;
        REQUIRE(undone <= 50);
    }
    CHECK(undone == 50);
    CHECK(f.model() == before);
    // And redoing it all gets back to where we were.
    while (f.document().can_redo()) REQUIRE(f.host().redo());
    CHECK(f.stored().states.size() == 53);
}
