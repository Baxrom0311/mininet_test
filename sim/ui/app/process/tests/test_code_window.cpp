// The code window: a block of an authored model, opened, read, changed and committed, with the
// diagram still open behind it (section 3.6 of sim/docs/model-authoring.md), and a compiler's
// diagnostic landing on the block the author wrote (section 3.4).
//
// Every edit here goes through a widget a user could have used - an action, real keystrokes, a
// close - and every assertion about the result is about the DOCUMENT, decoded afresh. The rules
// themselves are tested without Qt in `netlab_ui_core_tests`; what these cases are about is the
// wiring: whether the action was enabled, whether the connection was made, and whether the window
// really does keep an author's work when the commit is refused.
#include <QAction>
#include <QPlainTextEdit>
#include <QTextCursor>
#include <QToolBar>

#include <memory>

#include "netlab/ui/fsm_commands.hpp"
#include "netlab/ui/process/code_window.hpp"
#include "process_fixture.hpp"

using namespace netlab;
using namespace netlab::ui::proc::test;
using netlab::ui::CodeBlock;
using netlab::ui::CodeBlockRef;
using netlab::ui::CommitTrigger;
using netlab::ui::proc::CodeWindow;
using netlab::ui::proc::DiagramSelection;
using netlab::ui::proc::ProcessEditor;

namespace {

// A document whose machine carries the author's own code, so that a window has something to open.
model::Model document_with_code() {
    process::FsmDef def = machine();
    def.states[1].enter_code = "seen += 1;\n";
    def.transitions[1].condition_code = "return seen > 3;\n";
    def.function_block = "int doubled() { return seen * 2; }\n";
    def.state_vars = {"int seen"};
    model::Model m = sample_document();
    m.process_models.front().state_table = ui::encode_fsm(def);
    return m;
}

// Triggers an action the way a menu entry does, on the editor or on a code window - both of them
// answer `action(name)`, and a disabled action is a test that proves nothing.
template <class Owner>
void act(Owner* owner, const QString& name) {
    QAction* a = owner->action(name);
    REQUIRE(a != nullptr);
    REQUIRE(a->isEnabled());
    a->trigger();
    QApplication::processEvents();
}

CodeWindow* only_window(ProcessEditor* editor) {
    REQUIRE(editor->code_windows().size() == 1);
    return editor->code_windows().front();
}

// Types into the window's text area with real keys, which is the only route to the buffer.
void type_into_window(CodeWindow* w, const QString& text) {
    REQUIRE(w->edit()->isEnabled());
    w->edit()->setFocus();
    // At the END of the block, which is where an author adding a line puts the caret. The window
    // opens with the caret at the start, so without this every one of these cases would be about
    // typing in FRONT of the author's existing code.
    w->edit()->moveCursor(QTextCursor::End);
    for (const QChar c : text) {
        if (c == QLatin1Char('\n')) {
            press_key(w->edit(), Qt::Key_Return, Qt::NoModifier, QStringLiteral("\n"));
            continue;
        }
        press_key(w->edit(), static_cast<Qt::Key>(c.unicode()), Qt::NoModifier, QString(c));
    }
    QApplication::processEvents();
}

void deactivate(CodeWindow* w) {
    QEvent ev(QEvent::WindowDeactivate);
    QApplication::sendEvent(w, &ev);
    QApplication::processEvents();
}

}  // namespace

TEST_CASE("a state's enter block opens in its own window, titled with model, state and block") {
    Fixture f(document_with_code());
    click(f.sheet(), f.pixel_of("idle"));
    act(f.editor(), QStringLiteral("process.code_enter"));

    CodeWindow* w = only_window(f.editor());
    CHECK(w->isVisible());
    CHECK(w->isWindow());  // a window of its own, not a panel
    CHECK(w->windowTitle().contains(QStringLiteral("src_proc")));
    CHECK(w->windowTitle().contains(QStringLiteral("idle")));
    CHECK(w->windowTitle().contains(QStringLiteral("enter")));
    CHECK(w->text() == QStringLiteral("seen += 1;\n"));
    CHECK_FALSE(w->dirty());
    // The diagram stays open behind it, with the same state selected.
    CHECK(f.editor()->isVisible());
    CHECK(f.diagram()->selection().state == "idle");
    // A line-number gutter, wide enough for the numbers it has to show.
    CHECK(w->edit()->gutter() != nullptr);
    CHECK(w->edit()->gutter_width() > 0);
    // A status bar saying which line the caret is on.
    CHECK(w->caret_status().startsWith(QStringLiteral("Line 1, Column 1")));
    // Its own File and Edit menus and a toolbar.
    CHECK(w->findChildren<QToolBar*>().size() == 1);
    for (const QString& name :
         {QStringLiteral("code.apply"), QStringLiteral("code.revert"), QStringLiteral("code.close"),
          QStringLiteral("code.undo"), QStringLiteral("code.redo"), QStringLiteral("code.cut"),
          QStringLiteral("code.copy"), QStringLiteral("code.paste"),
          QStringLiteral("code.select_all")}) {
        CHECK(w->action(name) != nullptr);
    }
}

TEST_CASE("more than one block is open at once, and one block opens one window") {
    Fixture f(document_with_code());
    click(f.sheet(), f.pixel_of("idle"));
    act(f.editor(), QStringLiteral("process.code_enter"));
    act(f.editor(), QStringLiteral("process.code_exit"));
    act(f.editor(), QStringLiteral("process.code_function"));
    CHECK(f.editor()->code_windows().size() == 3);

    // Asking again raises the window that is already open rather than opening a second one over
    // the same text: two undo stacks over one block is a race to commit.
    act(f.editor(), QStringLiteral("process.code_enter"));
    CHECK(f.editor()->code_windows().size() == 3);
    CHECK(f.editor()->status().contains(QStringLiteral("already open")));

    CodeBlockRef ref;
    ref.process_model = "src_proc";
    ref.block = CodeBlock::Function;
    REQUIRE(f.editor()->code_window(ref) != nullptr);
    CHECK(f.editor()->code_window(ref)->text() ==
          QStringLiteral("int doubled() { return seen * 2; }\n"));
}

TEST_CASE("TYPING DOES NOT TOUCH THE DOCUMENT'S UNDO STACK; APPLYING DOES, ONCE") {
    Fixture f(document_with_code());
    REQUIRE_FALSE(f.document().can_undo());  // a freshly opened document
    click(f.sheet(), f.pixel_of("idle"));
    act(f.editor(), QStringLiteral("process.code_enter"));
    CodeWindow* w = only_window(f.editor());

    type_into_window(w, QStringLiteral("seen += 2;"));
    CHECK(w->dirty());
    // Ten keystrokes, and not one of them is an edit of the document: the stack is still empty.
    CHECK_FALSE(f.document().can_undo());
    CHECK(f.stored().states[1].enter_code == "seen += 1;\n");
    // They ARE on the window's own stack.
    CHECK(w->buffer().can_undo());

    act(w, QStringLiteral("code.apply"));
    REQUIRE(f.document().can_undo());
    CHECK(f.document().undo_text().find("enter") != std::string::npos);
    CHECK(f.stored().states[1].enter_code == "seen += 1;\nseen += 2;");
    CHECK_FALSE(w->dirty());
    CHECK(w->message().contains(QStringLiteral("applied")));

    SECTION("and ONE undo of the document takes the whole block back") {
        REQUIRE(f.host().undo());
        QApplication::processEvents();
        CHECK(f.stored().states[1].enter_code == "seen += 1;\n");
        // One entry and no more: ten keystrokes were one edit.
        CHECK_FALSE(f.document().can_undo());
        // The window is not dirty, so it shows what the document holds again.
        CHECK(w->text() == QStringLiteral("seen += 1;\n"));
    }
}

TEST_CASE("undo and redo inside the window are the window's own, by the character") {
    Fixture f(document_with_code());
    click(f.sheet(), f.pixel_of("idle"));
    act(f.editor(), QStringLiteral("process.code_enter"));
    CodeWindow* w = only_window(f.editor());
    REQUIRE_FALSE(f.document().can_undo());

    type_into_window(w, QStringLiteral("abc"));
    REQUIRE(w->text().endsWith(QStringLiteral("abc")));
    act(w, QStringLiteral("code.undo"));
    CHECK_FALSE(w->text().endsWith(QStringLiteral("abc")));
    CHECK(w->edit()->toPlainText() == w->text());  // the widget followed
    act(w, QStringLiteral("code.redo"));
    CHECK(w->text().endsWith(QStringLiteral("abc")));
    CHECK_FALSE(f.document().can_undo());

    SECTION("the actions are disabled when there is nothing to undo or to apply") {
        CodeBlockRef ref;
        ref.process_model = "src_proc";
        ref.block = CodeBlock::Header;
        f.editor()->open_code_window(CodeBlock::Header);
        QApplication::processEvents();
        CodeWindow* fresh = f.editor()->code_window(ref);
        REQUIRE(fresh != nullptr);
        CHECK_FALSE(fresh->action(QStringLiteral("code.undo"))->isEnabled());
        CHECK_FALSE(fresh->action(QStringLiteral("code.apply"))->isEnabled());
    }
}

TEST_CASE("ALL THREE GESTURES COMMIT: apply, losing the focus, and closing the window") {
    SECTION("losing the focus") {
        Fixture f(document_with_code());
        click(f.sheet(), f.pixel_of("idle"));
        act(f.editor(), QStringLiteral("process.code_enter"));
        CodeWindow* w = only_window(f.editor());
        type_into_window(w, QStringLiteral("x"));
        deactivate(w);
        CHECK(f.stored().states[1].enter_code == "seen += 1;\nx");
        CHECK_FALSE(w->dirty());
    }
    SECTION("closing the window") {
        Fixture f(document_with_code());
        click(f.sheet(), f.pixel_of("idle"));
        act(f.editor(), QStringLiteral("process.code_enter"));
        CodeWindow* w = only_window(f.editor());
        type_into_window(w, QStringLiteral("y"));
        REQUIRE(w->close());
        QApplication::processEvents();
        CHECK(f.stored().states[1].enter_code == "seen += 1;\ny");
        // The window is forgotten, and nothing in the editor still points at it.
        CHECK(f.editor()->code_windows().isEmpty());
    }
    SECTION("a window holding nothing new commits nothing at all") {
        Fixture f(document_with_code());
        click(f.sheet(), f.pixel_of("idle"));
        act(f.editor(), QStringLiteral("process.code_enter"));
        CodeWindow* w = only_window(f.editor());
        deactivate(w);
        REQUIRE(w->close());
        QApplication::processEvents();
        CHECK_FALSE(f.document().can_undo());
    }
}

TEST_CASE("COMMITTING INTO A HOLE: the state went, the text is kept and the window stays open") {
    Fixture f(document_with_code());
    click(f.sheet(), f.pixel_of("idle"));
    act(f.editor(), QStringLiteral("process.code_enter"));
    CodeWindow* w = only_window(f.editor());
    type_into_window(w, QStringLiteral("seen += 99;"));

    // The diagram behind it deletes the state. `idle` is not the initial state, so this is an
    // edit a user can really make with the window open.
    click(f.sheet(), f.pixel_of("idle"));
    act(f.editor(), QStringLiteral("process.delete"));
    REQUIRE(f.stored().states.size() == 2);

    // The window says what went, and still holds the text.
    CHECK(w->orphaned());
    CHECK(w->text().endsWith(QStringLiteral("seen += 99;")));

    SECTION("applying is refused, and says which state went") {
        w->request_commit(CommitTrigger::Apply);
        QApplication::processEvents();
        CHECK(w->message().contains(QStringLiteral("idle")));
        CHECK(w->text().endsWith(QStringLiteral("seen += 99;")));  // not discarded
        CHECK(f.editor()->status().contains(QStringLiteral("not applied")));
    }
    SECTION("closing is refused too: the window stays open with the text in it") {
        CHECK_FALSE(w->close());
        QApplication::processEvents();
        CHECK(f.editor()->code_windows().size() == 1);
        CHECK(w->isVisible());
        CHECK(w->text().endsWith(QStringLiteral("seen += 99;")));
    }
    SECTION("putting the state back lets the commit through") {
        REQUIRE(f.host().undo());  // the delete is undone
        QApplication::processEvents();
        CHECK_FALSE(w->orphaned());
        w->request_commit(CommitTrigger::Apply);
        QApplication::processEvents();
        CHECK(f.stored().states[1].enter_code == "seen += 1;\nseen += 99;");
    }
}

TEST_CASE("a window on a transition follows its arrow and is not orphaned by a rename") {
    Fixture f(document_with_code());
    click(f.sheet(), f.pixel_on(1));
    REQUIRE(f.diagram()->selection().kind == DiagramSelection::Kind::Transition);
    act(f.editor(), QStringLiteral("process.code_condition"));
    CodeWindow* w = only_window(f.editor());
    CHECK(w->text() == QStringLiteral("return seen > 3;\n"));

    // The condition NAME is changed in the panel, which changes the transition's fingerprint and
    // leaves the arrow where it was.
    type_code(f.editor()->condition_field(), QStringLiteral("other_name"));
    QApplication::processEvents();
    CHECK_FALSE(w->orphaned());

    type_into_window(w, QStringLiteral("x"));
    w->request_commit(CommitTrigger::Apply);
    QApplication::processEvents();
    CHECK(f.stored().transitions[1].condition_code == "return seen > 3;\nx");
    CHECK(f.stored().transitions[1].condition == "other_name");
}

TEST_CASE("the two declaration lists are shown as the document stores them") {
    Fixture f(document_with_code());
    f.editor()->open_code_window(CodeBlock::StateVars);
    QApplication::processEvents();
    CodeWindow* w = only_window(f.editor());
    CHECK(w->text() == QStringLiteral("int seen"));

    type_into_window(w, QStringLiteral("\n\nint sent"));
    w->request_commit(CommitTrigger::Apply);
    QApplication::processEvents();
    CHECK(f.stored().state_vars == std::vector<std::string>{"int seen", "int sent"});
    // The window then shows what the document holds - the blank line is gone - rather than going
    // on showing text the document does not have.
    CHECK(w->text() == QStringLiteral("int seen\nint sent"));
    CHECK_FALSE(w->dirty());
}

TEST_CASE("the window is refilled when the document changes under it, unless it is dirty") {
    Fixture f(document_with_code());
    click(f.sheet(), f.pixel_of("idle"));
    act(f.editor(), QStringLiteral("process.code_enter"));
    CodeWindow* w = only_window(f.editor());

    SECTION("not dirty: it follows the document") {
        REQUIRE(f.host().submit(std::make_unique<ui::SetStateCode>(
                    "src_proc", "idle", CodeBlock::StateEnter, "from elsewhere;\n")) ==
                ui::EditError::Ok);
        QApplication::processEvents();
        CHECK(w->text() == QStringLiteral("from elsewhere;\n"));
    }
    SECTION("dirty: the author's text is left alone") {
        type_into_window(w, QStringLiteral("mine"));
        REQUIRE(f.host().submit(std::make_unique<ui::SetStateCode>(
                    "src_proc", "idle", CodeBlock::StateEnter, "from elsewhere;\n")) ==
                ui::EditError::Ok);
        QApplication::processEvents();
        CHECK(w->text().endsWith(QStringLiteral("mine")));
    }
}

TEST_CASE("the actions are enabled by what is selected, and by whether there is a model at all") {
    Fixture f(document_with_code());
    f.diagram()->clear_selection();
    QApplication::processEvents();
    CHECK_FALSE(f.editor()->action(QStringLiteral("process.code_enter"))->isEnabled());
    CHECK_FALSE(f.editor()->action(QStringLiteral("process.code_condition"))->isEnabled());
    CHECK(f.editor()->action(QStringLiteral("process.code_header"))->isEnabled());
    CHECK(f.editor()->action(QStringLiteral("process.compile"))->isEnabled());

    click(f.sheet(), f.pixel_of("idle"));
    CHECK(f.editor()->action(QStringLiteral("process.code_enter"))->isEnabled());
    CHECK_FALSE(f.editor()->action(QStringLiteral("process.code_condition"))->isEnabled());

    click(f.sheet(), f.pixel_on(1));
    CHECK(f.editor()->action(QStringLiteral("process.code_condition"))->isEnabled());
    CHECK_FALSE(f.editor()->action(QStringLiteral("process.code_enter"))->isEnabled());

    SECTION("a document with no process models at all") {
        model::Model empty;
        empty.name = "empty";
        f.host().reset(ui::Document{empty});
        QApplication::processEvents();
        CHECK_FALSE(f.editor()->action(QStringLiteral("process.code_header"))->isEnabled());
        CHECK_FALSE(f.editor()->action(QStringLiteral("process.compile"))->isEnabled());
    }
}

TEST_CASE("A DIAGNOSTIC LANDS ON THE STATE AND AT THE LINE: the diagram and the open window") {
    Fixture f(document_with_code());
    click(f.sheet(), f.pixel_of("idle"));
    act(f.editor(), QStringLiteral("process.code_enter"));
    CodeWindow* w = only_window(f.editor());

    // The compiler's own words, placed the way `map_diagnostics` places them - driven here
    // rather than by running a compiler, because what this case is about is the WIRING: whether
    // the diagram marks the state and the window marks the line.
    process::GenOptions gen;
    gen.origin = "src_proc";
    const auto unit = process::generate(f.stored(), gen);
    REQUIRE(unit.has_value());
    const ui::DiagnosticSet set = ui::map_diagnostics(
        "src_proc/idle.enter:1:3: error: 'seen' was not declared in this scope\n", unit->map);
    REQUIRE(set.items().size() == 1);
    REQUIRE(set.items()[0].in_author_code);

    w->set_diagnostics(set.for_block(CodeBlock::StateEnter, "idle"));
    CHECK(w->diagnostic_text().contains(QStringLiteral("error")));
    CHECK(w->diagnostic_text().contains(QStringLiteral("line 1")));
    REQUIRE(w->edit()->marked_lines().size() == 1);
    CHECK(w->edit()->marked_lines()[0] == 1);
    // The caret is moved to the line the compiler pointed at.
    CHECK(w->edit()->textCursor().blockNumber() == 0);

    std::map<std::string, bool, std::less<>> states{{"idle", true}};
    f.diagram()->set_diagnostics(states, {});
    CHECK(f.diagram()->has_diagnostics());
    f.diagram()->clear_diagnostics();
    CHECK_FALSE(f.diagram()->has_diagnostics());
}

TEST_CASE("compiling says something whatever the machine has in it") {
    Fixture f;  // the fixture's own machine carries NO code at all
    f.editor()->compile_now();
    QApplication::processEvents();
    CHECK(f.editor()->status().contains(QStringLiteral("no code of its own")));
    CHECK(f.editor()->diagnostics().empty());

    SECTION("and it commits what is open before it compiles") {
        Fixture g(document_with_code());
        click(g.sheet(), g.pixel_of("idle"));
        act(g.editor(), QStringLiteral("process.code_enter"));
        CodeWindow* w = only_window(g.editor());
        type_into_window(w, QStringLiteral("// typed"));
        g.editor()->compile_now();
        QApplication::processEvents();
        CHECK(g.stored().states[1].enter_code == "seen += 1;\n// typed");
        CHECK_FALSE(w->dirty());
    }
}

TEST_CASE("the colouring runs over a block and never crosses a line's end wrongly") {
    Fixture f(document_with_code());
    f.editor()->open_code_window(CodeBlock::Function);
    QApplication::processEvents();
    CodeWindow* w = only_window(f.editor());
    // A block comment across lines, a string with a quote in it, and a number: the highlighter
    // walks all of it without the test caring what colour anything came out, because a colour is
    // not something a headless test can see. What it asserts is that the text survives it.
    const QString code = QStringLiteral("/* one\n   two */ int n = 0x10;\nf(\"a\\\"b\");\n");
    w->show_text(code);
    QApplication::processEvents();
    CHECK(w->text() == code);
    CHECK(w->edit()->toPlainText() == code);
    CHECK(w->edit()->gutter_width() > 0);
}

TEST_CASE("a window whose document has been replaced keeps its text and commits nothing") {
    Fixture f(document_with_code());
    click(f.sheet(), f.pixel_of("idle"));
    act(f.editor(), QStringLiteral("process.code_enter"));
    CodeWindow* w = only_window(f.editor());
    type_into_window(w, QStringLiteral("mine"));

    // Another document, which happens to use the same names: the trap this guards against.
    f.host().reset(ui::Document{document_with_code()});
    QApplication::processEvents();
    CHECK(w->detached());
    CHECK(w->orphaned());
    CHECK(w->text().endsWith(QStringLiteral("mine")));
    CHECK_FALSE(w->action(QStringLiteral("code.apply"))->isEnabled());

    w->request_commit(CommitTrigger::Apply);
    QApplication::processEvents();
    CHECK(w->message().contains(QStringLiteral("has been closed")));
    // The newly opened document is untouched: the author's text did not follow it in.
    CHECK(f.stored().states[1].enter_code == "seen += 1;\n");

    // Closing it is still allowed - the banner has been on screen since the document changed.
    CHECK(w->close());
    QApplication::processEvents();
    CHECK(f.editor()->code_windows().isEmpty());
}
