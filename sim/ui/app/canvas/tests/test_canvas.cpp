// What the canvas DRAWS, where it draws it, and the edits a palette click makes.
//
// Every case here goes through the real widgets and the real command set: a model is loaded into
// a `FrameHost`, the editor is added to a `MainWindow`, and what the test asserts afterwards is
// the model, the undo history and what the frame's own inspector is showing.
#include "canvas_fixture.hpp"

#include <QFile>
#include <QListWidget>
#include <QTemporaryDir>
#include <QToolButton>
#include <algorithm>

#include "netlab/model/io.hpp"
#include "netlab/ui/frame/inspector.hpp"

using namespace netlab;
using namespace netlab::ui::canvas;
using namespace netlab::ui::canvas::test;
using netlab::ui::ObjectKind;
using netlab::ui::ObjectRef;

namespace {

ObjectRef node(std::string name) { return ObjectRef{ObjectKind::Node, std::move(name)}; }
ObjectRef link(std::string name) { return ObjectRef{ObjectKind::Link, std::move(name)}; }
ObjectRef subnet(std::string name) { return ObjectRef{ObjectKind::Subnet, std::move(name)}; }

std::vector<ObjectRef> drawn(const CanvasView& v) {
    std::vector<ObjectRef> out;
    for (const ui::ScopeItem& i : v.items()) out.push_back(i.ref);
    return out;
}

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

TEST_CASE("the canvas draws the objects of its scope, and the geometry is the model's") {
    Fixture f;
    REQUIRE(f.view()->viewport()->width() >= 500);
    REQUIRE(f.view()->viewport()->height() >= 350);

    SECTION("the top level") {
        // `d_e` is internal to floor1 and is drawn when the user descends, not here.
        CHECK(drawn(*f.view()) == std::vector<ObjectRef>{node("a"), node("b"), link("a_b"),
                                                        link("b_c"), subnet("campus")});
        // And it is exactly what the layer below says is in this scope: there is no second
        // geometry here to disagree with it.
        CHECK(drawn(*f.view()) == ui::objects_of_scope(f.model(), ""));
    }
    SECTION("inside a subnet") {
        f.view()->set_scope("campus");
        CHECK(drawn(*f.view()) == std::vector<ObjectRef>{node("c"), subnet("floor1")});
        f.view()->set_scope("floor1");
        CHECK(drawn(*f.view()) == std::vector<ObjectRef>{node("d"), node("e"), link("d_e")});
    }
    SECTION("a link whose far end is inside a subnet is drawn to the subnet's icon") {
        const ui::ScopeItem* i = f.view()->item(link("b_c"));
        REQUIRE(i != nullptr);
        CHECK(i->a == ui::Point{200.0, 0.0});    // b, which is at the top level
        CHECK(i->b == ui::Point{400.0, 200.0});  // the campus icon, not c's own (40,40)
        // The midpoint is on the line that is drawn, which is what the hit test measures
        // against: a click where the canvas reports the link is a click on the link.
        CHECK(i->at == ui::Point{300.0, 100.0});
        click(f.view()->viewport(), f.pixel_of(link("b_c")));
        CHECK(f.view()->selection().single() == link("b_c"));
    }
    SECTION("a model coordinate and a pixel are the same point both ways round") {
        const QPoint px = f.pixel_of_node("b");
        const ui::Point back = f.view()->to_model(QPointF(px));
        CHECK(std::abs(back.x - 200.0) < 1.0);
        CHECK(std::abs(back.y - 0.0) < 1.0);
    }
}

TEST_CASE("navigating into a subnet and back out") {
    Fixture f;
    CHECK(f.editor()->scope_text() == "Top");
    CHECK_FALSE(f.editor()->action_up()->isEnabled());

    double_click(f.view()->viewport(), f.pixel_of_subnet("campus"));
    CHECK(f.view()->scope() == "campus");
    CHECK(f.editor()->scope_text() == "Top > campus");
    CHECK(f.editor()->action_up()->isEnabled());
    // A breadcrumb step per level, each one a way back.
    CHECK(f.editor()->crumbs().size() == 2);

    double_click(f.view()->viewport(), f.pixel_of_subnet("floor1"));
    CHECK(f.view()->scope() == "floor1");
    CHECK(f.editor()->scope_text() == "Top > campus > floor1");

    SECTION("up one level at a time") {
        f.editor()->action_up()->trigger();
        CHECK(f.view()->scope() == "campus");
        f.editor()->action_up()->trigger();
        CHECK(f.view()->scope().empty());
        CHECK_FALSE(f.editor()->action_up()->isEnabled());
    }
    SECTION("a breadcrumb button goes straight there") {
        const QList<QToolButton*> crumbs = f.editor()->crumbs();
        REQUIRE(crumbs.size() == 3);
        crumbs.front()->click();  // "Top"
        CHECK(f.view()->scope().empty());
    }
    SECTION("the selection does not come with you") {
        click(f.view()->viewport(), f.pixel_of_node("d"));
        REQUIRE(f.view()->selection().single() == node("d"));
        f.editor()->action_up()->trigger();
        CHECK(f.view()->selection().empty());
        // And the inspector follows, rather than being left showing an object this sheet does
        // not draw.
        CHECK(f.window().inspector()->target().empty());
    }
    SECTION("the subnet action descends from a selection as well as from a double click") {
        f.editor()->action_up()->trigger();  // back to campus
        click(f.view()->viewport(), f.pixel_of_subnet("floor1"));
        REQUIRE(f.editor()->action_enter()->isEnabled());
        f.editor()->action_enter()->trigger();
        CHECK(f.view()->scope() == "floor1");
    }
}

TEST_CASE("a selection reaches the frame's inspector") {
    Fixture f;
    click(f.view()->viewport(), f.pixel_of_node("a"));
    REQUIRE(f.view()->selection().single() == node("a"));
    // The canvas reports a selection and gets a property sheet for free; it builds none itself.
    CHECK(f.window().inspector()->target().object == "a");
    CHECK(f.window().inspector()->rows().contains(QStringLiteral("mtu")));

    SECTION("two objects selected is no single object, so the sheet lets go") {
        click(f.view()->viewport(), f.pixel_of_node("b"), Qt::ShiftModifier);
        REQUIRE(f.view()->selection().size() == 2);
        // `ui::Selection::single()` is the question a property sheet asks, and a sheet-wide
        // selection has no one attribute list to show.
        CHECK(f.window().inspector()->target().empty());
    }
    SECTION("and a link is a target too, with the link model's attributes") {
        click(f.view()->viewport(), f.pixel_of(link("a_b")));
        REQUIRE(f.view()->selection().single() == link("a_b"));
        CHECK(f.window().inspector()->target().kind == frame::Selection::Kind::Link);
    }
}

TEST_CASE("placing a node from the palette") {
    Fixture f;
    pick_palette(f, QStringLiteral("station"));
    CHECK(f.view()->tool() == Tool::PlaceNode);

    const QPoint where(300, 260);
    const ui::Point expect = f.view()->to_model(QPointF(where));
    click(f.view()->viewport(), where);

    const model::Node* placed = node_of(f.model(), "node_1");
    REQUIRE(placed != nullptr);
    CHECK(placed->node_model == "station");
    CHECK(placed->subnet.empty());
    CHECK(placed->x == expect.x);
    CHECK(placed->y == expect.y);
    CHECK(f.document().modified());
    // One edit, and it is the one the undo menu will offer.
    CHECK(f.document().undo_text() == "add node_1");
    // What was just placed is what is selected, so the inspector is already on it.
    CHECK(f.view()->selection().single() == node("node_1"));

    SECTION("a second one gets a name of its own") {
        click(f.view()->viewport(), QPoint(where.x() + 60, where.y()));
        CHECK(node_of(f.model(), "node_2") != nullptr);
    }
    SECTION("placed inside the scope the user is looking at") {
        f.view()->set_scope("floor1");
        pick_palette(f, QStringLiteral("router"));
        click(f.view()->viewport(), QPoint(200, 200));
        const model::Node* inner = node_of(f.model(), "node_2");
        REQUIRE(inner != nullptr);
        CHECK(inner->subnet == "floor1");
        CHECK(inner->node_model == "router");
        // And it is drawn on this sheet and not on the one above.
        CHECK(f.view()->item(node("node_2")) != nullptr);
        f.view()->set_scope("");
        CHECK(f.view()->item(node("node_2")) == nullptr);
    }
    SECTION("undo takes it away again") {
        f.window().action(frame::MainWindow::Action::Undo)->trigger();
        CHECK(node_of(f.model(), "node_1") == nullptr);
        CHECK(f.view()->item(node("node_1")) == nullptr);
        CHECK(f.view()->selection().empty());
    }
    SECTION("escape puts the tool away") {
        QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QApplication::sendEvent(f.view(), &escape);
        CHECK(f.view()->tool() == Tool::Select);
        click(f.view()->viewport(), QPoint(500, 300));
        CHECK(node_of(f.model(), "node_2") == nullptr);  // a click is a click again
    }
}

TEST_CASE("placing from a library brings the definition with it") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("lib.nlm"));
    REQUIRE(model::write_file(library(), path.toStdString()).has_value());

    Fixture f;
    REQUIRE(f.editor()->open_library(path));
    // The palette shows it, with the library it came out of named.
    REQUIRE(palette_row(f.editor()->palette_list(), QStringLiteral("lib_station")) >= 0);

    pick_palette(f, QStringLiteral("lib_station"));
    click(f.view()->viewport(), QPoint(260, 300));

    // The document must stand on its own afterwards: the node model AND the process model its
    // module runs are in it, so what is saved is what the simulator can run.
    const model::Node* placed = node_of(f.model(), "node_1");
    REQUIRE(placed != nullptr);
    CHECK(placed->node_model == "lib_station");
    CHECK(std::any_of(f.model().node_models.begin(), f.model().node_models.end(),
                      [](const model::NodeModel& nm) { return nm.name == "lib_station"; }));
    CHECK(std::any_of(f.model().process_models.begin(), f.model().process_models.end(),
                      [](const model::ProcessModel& pm) { return pm.name == "lib_proc"; }));
    CHECK(f.document().validity().valid);

    SECTION("the import and the placement are two undo steps, and both come back") {
        CHECK(f.document().undo_text() == "add node_1");
        f.window().action(frame::MainWindow::Action::Undo)->trigger();
        CHECK(node_of(f.model(), "node_1") == nullptr);
        f.window().action(frame::MainWindow::Action::Undo)->trigger();
        CHECK_FALSE(std::any_of(f.model().node_models.begin(), f.model().node_models.end(),
                                [](const model::NodeModel& nm) {
                                    return nm.name == "lib_station";
                                }));
        CHECK_FALSE(f.document().can_undo());
    }
    SECTION("a second one does not import it twice") {
        const std::size_t models = f.model().node_models.size();
        click(f.view()->viewport(), QPoint(320, 300));
        REQUIRE(node_of(f.model(), "node_2") != nullptr);
        CHECK(f.model().node_models.size() == models);
    }
    SECTION("a file that is not a model is refused, and says so") {
        const QString junk = dir.filePath(QStringLiteral("junk.nlm"));
        QFile out(junk);
        REQUIRE(out.open(QIODevice::WriteOnly));
        out.write("this is not a model", 19);
        out.close();
        CHECK_FALSE(f.editor()->open_library(junk));
        CHECK(f.editor()->status_text().contains(QStringLiteral("could not be opened")));
    }
}

TEST_CASE("drawing a link from the palette") {
    Fixture f;
    pick_palette(f, QStringLiteral("ptp"));
    CHECK(f.view()->tool() == Tool::PlaceLink);

    SECTION("two nodes, in two clicks") {
        click(f.view()->viewport(), f.pixel_of_node("a"));
        CHECK(f.view()->link_source() == "a");
        click(f.view()->viewport(), f.pixel_of_node("b"));
        const model::Link* drawn_link = link_of(f.model(), "link_1");
        REQUIRE(drawn_link != nullptr);
        CHECK(drawn_link->a == "a");
        CHECK(drawn_link->b == "b");
        CHECK(drawn_link->link_model == "ptp");
        CHECK(f.view()->link_source().empty());  // ready for the next one
        CHECK(f.document().validity().valid);
    }
    SECTION("a subnet icon is not an endpoint, and the message says what to do") {
        click(f.view()->viewport(), f.pixel_of_node("a"));
        click(f.view()->viewport(), f.pixel_of_subnet("campus"));
        CHECK(link_of(f.model(), "link_1") == nullptr);
        CHECK(f.editor()->status_text().contains(QStringLiteral("open 'campus'")));
        CHECK(f.view()->link_source() == "a");  // the first end is still held
    }
    SECTION("a link cannot end where it starts") {
        click(f.view()->viewport(), f.pixel_of_node("a"));
        click(f.view()->viewport(), f.pixel_of_node("a"));
        CHECK(link_of(f.model(), "link_1") == nullptr);
        CHECK(f.editor()->status_text().contains(QStringLiteral("cannot end where it starts")));
    }
    SECTION("empty space is not an endpoint either") {
        click(f.view()->viewport(), QPoint(10, 500));
        CHECK(f.view()->link_source().empty());
        CHECK(f.editor()->status_text().contains(QStringLiteral("has to end on a node")));
    }
}

TEST_CASE("deleting a selection") {
    Fixture f;

    SECTION("a node takes the links that ended on it") {
        click(f.view()->viewport(), f.pixel_of_node("b"));
        f.editor()->action_delete()->trigger();
        CHECK(node_of(f.model(), "b") == nullptr);
        CHECK(link_of(f.model(), "a_b") == nullptr);  // both of b's links went with it
        CHECK(link_of(f.model(), "b_c") == nullptr);
        CHECK(f.view()->selection().empty());
        CHECK(drawn(*f.view()) == std::vector<ObjectRef>{node("a"), subnet("campus")});
        f.window().action(frame::MainWindow::Action::Undo)->trigger();
        CHECK(f.model() == project());  // every list back in the order it held
    }
    SECTION("several objects are ONE edit, and one undo brings all of them back") {
        f.editor()->action_select_all()->trigger();
        REQUIRE(f.view()->selection().size() == 5);
        f.editor()->action_delete()->trigger();
        CHECK(f.model().nodes.size() == 3);  // a and b went; c, d and e are inside subnets
        CHECK(f.model().links.size() == 1);  // only d_e, inside floor1
        // One command for the whole selection: one notification to every editor instead of one
        // per object, which is what a sheet-sized delete used to cost (sim/docs/ui-canvas.md 8),
        // and one undo entry, which is what a user means by "undo that delete".
        CHECK(f.document().undo_text() == "delete 4 objects");
        CHECK(f.editor()->status_text().contains(QStringLiteral("deleted 2 node(s)")));
        // The subnet is in the selection and cannot go: `sim/ui/core` has no DeleteSubnet, and
        // what happens to what is inside one is a product decision this editor does not make.
        CHECK(subnet_of(f.model(), "campus") != nullptr);
        CHECK(f.editor()->status_text().contains(QStringLiteral("subnet cannot be deleted")));

        f.window().action(frame::MainWindow::Action::Undo)->trigger();
        CHECK(f.model() == project());  // every list back in the order it held
        CHECK_FALSE(f.document().can_undo());
    }
    SECTION("nothing selected is not an edit") {
        // The action is not offered at all with nothing selected, which is the first line of
        // defence; the handler's own guard is the second, and triggering a disabled action is
        // how a keyboard shortcut would arrive.
        CHECK_FALSE(f.editor()->action_delete()->isEnabled());
        f.editor()->action_delete()->trigger();
        CHECK_FALSE(f.document().modified());
        CHECK_FALSE(f.document().can_undo());
    }
    SECTION("the action is live only when something is selected") {
        CHECK_FALSE(f.editor()->action_delete()->isEnabled());
        click(f.view()->viewport(), f.pixel_of_node("a"));
        CHECK(f.editor()->action_delete()->isEnabled());
        f.editor()->action_deselect()->trigger();
        CHECK_FALSE(f.editor()->action_delete()->isEnabled());
    }
}

TEST_CASE("a new subnet, and a node inside it") {
    Fixture f;
    f.editor()->action_new_subnet()->trigger();
    const model::Subnet* made = subnet_of(f.model(), "subnet_1");
    REQUIRE(made != nullptr);
    CHECK(made->parent.empty());
    CHECK(f.view()->item(subnet("subnet_1")) != nullptr);

    f.view()->set_scope("subnet_1");
    pick_palette(f, QStringLiteral("station"));
    click(f.view()->viewport(), QPoint(200, 200));
    REQUIRE(node_of(f.model(), "node_1") != nullptr);
    CHECK(node_of(f.model(), "node_1")->subnet == "subnet_1");

    SECTION("a subnet inside a subnet") {
        f.editor()->action_new_subnet()->trigger();
        const model::Subnet* inner = subnet_of(f.model(), "subnet_2");
        REQUIRE(inner != nullptr);
        CHECK(inner->parent == "subnet_1");
        CHECK(f.document().validity().valid);
    }
}

TEST_CASE("the palette offers what the document and the libraries define") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("lib.nlm"));
    // A library that defines a `station` of its own, which the document's own must win.
    model::Model lib = library();
    model::NodeModel clash;
    clash.name = "station";
    clash.description = "the library's own, which must not be the one placed";
    lib.node_models.push_back(clash);
    REQUIRE(model::write_file(lib, path.toStdString()).has_value());

    Fixture f;
    REQUIRE(f.editor()->open_library(path));
    const ui::PaletteEntry* winner =
        f.editor()->catalogue().find(ui::PaletteKind::NodeModel, "station");
    REQUIRE(winner != nullptr);
    // The document's own definition wins, which is `ui::Palette`'s rule and not this editor's.
    CHECK(winner->source.empty());
    // The loser is still listed, so the user can see that two definitions of that name exist -
    // and it cannot be picked by mistake.
    const int shadow = [&] {
        const QListWidget* list = f.editor()->palette_list();
        for (int i = 0; i < list->count(); ++i) {
            if (list->item(i)->text().contains(QStringLiteral("lib.nlm")) &&
                list->item(i)->text().startsWith(QStringLiteral("station"))) {
                return i;
            }
        }
        return -1;
    }();
    REQUIRE(shadow >= 0);
    CHECK_FALSE(f.editor()->palette_list()->item(shadow)->flags().testFlag(Qt::ItemIsSelectable));
}
