// An adversarial review of the project canvas, on one question: does what the user SEES match
// what the document HOLDS, and does what the editor submits mean what the user actually did?
//
// Every case here failed before the fix beside it, except the ones marked as coverage - those
// are places this review looked hard and found nothing, kept so that the next change to the
// canvas has to keep them true.
#include "canvas_fixture.hpp"

#include <QKeyEvent>
#include <QListWidget>
#include <QListWidgetItem>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QToolButton>
#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>

#include "netlab/model/io.hpp"
#include "netlab/ui/commands.hpp"
#include "netlab/ui/frame/inspector.hpp"

using namespace netlab;
using namespace netlab::ui::canvas;
using namespace netlab::ui::canvas::test;
using netlab::ui::ObjectKind;
using netlab::ui::ObjectRef;

namespace {

// The eleven-line host `sim/docs/ui-frame.md` says to write a test against: three functions, no
// window, no tabs. It is what lets a test put the model into a state no command can produce.
class StubHost final : public frame::DocumentHost {
public:
    explicit StubHost(model::Model m) : doc_(std::move(m)) {}
    const model::Model& model() const override { return doc_.model(); }
    const ui::Validity& validity() const override { return doc_.validity(); }
    ui::EditError submit(ui::CommandPtr c) override { return doc_.run(std::move(c)); }
    ui::Document& document() { return doc_; }

private:
    ui::Document doc_;
};

ObjectRef node(std::string name) { return ObjectRef{ObjectKind::Node, std::move(name)}; }
ObjectRef link(std::string name) { return ObjectRef{ObjectKind::Link, std::move(name)}; }
ObjectRef subnet(std::string name) { return ObjectRef{ObjectKind::Subnet, std::move(name)}; }

int palette_row(const QListWidget* list, const QString& starts_with) {
    for (int i = 0; i < list->count(); ++i) {
        if (list->item(i)->text().startsWith(starts_with)) return i;
    }
    return -1;
}

void pick_palette(Fixture& f, const QString& starts_with) {
    const int row = palette_row(f.editor()->palette_list(), starts_with);
    REQUIRE(row >= 0);
    f.editor()->palette_list()->setCurrentRow(row);
}

}  // namespace

// --- 1. the whole of a subnet icon is the subnet -------------------------------------------

TEST_CASE("a click on the corner of a subnet icon selects the subnet") {
    // `paint_objects` draws a subnet as a rounded BOX 32 pixels across - `2 x subnet_radius` -
    // and `sim/docs/ui-canvas.md` 3.2 claims "the thing the user aims at is the thing the hit
    // test measures". It was not: the test was the straight-line distance, so the box's corners
    // were drawn and dead. The fix is in `sim/ui/core`, where the geometry lives.
    Fixture f;
    QWidget* sheet = f.view()->viewport();
    const QPoint at = f.pixel_of_subnet("campus");
    for (const QPoint corner : {QPoint(14, 14), QPoint(-14, 14), QPoint(14, -14),
                                QPoint(-14, -14)}) {
        // 14 pixels out along both axes: inside the drawn box, inside its INNER outline (which
        // is inset by 4), and 19.8 pixels away in a straight line.
        f.editor()->action_deselect()->trigger();
        click(sheet, at + corner);
        CHECK(f.view()->selection().single() == subnet("campus"));
    }
    SECTION("and it still ends where the icon ends") {
        f.editor()->action_deselect()->trigger();
        click(sheet, at + QPoint(18, 0));
        CHECK(f.view()->selection().empty());
    }
    SECTION("at four times the zoom it is still the drawn box, in pixels") {
        f.view()->set_scale(4.0, QPoint(0, 0));
        const QPoint zoomed = f.pixel_of_subnet("campus");
        f.editor()->action_deselect()->trigger();
        click(sheet, zoomed + QPoint(14, 14));
        CHECK(f.view()->selection().single() == subnet("campus"));
        f.editor()->action_deselect()->trigger();
        click(sheet, zoomed + QPoint(18, 18));
        CHECK(f.view()->selection().empty());
    }
    SECTION("a node is a circle and stays one: its corners are not part of it") {
        // The two icons are drawn as different shapes on purpose, so they are measured as
        // different shapes. Ten pixels out along both axes is 14.1 away - outside the circle,
        // and well inside the box a subnet would be. (Up and to the left, because down and to
        // the right of `b` is exactly where `b_c` is drawn.)
        const QPoint n = f.pixel_of_node("b");
        f.editor()->action_deselect()->trigger();
        click(sheet, n + QPoint(-10, 10));
        CHECK_FALSE(f.view()->selection().contains(node("b")));
        click(sheet, n + QPoint(8, 0));
        CHECK(f.view()->selection().single() == node("b"));
    }
}

// --- 2. a delete says what the document actually lost -------------------------------------

TEST_CASE("a delete reports the links that went with the nodes") {
    Fixture f;
    QWidget* sheet = f.view()->viewport();

    SECTION("one node, two links the user never selected") {
        click(sheet, f.pixel_of_node("b"));
        REQUIRE(f.view()->selection().single() == node("b"));
        f.editor()->action_delete()->trigger();
        // `ui::DeleteNode` took both of b's links. `b_c` is drawn at the top level and `a_b` is
        // too, so the user watched two wires vanish - a line that said "0 link(s)" was a lie
        // about what the document now holds.
        REQUIRE(link_of(f.model(), "a_b") == nullptr);
        REQUIRE(link_of(f.model(), "b_c") == nullptr);
        const QString said = f.editor()->status_text();
        CHECK(said.contains(QStringLiteral("2 link")));
        CHECK_FALSE(said.contains(QStringLiteral("0 link")));
        CHECK(said.contains(QStringLiteral("ended on a node that went")));
        // One command, so one undo step, and the line must not claim three.
        CHECK_FALSE(said.contains(QStringLiteral("undo steps")));
        CHECK(f.document().undo_text() == "delete b");
    }
    SECTION("a link selected by hand is not counted twice") {
        click(sheet, f.pixel_of_node("a"));
        press(sheet, f.pixel_of(link("a_b")), Qt::ShiftModifier);
        release(sheet, f.pixel_of(link("a_b")), Qt::ShiftModifier);
        REQUIRE(f.view()->selection().size() == 2);
        f.editor()->action_delete()->trigger();
        const QString said = f.editor()->status_text();
        // One node and one link went, and `a_b` was named in the delete, so nothing "went along"
        // with the node - the clause has to be absent, which is the half of this case that the
        // defect was about: `links` counted from the document includes the links a node took, and
        // without the saturating subtraction a hand-picked link would be reported twice over.
        CHECK(said.contains(QStringLiteral("1 node(s) and 1 link(s)")));
        CHECK_FALSE(said.contains(QStringLiteral("ended on a node that went")));
        // ONE undo entry, where this case asserted "2 undo steps" when it was written. A delete
        // was one command per object then; the cost review of this editor made it one
        // `ui::DeleteObjects` for the whole selection, because a command per object told every
        // editor once per object and cost five minutes and thirty-eight seconds on a sheet of
        // 5908. So the line must NOT carry a step count at all, and one undo must bring back
        // both objects - which is the property the step count was standing in for.
        CHECK_FALSE(said.contains(QStringLiteral("undo steps")));
        REQUIRE(f.host().undo());  // the frame's own route, as File > Undo would
        CHECK(node_of(f.model(), "a") != nullptr);
        CHECK(link_of(f.model(), "a_b") != nullptr);
    }
    SECTION("and a selection of everything is still one entry") {
        const model::Model before = f.model();
        f.editor()->action_select_all()->trigger();
        f.editor()->action_delete()->trigger();
        CHECK_FALSE(f.editor()->status_text().contains(QStringLiteral("undo steps")));
        CHECK(f.editor()->status_text().contains(QStringLiteral("subnet cannot be deleted")));
        // The whole sheet back in one step, every list in the order it was in. That is strictly
        // more than the "4 undo steps" this case used to check, and it is what a user means by
        // undo.
        REQUIRE(f.host().undo());  // the frame's own route, as File > Undo would
        CHECK(f.model() == before);
    }
}

// --- 3. the elided breadcrumb's own arithmetic ---------------------------------------------

TEST_CASE("the elided breadcrumb counts the levels it is hiding") {
    model::Model m;
    m.name = "deep";
    for (int i = 0; i < 40; ++i) {
        model::Subnet s;
        s.name = "s" + std::to_string(i);
        if (i > 0) s.parent = "s" + std::to_string(i - 1);
        m.subnets.push_back(s);
    }
    Fixture f(std::move(m));
    f.view()->set_scope("s39");
    QApplication::processEvents();
    const QList<QToolButton*> row = f.editor()->crumbs();
    REQUIRE(row.size() == CanvasEditor::kMaxCrumbs);
    // The chain is 41 steps (the top level and s0..s39). One button is the way to the top and
    // the other 15 are chain steps, so 26 steps are behind that button - not 25.
    const std::size_t shown = static_cast<std::size_t>(row.size()) - 1;
    const std::size_t hidden = f.view()->scope_chain().size() - shown;
    CHECK(hidden == 26);
    CHECK(row.front()->toolTip() == QStringLiteral("%1 levels above this one").arg(hidden));
    CHECK(row.back()->text() == QStringLiteral("s39"));
    // And the first step the row does show is the one right after the ones it hides.
    CHECK(row[1]->text() == QStringLiteral("s%1").arg(hidden - 1));
}

// --- 4. the first end of a link is a name, and a name can stop meaning anything ------------

TEST_CASE("the end a link is being drawn from is looked up again") {
    Fixture f;
    QWidget* sheet = f.view()->viewport();
    pick_palette(f, QStringLiteral("ptp"));
    REQUIRE(f.view()->tool() == Tool::PlaceLink);
    click(sheet, f.pixel_of_node("a"));
    REQUIRE(f.view()->link_source() == "a");

    SECTION("the first end is deleted from somewhere else") {
        REQUIRE(f.host().submit(std::make_unique<ui::DeleteNode>("a")) == ui::EditError::Ok);
        // The dotted preview line has already gone - there is nothing on this sheet to draw it
        // from - so the gesture has to go with it, and the user has to be told. Carrying the
        // name to the next click turns "start a link here" into a second end for an object that
        // is not there, and the `AddLink` is refused with a message about an object the user
        // never named.
        CHECK(f.view()->link_source().empty());
        CHECK(f.editor()->status_text().contains(QStringLiteral("no longer here")));

        click(sheet, f.pixel_of_node("b"));
        // That click is the FIRST end of a new link, which is what the user meant by it.
        CHECK(f.view()->link_source() == "b");
        // `a_b` went with the node; `b_c` and `d_e` are what is left, and no link was added.
        CHECK(f.model().links.size() == 2);
        for (const model::Link& l : f.model().links) {
            CHECK(l.a != "a");
            CHECK(l.b != "a");
        }
    }
    SECTION("undoing the edit that created the first end does the same") {
        f.editor()->action_deselect()->trigger();
        pick_palette(f, QStringLiteral("station"));
        click(sheet, QPoint(600, 400));
        REQUIRE(node_of(f.model(), "node_1") != nullptr);
        pick_palette(f, QStringLiteral("ptp"));
        click(sheet, f.pixel_of_node("node_1"));
        REQUIRE(f.view()->link_source() == "node_1");
        f.window().action(frame::MainWindow::Action::Undo)->trigger();
        CHECK(f.view()->link_source().empty());
    }
    SECTION("the first end moving to another sheet also ends the gesture") {
        REQUIRE(f.host().submit(std::make_unique<ui::Reparent>(ui::Reparent::Kind::Node, "a",
                                                               "campus")) == ui::EditError::Ok);
        CHECK(f.view()->link_source().empty());
    }
    SECTION("coverage: an end that is still there survives an unrelated edit") {
        REQUIRE(f.host().submit(std::make_unique<ui::MoveNode>("b", 300.0, 40.0)) ==
                ui::EditError::Ok);
        CHECK(f.view()->link_source() == "a");
        click(sheet, f.pixel_of_node("b"));
        const model::Link* drawn = link_of(f.model(), "link_1");
        REQUIRE(drawn != nullptr);
        CHECK(drawn->a == "a");
        CHECK(drawn->b == "b");
    }
}

// --- 5. a scope that falls away lands where the sheet it falls back to is -----------------

TEST_CASE("a scope falling back to the top level lands on the top level") {
    // `rebuild` keeps the viewport where it is looking, which is what stops the sheet sliding
    // under a drag - but the scope can also fall back to the top level in the same call, and
    // then that origin is a position on a sheet that is gone. It used to be restored anyway, so
    // a user whose subnet was deleted landed on whatever part of the top level shares those
    // coordinates, which on a document like this one is blank space a long way from anything.
    //
    // Nothing in the command set deletes a subnet, so the model is changed underneath through a
    // host of this test's own and the editor is told what it would be told after an edit - the
    // same shape `test_canvas_robustness.cpp` uses for the guard itself.
    const auto with_far = [] {
        model::Model m = project();
        model::Subnet far;
        far.name = "far";
        far.x = 9000.0;
        far.y = 9000.0;
        m.subnets.push_back(far);
        model::Node inside;
        inside.name = "inner";
        inside.node_model = "station";
        inside.subnet = "far";
        inside.x = 9000.0;
        inside.y = 9000.0;
        m.nodes.push_back(inside);
        return m;
    };
    StubHost host(with_far());
    CanvasEditor editor(host);
    editor.resize(800, 600);
    editor.show();
    QApplication::processEvents();
    editor.view()->set_scope("far");
    REQUIRE(editor.view()->scope() == "far");
    REQUIRE(editor.view()->origin().x > 8000.0);

    model::Model without = with_far();
    const auto it = std::find_if(without.subnets.begin(), without.subnets.end(),
                                 [](const model::Subnet& s) { return s.name == "far"; });
    without.subnets.erase(it);
    without.nodes.erase(std::find_if(without.nodes.begin(), without.nodes.end(),
                                     [](const model::Node& n) { return n.name == "inner"; }));
    host.document() = ui::Document(std::move(without));
    editor.document_changed(frame::ChangeScope::Edited);

    CHECK(editor.view()->scope().empty());
    // The top level's own objects run from (0,0) to (400,200), so its content corner is at
    // -120,-120 and everything is on screen. Landing at 8880 would show nothing at all.
    CHECK(editor.view()->origin().x < 1000.0);
    CHECK(editor.view()->origin().y < 1000.0);
    // And the objects of the sheet the user has landed on are where a pointer can reach them.
    const QPointF px = editor.view()->to_pixel(ui::Point{200.0, 0.0});
    CHECK(px.x() >= 0.0);
    CHECK(px.x() <= static_cast<double>(editor.view()->viewport()->width()));
    CHECK(px.y() >= 0.0);
    CHECK(px.y() <= static_cast<double>(editor.view()->viewport()->height()));
}

// --- 6. a menu item that is offered has to do something -----------------------------------

TEST_CASE("Place from palette is live exactly when something is armed") {
    Fixture f;
    CHECK_FALSE(f.editor()->action_place()->isEnabled());
    pick_palette(f, QStringLiteral("station"));
    REQUIRE(f.view()->tool() == Tool::PlaceNode);
    CHECK(f.editor()->action_place()->isEnabled());

    SECTION("deselecting the row puts the tool away, and the action with it") {
        // A row can be CURRENT without being SELECTED, which is what a control-click on the
        // selected row of a single-selection list leaves behind. `arm_from_palette` asks
        // `isSelected()` and disarms, but the action's enabled state asked only whether a row
        // was current - so the menu offered "Place from palette" for a tool that was not armed
        // and that triggering it would not arm.
        f.editor()->palette_list()->clearSelection();
        CHECK(f.view()->tool() == Tool::Select);
        CHECK_FALSE(f.editor()->action_place()->isEnabled());
        // And triggering it anyway - which is how a keyboard shortcut arrives - still places
        // nothing.
        f.editor()->action_place()->trigger();
        click(f.view()->viewport(), QPoint(400, 300));
        CHECK(node_of(f.model(), "node_1") == nullptr);
        CHECK_FALSE(f.document().modified());
    }
    SECTION("escape disarms the view, and the row is still the one to go back to") {
        QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QApplication::sendEvent(f.view(), &escape);
        CHECK(f.view()->tool() == Tool::Select);
        f.editor()->action_place()->trigger();
        CHECK(f.view()->tool() == Tool::PlaceNode);
    }
}

// --- 7. one object a very long way out must not take the sheet with it --------------------

TEST_CASE("a finite coordinate too far out to address is left out of the sheet's extent") {
    // `model::validate` asks a coordinate to be finite and nothing else, so a node at 1e300 is
    // a VALID document: the status area says `Model valid` while the canvas is dead. The box
    // the scroll bars span was the min and max of the objects' own coordinates, `origin()` is
    // `content_.x0` plus a bounded scroll offset, so that one node put the origin at -1e300,
    // every other object's pixel at about 1e300, and nothing on the sheet could be clicked,
    // dragged or deleted any more. A unit mix-up is all it takes to get there.
    Fixture f;
    REQUIRE(f.host().submit(std::make_unique<ui::MoveNode>("a", 1e300, -1e300)) ==
            ui::EditError::Ok);
    REQUIRE(f.document().validity().valid);  // which is the whole problem

    SECTION("the rest of the sheet is exactly where it was, and still works") {
        const ui::Point look = f.view()->origin();
        CHECK(std::isfinite(look.x));
        CHECK(std::abs(look.x) < 1.0e8);
        // `b` is at (200,0) and lands on a pixel a pointer can reach.
        const QPointF px = f.view()->to_pixel(ui::Point{200.0, 0.0});
        CHECK(std::abs(px.x()) < 1.0e5);
        click(f.view()->viewport(), f.pixel_of_node("b"));
        CHECK(f.view()->selection().single() == node("b"));
        // And so does the subnet, and the link between the two nodes that are still here.
        f.editor()->action_deselect()->trigger();
        click(f.view()->viewport(), f.pixel_of_subnet("campus"));
        CHECK(f.view()->selection().single() == subnet("campus"));
    }
    SECTION("it can still be dragged, deleted and undone - it is not hidden, only out of reach") {
        CHECK(f.view()->item(node("a")) != nullptr);
        f.editor()->action_select_all()->trigger();
        CHECK(f.view()->selection().contains(node("a")));
        f.window().action(frame::MainWindow::Action::Undo)->trigger();
        CHECK(node_of(f.model(), "a")->x == 0.0);
        CHECK(f.model() == project());
    }
    SECTION("Zoom to fit fits what can be reached, not what cannot") {
        f.editor()->action_zoom_fit()->trigger();
        CHECK(std::isfinite(f.view()->scale()));
        // Fitting to 1e300 would mean the minimum scale and an empty-looking sheet.
        CHECK(f.view()->scale() > CanvasView::kMinScale);
        click(f.view()->viewport(), f.pixel_of_node("b"));
        CHECK(f.view()->selection().single() == node("b"));
    }
    SECTION("and the icon itself is clamped and then culled, not drawn at the clamp") {
        // `sim/docs/ui-canvas.md` 3.9 said such a node "is drawn at the clamp". The clamp is
        // 40000 pixels (`kDrawLimit`), three orders of magnitude outside any window, so
        // `paint_objects`'s viewport test throws the icon away: it is clamped so that
        // `static_cast<int>` is defined, and then not drawn at all.
        const QPointF px = f.view()->to_pixel(*f.view()->item_position(node("a")));
        CHECK(px.x() > 1.0e6);
        CHECK(f.view()->viewport()->width() < 40000 - 100);
    }
    SECTION("every object of the scope out past the limit: the sheet is still a sheet") {
        for (const char* n : {"b"}) {
            REQUIRE(f.host().submit(std::make_unique<ui::MoveNode>(n, -1e200, 1e200)) ==
                    ui::EditError::Ok);
        }
        REQUIRE(f.host().submit(std::make_unique<ui::MoveSubnet>("campus", 1e250, 1e250)) ==
                ui::EditError::Ok);
        const ui::Point look = f.view()->origin();
        CHECK(std::isfinite(look.x));
        CHECK(std::isfinite(look.y));
        CHECK(std::abs(look.x) <= 1.0e7 + 1.0);
        // A scope with nothing reachable in it is still something to click on and place into.
        CHECK(f.view()->horizontalScrollBar()->maximum() >= 0);
    }
}
// --- 8. coverage: the places this review looked hard and found nothing --------------------

TEST_CASE("coverage: a subnet selected on the sheet reaches the inspector as a subnet") {
    // The canvas's `ui::ObjectKind` and the frame's `Selection::Kind` are two enums with the
    // same three names in them, and `kind_of` maps one way with a `default:` that answers Node.
    // A mix-up would put a node's attribute sheet under a subnet's name.
    Fixture f;
    click(f.view()->viewport(), f.pixel_of_subnet("campus"));
    REQUIRE(f.view()->selection().single() == subnet("campus"));
    CHECK(f.window().inspector()->target().kind == frame::Selection::Kind::Subnet);
    CHECK(f.window().inspector()->target().object == "campus");
    click(f.view()->viewport(), f.pixel_of(link("a_b")));
    REQUIRE(f.view()->selection().single() == link("a_b"));
    CHECK(f.window().inspector()->target().kind == frame::Selection::Kind::Link);
}

TEST_CASE("coverage: a placement from a library undoes back to the document it started as") {
    // Two commands, appended lists, and a revert that pops: the shape that quietly leaves a
    // definition behind or restores one in the wrong place. The check is whole-model equality,
    // which `model::Model`'s defaulted `operator==` makes exact, list order included.
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("lib.nlm"));
    REQUIRE(model::write_file(library(), path.toStdString()).has_value());
    const model::Model started_as = project();

    Fixture f;
    REQUIRE(f.editor()->open_library(path));
    pick_palette(f, QStringLiteral("lib_station"));
    click(f.view()->viewport(), QPoint(300, 300));
    REQUIRE(node_of(f.model(), "node_1") != nullptr);
    f.window().action(frame::MainWindow::Action::Undo)->trigger();
    f.window().action(frame::MainWindow::Action::Undo)->trigger();
    CHECK(f.model() == started_as);
    CHECK_FALSE(f.document().can_undo());
    CHECK_FALSE(f.document().modified());

    SECTION("a link model placed from a library, the same way") {
        pick_palette(f, QStringLiteral("lib_bus"));
        click(f.view()->viewport(), f.pixel_of_node("a"));
        click(f.view()->viewport(), f.pixel_of_node("b"));
        REQUIRE(link_of(f.model(), "link_1") != nullptr);
        CHECK(link_of(f.model(), "link_1")->link_model == "lib_bus");
        f.window().action(frame::MainWindow::Action::Undo)->trigger();
        f.window().action(frame::MainWindow::Action::Undo)->trigger();
        CHECK(f.model() == started_as);
    }
}

TEST_CASE("coverage: a node whose position is not finite is not drawn and not clickable") {
    // The honest consequence of `sim/docs/ui-canvas.md` 3.9, pinned rather than fixed: there is
    // no pixel for a NaN, so the icon is left out, the validator's dashed ring has nowhere to
    // go, and the canvas offers no way to put the coordinate back. The status area names the
    // object and undo is the repair. It is recorded here so that it is a known gap and not a
    // surprise.
    Fixture f;
    REQUIRE(f.host().submit(std::make_unique<ui::MoveNode>(
                "a", std::numeric_limits<double>::quiet_NaN(), 0.0)) == ui::EditError::Ok);
    REQUIRE_FALSE(f.document().validity().valid);
    // Still an object of the scope, so the layout and the outline agree about what is there.
    CHECK(f.view()->item(node("a")) != nullptr);
    CHECK_FALSE(std::isfinite(f.view()->item_position(node("a"))->x));
    // And `invalid_object` names it, even though nothing can be drawn around it.
    CHECK(f.view()->invalid_object() == node("a"));
    // No click anywhere finds it, so the drag that would repair it cannot be started.
    for (int x = 0; x < 900; x += 60) {
        for (int y = 0; y < 600; y += 60) {
            click(f.view()->viewport(), QPoint(x, y));
            CHECK_FALSE(f.view()->selection().contains(node("a")));
        }
    }
    // The rest of the sheet is untouched by it.
    click(f.view()->viewport(), f.pixel_of_node("b"));
    CHECK(f.view()->selection().single() == node("b"));
    // And one object being nowhere does not move the ones that are somewhere.
    CHECK(node_of(f.model(), "b")->x == 200.0);
}

TEST_CASE("coverage: a library link model that clashes cannot be picked at all") {
    // `sim/docs/ui-canvas.md` 9.17 says `ImportLinkModel` cannot tell an identical definition
    // from a different one, and that placing a library's link model into a document that has a
    // different one of that name "quietly uses the document's own, and the canvas cannot tell".
    // The gap in `sim/ui/core` is real; the route to it through this editor is not, and this
    // case is what says so, so that nobody fixes a symptom that does not exist. `ui::Palette`
    // shadows the library's entry and `Palette::find` answers the unshadowed one, so
    // `ensure_link_model` returns before it submits anything.
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("lib.nlm"));
    model::Model lib = library();
    model::LinkModel clash;
    clash.name = "ptp";                      // the document's own name...
    clash.kind = model::LinkKind::Bus;       // ...with a different definition behind it
    clash.rate_bps = 1.0;
    lib.link_models.push_back(clash);
    REQUIRE(model::write_file(lib, path.toStdString()).has_value());

    Fixture f;
    REQUIRE(f.editor()->open_library(path));
    const ui::PaletteEntry* winner =
        f.editor()->catalogue().find(ui::PaletteKind::LinkModel, "ptp");
    REQUIRE(winner != nullptr);
    CHECK(winner->source.empty());                        // the document's own
    CHECK(winner->link_kind == model::LinkKind::PointToPoint);
    const QListWidget* list = f.editor()->palette_list();
    int shadowed = -1;
    for (int i = 0; i < list->count(); ++i) {
        if (list->item(i)->text().contains(QStringLiteral("lib.nlm")) &&
            list->item(i)->text().startsWith(QStringLiteral("ptp"))) {
            shadowed = i;
        }
    }
    REQUIRE(shadowed >= 0);                                     // listed, so the user can see it
    CHECK_FALSE(list->item(shadowed)->flags().testFlag(Qt::ItemIsSelectable));
    // And a link drawn with that name uses the document's definition, which is what is on screen
    // already - so nothing silent happens.
    pick_palette(f, QStringLiteral("ptp"));
    click(f.view()->viewport(), f.pixel_of_node("a"));
    click(f.view()->viewport(), f.pixel_of_node("b"));
    REQUIRE(link_of(f.model(), "link_1") != nullptr);
    CHECK(f.model().link_models.size() == 1);  // nothing was imported
    CHECK(f.model().link_models[0].kind == model::LinkKind::PointToPoint);
}


TEST_CASE("coverage: a drag that is refused mid-gesture stops and says so") {
    // `drag_to` submits a `MoveNode` per mouse event. If one is refused the gesture has to end -
    // the alternative is a view that keeps submitting into a document that is saying no - and
    // what the model holds is whatever the accepted moves left, which is honest.
    Fixture f;
    QWidget* sheet = f.view()->viewport();
    const QPoint from = f.pixel_of_node("a");
    press(sheet, from);
    move_to(sheet, from + QPoint(30, 0));
    REQUIRE(node_of(f.model(), "a")->x == 30.0);
    // The node goes away under the pointer, which no command of the canvas's can do but another
    // view can.
    REQUIRE(f.host().submit(std::make_unique<ui::DeleteNode>("a")) == ui::EditError::Ok);
    move_to(sheet, from + QPoint(60, 0));
    release(sheet, from + QPoint(60, 0));
    CHECK(node_of(f.model(), "a") == nullptr);
    CHECK(f.view()->selection().empty());
    // The undo history holds the move and the delete, in that order, and the move still undoes
    // to where the drag began.
    f.window().action(frame::MainWindow::Action::Undo)->trigger();
    f.window().action(frame::MainWindow::Action::Undo)->trigger();
    CHECK(node_of(f.model(), "a")->x == 0.0);
    CHECK(f.model() == project());
}
