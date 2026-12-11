// The pointer: what a click, a shift-click, a band, a drag, a wheel and a pan do - and, as much
// as that, what they do NOT do to the undo history.
//
// Every gesture here is real Qt events sent to the view's viewport. The two cases that matter
// most are the ones about history: a click must not be an edit, and a whole drag must be one.
#include "canvas_fixture.hpp"

#include <QScrollBar>
#include <cmath>

using namespace netlab;
using namespace netlab::ui::canvas;
using namespace netlab::ui::canvas::test;
using netlab::ui::ObjectKind;
using netlab::ui::ObjectRef;

namespace {

ObjectRef node(std::string name) { return ObjectRef{ObjectKind::Node, std::move(name)}; }
ObjectRef link(std::string name) { return ObjectRef{ObjectKind::Link, std::move(name)}; }

}  // namespace

TEST_CASE("clicking selects, and selecting is not an edit") {
    Fixture f;
    QWidget* sheet = f.view()->viewport();

    click(sheet, f.pixel_of_node("a"));
    CHECK(f.view()->selection().single() == node("a"));

    SECTION("a plain click of a node leaves the document alone") {
        // The whole of the trap this editor had to avoid: a press and a release at one place is a
        // move to the position the node already holds. It used to join the undo stack, mark the
        // document modified, and ask the user whether to save when they closed the window.
        CHECK_FALSE(f.document().modified());
        CHECK_FALSE(f.document().can_undo());
        CHECK(node_of(f.model(), "a")->x == 0.0);
        // Nor does clicking fifty times.
        for (int i = 0; i < 50; ++i) click(sheet, f.pixel_of_node("a"));
        CHECK_FALSE(f.document().can_undo());
    }
    SECTION("a hand that trembles is still a click") {
        const QPoint at = f.pixel_of_node("a");
        press(sheet, at);
        move_to(sheet, at + QPoint(1, 2));
        move_to(sheet, at + QPoint(2, 1));
        release(sheet, at + QPoint(2, 1));
        CHECK_FALSE(f.document().can_undo());
        CHECK(node_of(f.model(), "a")->x == 0.0);
    }
    SECTION("clicking another object replaces the selection") {
        click(sheet, f.pixel_of_node("b"));
        CHECK(f.view()->selection().single() == node("b"));
    }
    SECTION("clicking nothing clears it") {
        click(sheet, QPoint(20, 400));
        CHECK(f.view()->selection().empty());
        CHECK_FALSE(f.document().modified());
    }
    SECTION("shift-click adds, and takes away again") {
        click(sheet, f.pixel_of_node("b"), Qt::ShiftModifier);
        CHECK(names(f.view()->selection()) == std::vector<std::string>{"node a", "node b"});
        click(sheet, f.pixel_of_node("a"), Qt::ShiftModifier);
        CHECK(names(f.view()->selection()) == std::vector<std::string>{"node b"});
        CHECK_FALSE(f.document().modified());
    }
    SECTION("select all and select nothing") {
        f.editor()->action_select_all()->trigger();
        CHECK(f.view()->selection().size() == 5);
        f.editor()->action_deselect()->trigger();
        CHECK(f.view()->selection().empty());
    }
    SECTION("a link is selectable and is not draggable") {
        click(sheet, f.pixel_of(link("a_b")));
        REQUIRE(f.view()->selection().single() == link("a_b"));
        drag(sheet, f.pixel_of(link("a_b")), f.pixel_of(link("a_b")) + QPoint(0, 60));
        // A link is the segment between its ends; moving one means moving a node.
        CHECK_FALSE(f.document().modified());
    }
}

TEST_CASE("a rubber band takes what is inside it") {
    Fixture f;
    QWidget* sheet = f.view()->viewport();
    const QPoint a = f.pixel_of_node("a");
    const QPoint b = f.pixel_of_node("b");

    SECTION("both ends of a link, so the link comes too") {
        drag(sheet, a + QPoint(-30, -30), b + QPoint(30, 30));
        CHECK(names(f.view()->selection()) ==
              std::vector<std::string>{"node a", "node b", "link a_b"});
    }
    SECTION("one end is not enough for the link") {
        drag(sheet, a + QPoint(-30, -30), a + QPoint(30, 30));
        CHECK(names(f.view()->selection()) == std::vector<std::string>{"node a"});
    }
    SECTION("a band drawn up and to the left is the same band") {
        // Starting below and to the right of b, but ABOVE the line b_c runs along: a band starts
        // where nothing is, and a press on the wire is a click on the wire.
        drag(sheet, b + QPoint(30, -40), a + QPoint(-30, 30));
        CHECK(names(f.view()->selection()) ==
              std::vector<std::string>{"node a", "node b", "link a_b"});
    }
    SECTION("shift keeps what was already selected") {
        click(sheet, f.pixel_of_subnet("campus"));
        drag(sheet, a + QPoint(-30, -30), a + QPoint(30, 30), 8);
        CHECK(names(f.view()->selection()) == std::vector<std::string>{"node a"});
        click(sheet, f.pixel_of_subnet("campus"));
        press(sheet, a + QPoint(-30, -30), Qt::ShiftModifier);
        move_to(sheet, a + QPoint(0, 0), Qt::ShiftModifier);
        move_to(sheet, a + QPoint(30, 30), Qt::ShiftModifier);
        release(sheet, a + QPoint(30, 30), Qt::ShiftModifier);
        CHECK(names(f.view()->selection()) ==
              std::vector<std::string>{"node a", "subnet campus"});
    }
    SECTION("a band is never an edit") {
        drag(sheet, a + QPoint(-30, -30), b + QPoint(30, 30));
        CHECK_FALSE(f.document().modified());
    }
}

TEST_CASE("a drag of a node is one undo entry for the whole gesture") {
    Fixture f;
    QWidget* sheet = f.view()->viewport();
    const model::Model before = f.model();
    const QPoint from = f.pixel_of_node("a");

    drag(sheet, from, from + QPoint(60, 40), 12);  // twelve mouse-move events

    const model::Node* moved = node_of(f.model(), "a");
    REQUIRE(moved != nullptr);
    CHECK(moved->x == 60.0);  // the sheet is at 1:1, so a pixel is a model unit
    CHECK(moved->y == 40.0);
    CHECK(f.document().modified());
    CHECK(f.document().undo_text() == "move a");

    SECTION("one undo takes the whole drag back, not one twelfth of it") {
        f.window().action(frame::MainWindow::Action::Undo)->trigger();
        CHECK(f.model() == before);
        CHECK_FALSE(f.document().can_undo());
        CHECK_FALSE(f.document().modified());
    }
    SECTION("and the pointer keeps hold of the node for the whole gesture") {
        // The scroll bars span the content's bounding box, which an edit can change: if the
        // origin moved when it did, the node would slide away from the pointer. Dragging it back
        // to where it started has to land where it started.
        drag(sheet, f.pixel_of_node("a"), from, 12);
        CHECK(node_of(f.model(), "a")->x == 0.0);
        CHECK(node_of(f.model(), "a")->y == 0.0);
    }
    SECTION("two deliberate drags are two edits") {
        drag(sheet, f.pixel_of_node("a"), f.pixel_of_node("a") + QPoint(0, 30), 6);
        CHECK(node_of(f.model(), "a")->y == 70.0);
        f.window().action(frame::MainWindow::Action::Undo)->trigger();
        CHECK(node_of(f.model(), "a")->y == 40.0);  // back to the end of the first drag
        f.window().action(frame::MainWindow::Action::Undo)->trigger();
        CHECK(f.model() == before);
    }
    SECTION("the links that end on it follow, because they are drawn from the model") {
        const ui::ScopeItem* wire = f.view()->item(link("a_b"));
        REQUIRE(wire != nullptr);
        CHECK(wire->a == ui::Point{60.0, 40.0});
    }
}

TEST_CASE("a drag of a subnet icon is one undo entry too") {
    Fixture f;
    QWidget* sheet = f.view()->viewport();
    const model::Model before = f.model();
    const QPoint from = f.pixel_of_subnet("campus");

    drag(sheet, from, from + QPoint(-50, 30), 10);
    const model::Subnet* moved = subnet_of(f.model(), "campus");
    REQUIRE(moved != nullptr);
    CHECK(moved->x == 350.0);
    CHECK(moved->y == 230.0);
    CHECK(f.document().undo_text() == "move subnet campus");
    // What is inside it did not move: those coordinates are on another sheet.
    CHECK(node_of(f.model(), "c")->x == 40.0);
    f.window().action(frame::MainWindow::Action::Undo)->trigger();
    CHECK(f.model() == before);
}

TEST_CASE("a drag moves the object under the pointer and says so") {
    Fixture f;
    QWidget* sheet = f.view()->viewport();
    click(sheet, f.pixel_of_node("a"));
    click(sheet, f.pixel_of_node("b"), Qt::ShiftModifier);
    REQUIRE(f.view()->selection().size() == 2);

    drag(sheet, f.pixel_of_node("a"), f.pixel_of_node("a") + QPoint(40, 0), 6);
    CHECK(node_of(f.model(), "a")->x == 40.0);
    CHECK(node_of(f.model(), "b")->x == 200.0);  // not dragged with it
    // There is no command in `sim/ui/core` that moves a SET, so a multi-object drag would be one
    // undo entry per object per mouse event. The editor says what it is doing instead.
    CHECK(f.editor()->status_text().contains(QStringLiteral("one object at a time")));
    CHECK(f.view()->selection().size() == 2);  // and the selection is left alone
}

TEST_CASE("escape ends a gesture without unwinding it") {
    Fixture f;
    QWidget* sheet = f.view()->viewport();
    const QPoint from = f.pixel_of_node("a");
    press(sheet, from);
    move_to(sheet, from + QPoint(20, 0));
    move_to(sheet, from + QPoint(40, 0));
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(f.view(), &escape);
    move_to(sheet, from + QPoint(300, 0));
    release(sheet, from + QPoint(300, 0));
    // Frozen where it was when the gesture was abandoned. Taking the move back is `Edit > Undo`:
    // an editor never touches the history itself.
    CHECK(node_of(f.model(), "a")->x == 40.0);
    f.window().action(frame::MainWindow::Action::Undo)->trigger();
    CHECK(node_of(f.model(), "a")->x == 0.0);
}

TEST_CASE("zoom keeps the target the same size in pixels") {
    Fixture f;
    QWidget* sheet = f.view()->viewport();
    CHECK(f.view()->scale() == 1.0);

    SECTION("a click finds a node at every zoom") {
        for (const double want : {1.0, 2.0, 4.0, 0.5, 0.25}) {
            f.view()->set_scale(want, QPoint(0, 0));
            REQUIRE(f.view()->scale() == want);
            click(sheet, f.pixel_of_node("b"));
            CHECK(f.view()->selection().single() == node("b"));
            f.editor()->action_deselect()->trigger();
        }
    }
    SECTION("the hit radius is pixels, not model units") {
        // `ui::HitParams` is in model units and this view divides by its scale, so the target is
        // always the 24-pixel icon the user can see. Eleven pixels above the centre is inside it
        // and twenty is outside - at 1:1 and at four times that, where twenty model units would
        // be well inside.
        for (const double want : {1.0, 4.0}) {
            f.view()->set_scale(want, QPoint(0, 0));
            const QPoint at = f.pixel_of_node("b");
            click(sheet, at + QPoint(0, -11));
            CHECK(f.view()->selection().single() == node("b"));
            click(sheet, at + QPoint(0, -20));
            CHECK(f.view()->selection().empty());
        }
    }
    SECTION("a wheel with control held zooms about the pointer") {
        const QPoint at = f.pixel_of_node("b");
        const ui::Point under = f.view()->to_model(QPointF(at));
        wheel(sheet, at, 3, Qt::ControlModifier);
        CHECK(f.view()->scale() > 1.0);
        const ui::Point still = f.view()->to_model(QPointF(at));
        // The point the pointer was over stays under the pointer, to within the pixel the scroll
        // bars round to.
        CHECK(std::abs(still.x - under.x) < 1.0);
        CHECK(std::abs(still.y - under.y) < 1.0);
        CHECK_FALSE(f.document().modified());  // zooming is not an edit
    }
    SECTION("a wheel without control scrolls instead") {
        const double was = f.view()->scale();
        wheel(sheet, QPoint(100, 100), -3, Qt::NoModifier);
        CHECK(f.view()->scale() == was);
    }
    SECTION("the zoom actions, and the bounds") {
        f.editor()->action_zoom_in()->trigger();
        CHECK(f.view()->scale() > 1.0);
        f.editor()->action_zoom_reset()->trigger();
        CHECK(f.view()->scale() == 1.0);
        for (int i = 0; i < 40; ++i) f.editor()->action_zoom_out()->trigger();
        CHECK(f.view()->scale() == CanvasView::kMinScale);
        for (int i = 0; i < 80; ++i) f.editor()->action_zoom_in()->trigger();
        CHECK(f.view()->scale() == CanvasView::kMaxScale);
        // And nothing in there was an edit.
        CHECK_FALSE(f.document().modified());
    }
    SECTION("zoom to fit shows the whole scope") {
        f.view()->set_scale(8.0, QPoint(0, 0));
        f.editor()->action_zoom_fit()->trigger();
        CHECK(f.view()->scale() < 8.0);
        // Everything of the scope is inside the viewport afterwards.
        for (const ui::ScopeItem& i : f.view()->items()) {
            const QPointF px = f.view()->to_pixel(i.at);
            CHECK(px.x() >= -1.0);
            CHECK(px.y() >= -1.0);
            CHECK(px.x() <= static_cast<double>(sheet->width()) + 1.0);
            CHECK(px.y() <= static_cast<double>(sheet->height()) + 1.0);
        }
    }
    SECTION("an empty scope has nothing to fit to and stays at 1:1") {
        f.editor()->action_new_subnet()->trigger();
        f.view()->set_scope("subnet_1");
        REQUIRE(f.view()->items().empty());
        f.editor()->action_zoom_fit()->trigger();
        CHECK(f.view()->scale() == 1.0);
    }
}

TEST_CASE("panning moves the sheet and edits nothing") {
    Fixture f;
    QWidget* sheet = f.view()->viewport();
    // Zoomed in, so there is somewhere to pan to.
    f.view()->set_scale(4.0, QPoint(0, 0));
    const ui::Point was = f.view()->origin();
    press(sheet, QPoint(300, 300), Qt::NoModifier, Qt::MiddleButton);
    move_to(sheet, QPoint(260, 270), Qt::NoModifier, Qt::MiddleButton);
    move_to(sheet, QPoint(220, 240), Qt::NoModifier, Qt::MiddleButton);
    release(sheet, QPoint(220, 240), Qt::NoModifier, Qt::MiddleButton);
    const ui::Point now = f.view()->origin();
    CHECK(now.x > was.x);  // dragging the sheet to the left looks further to the right
    CHECK(now.y > was.y);
    CHECK_FALSE(f.document().modified());

    SECTION("and the scroll bars are the same pan") {
        const ui::Point before_bar = f.view()->origin();
        f.view()->horizontalScrollBar()->setValue(f.view()->horizontalScrollBar()->value() + 40);
        CHECK(f.view()->origin().x == before_bar.x + 40.0 / 4.0);
    }
}
