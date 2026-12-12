// The pointer and the keyboard, driven by real Qt events.
//
// Two properties are asserted after almost every gesture here, because they are the two a
// diagram editor gets wrong: a gesture that selects is NOT an edit (nothing on the undo stack,
// no modified flag), and a gesture that edits is ONE entry.
#include <QAction>
#include <QScrollBar>
#include <memory>

#include "netlab/ui/fsm_commands.hpp"
#include "process_fixture.hpp"

using namespace netlab;
using namespace netlab::ui::proc::test;
using netlab::ui::proc::DiagramSelection;

TEST_CASE("a click selects, and selecting is not an edit") {
    Fixture f;
    const model::Model before = f.model();
    for (int round = 0; round < 25; ++round) {
        click(f.sheet(), f.pixel_of("idle"));
        CHECK(f.diagram()->selection().state == "idle");
        click(f.sheet(), f.pixel_of("send"));
        CHECK(f.diagram()->selection().state == "send");
    }
    CHECK(f.model() == before);
    CHECK_FALSE(f.document().can_undo());
    CHECK_FALSE(f.document().modified());
}

TEST_CASE("a click on a transition selects that transition, and on nothing clears the selection") {
    Fixture f;
    click(f.sheet(), f.pixel_on(1, 0.5));
    REQUIRE(f.diagram()->selection().kind == DiagramSelection::Kind::Transition);
    CHECK(f.diagram()->selection().transition == 1);
    CHECK(f.editor()->transition_panel()->isVisible());

    // Where a transition meets a state, the STATE wins: the circle is what the user is aiming at.
    click(f.sheet(), f.pixel_on(1, 1.0));
    REQUIRE(f.diagram()->selection().kind == DiagramSelection::Kind::State);
    CHECK(f.diagram()->selection().state == "send");

    // A long way from anything.
    click(f.sheet(), f.pixel_of("idle") + QPoint(0, 300));
    CHECK(f.diagram()->selection().empty());
    CHECK_FALSE(f.editor()->state_panel()->isVisible());
    CHECK_FALSE(f.editor()->transition_panel()->isVisible());
    CHECK_FALSE(f.document().can_undo());
}

TEST_CASE("a hand that trembles between pressing and releasing is a click, not a transition") {
    Fixture f;
    const QPoint at = f.pixel_of("idle");
    press(f.sheet(), at);
    move_to(f.sheet(), at + QPoint(1, 1));
    move_to(f.sheet(), at + QPoint(2, 0));
    release(f.sheet(), at + QPoint(2, 0));
    CHECK(f.diagram()->selection().state == "idle");
    CHECK(f.stored().transitions.size() == 4);
    CHECK_FALSE(f.document().can_undo());
}

TEST_CASE("a drag that ends on nothing is not an edit, and says why") {
    Fixture f;
    drag(f.sheet(), f.pixel_of("idle"), f.pixel_of("idle") + QPoint(0, 320));
    CHECK(f.stored().transitions.size() == 4);
    CHECK_FALSE(f.document().can_undo());
    CHECK(f.editor()->status().contains(QStringLiteral("has to end on a state")));
}

TEST_CASE("Escape abandons a transition halfway through drawing it") {
    Fixture f;
    const QPoint from = f.pixel_of("idle");
    press(f.sheet(), from);
    move_to(f.sheet(), from + QPoint(40, 10));
    press_key(f.sheet(), Qt::Key_Escape);
    CHECK(f.editor()->status().contains(QStringLiteral("abandoned")));
    release(f.sheet(), f.pixel_of("send"));
    // The gesture is gone, so the release over a state is not a transition.
    CHECK(f.stored().transitions.size() == 4);
    CHECK_FALSE(f.document().can_undo());
}

TEST_CASE("a transition whose source state is deleted mid-gesture is abandoned") {
    Fixture f;
    // `send` is not the initial state, so it can go.
    const QPoint from = f.pixel_of("send");
    press(f.sheet(), from);
    move_to(f.sheet(), from + QPoint(30, 0));
    // The edit arrives from outside this editor, which is what another view would do.
    REQUIRE(f.host().submit(std::make_unique<ui::DeleteState>("src_proc", "send")) ==
            ui::EditError::Ok);
    move_to(f.sheet(), from + QPoint(60, 0));
    CHECK(f.editor()->status().contains(QStringLiteral("has gone")));
    release(f.sheet(), f.pixel_of("idle"));
    // One undo entry, the delete, and no transition from a state that is not there.
    REQUIRE(f.host().undo());
    CHECK(f.stored().states.size() == 3);
    CHECK_FALSE(f.document().can_undo());
}

TEST_CASE("the Delete key does nothing with nothing selected") {
    Fixture f;
    f.diagram()->clear_selection();
    press_key(f.sheet(), Qt::Key_Delete);
    CHECK(f.model() == sample_document());
    CHECK_FALSE(f.document().can_undo());
}

TEST_CASE("a double click on empty space adds a state; on a state it offers its name") {
    Fixture f;
    double_click(f.sheet(), f.pixel_of("send") + QPoint(0, 300));
    REQUIRE(f.stored().states.size() == 4);
    CHECK(f.stored().states.back().name == "st_1");
    // The layout decides where it goes - there is no geometry in the document to put it at the
    // point that was double-clicked, which is the whole of section 3 of the document.
    CHECK(f.diagram()->selection().state == "st_1");

    double_click(f.sheet(), f.pixel_of("idle"));
    CHECK(f.diagram()->selection().state == "idle");
    CHECK(f.editor()->name_field()->hasFocus());
    CHECK(f.editor()->name_field()->selectedText() == QStringLiteral("idle"));
}

TEST_CASE("the hit target is the same number of pixels at every zoom") {
    Fixture f;
    const auto hits_at = [&f](int offset) {
        click(f.sheet(), f.pixel_of("idle") + QPoint(offset, 0));
        return f.diagram()->selection().state == "idle";
    };
    SECTION("at 1:1") {
        REQUIRE(f.diagram()->scale() == 1.0);
        CHECK(hits_at(20));
        CHECK_FALSE(hits_at(40));
    }
    SECTION("at 2x the state is twice as wide on screen, and the target with it") {
        f.diagram()->set_scale(2.0, QPoint(0, 0));
        REQUIRE(f.diagram()->scale() == 2.0);
        CHECK(hits_at(40));
        CHECK_FALSE(hits_at(80));
    }
    CHECK_FALSE(f.document().can_undo());  // none of that was an edit
}

TEST_CASE("a control-wheel zoom keeps the point under the pointer, and clamps") {
    Fixture f;
    const QPoint at(300, 240);
    const ui::Point held = f.diagram()->to_model(QPointF(at));
    wheel(f.sheet(), at, 1, Qt::ControlModifier);
    CHECK(f.diagram()->scale() > 1.0);
    const ui::Point still = f.diagram()->to_model(QPointF(at));
    CHECK(std::abs(still.x - held.x) < 2.0);
    CHECK(std::abs(still.y - held.y) < 2.0);

    for (int i = 0; i < 40; ++i) f.diagram()->zoom_in();
    CHECK(f.diagram()->scale() <= netlab::ui::proc::FsmDiagram::kMaxScale);
    for (int i = 0; i < 80; ++i) f.diagram()->zoom_out();
    CHECK(f.diagram()->scale() >= netlab::ui::proc::FsmDiagram::kMinScale);
    f.diagram()->zoom_reset();
    CHECK(f.diagram()->scale() == 1.0);
    f.diagram()->zoom_to_fit();
    CHECK(f.diagram()->scale() > 0.0);
    CHECK_FALSE(f.document().can_undo());
}

TEST_CASE("a middle-button drag pans the sheet and edits nothing") {
    Fixture f;
    const ui::Point before = f.diagram()->origin();
    drag(f.sheet(), QPoint(400, 300), QPoint(300, 220), 6, Qt::MiddleButton);
    const ui::Point after = f.diagram()->origin();
    CHECK(after.x >= before.x);
    CHECK(after.y >= before.y);
    CHECK_FALSE(f.document().can_undo());
}

TEST_CASE("the actions a tab contributes are built once and are the ones the frame shows") {
    Fixture f;
    const QList<QAction*> once = f.editor()->menu_actions();
    const QList<QAction*> twice = f.editor()->menu_actions();
    CHECK(once == twice);  // the same objects: the frame asks only once
    REQUIRE(once.size() >= 6);
    for (QAction* a : once) {
        CHECK(a->parent() == f.editor());  // the editor owns them
        CHECK(a->objectName().startsWith(QStringLiteral("process.")));
    }
    // And the frame really put them somewhere: the menu bar has this editor's menu while its tab
    // is current.
    CHECK(f.editor()->menu_title() == QStringLiteral("Process"));
}

TEST_CASE("one edit is one notification, and the editor answers it without editing again") {
    // A second editor that does nothing but count what the frame tells it. If the process editor
    // submitted a command from `document_changed`, this count would not be one - it would not
    // terminate at all.
    class Counter final : public frame::Editor {
    public:
        explicit Counter(frame::DocumentHost& host) : frame::Editor(host) {}
        QString tab_title() const override { return QStringLiteral("counter"); }
        void document_changed(frame::ChangeScope scope) override {
            if (scope == frame::ChangeScope::Edited) ++edits;
        }
        int edits = 0;
    };
    Fixture f;
    auto* counter = new Counter(f.host());
    f.window().add_editor(counter);

    f.editor()->action(QStringLiteral("process.new_state"))->trigger();
    CHECK(counter->edits == 1);
    counter->edits = 0;
    f.diagram()->select_state("st_1");
    click_button(f.editor()->forced_box());
    CHECK(counter->edits == 1);
    counter->edits = 0;
    drag(f.sheet(), f.pixel_of("st_1"), f.pixel_of("idle"));
    CHECK(counter->edits == 1);
}
