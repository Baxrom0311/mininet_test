// What these two editors do with a document they should never have been given, and with the
// document moving underneath them.
//
// The standing rule of this layer is that `ui::Document` holds whatever it is handed: a model is
// allowed to be invalid while it is being built, and the validator's complaint is a label in the
// status area rather than a refusal. So every shape the validator REFUSES is a shape an editor
// can be holding, and "the validator would not allow that" is never a reason not to cope.
#include <QAction>
#include <QComboBox>
#include <QImage>
#include <QLineEdit>
#include <QPainter>
#include <QScrollBar>
#include <QTableWidget>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <optional>
#include <system_error>
#include <string>
#include <vector>

#include "netlab/model/io.hpp"
#include "netlab/ui/document.hpp"
#include "netlab/ui/node_layout.hpp"
#include "node_fixture.hpp"
#include "qt_events.hpp"

using namespace netlab;
using namespace netlab::ui::node::test;

namespace {

void paint_once(QWidget* w) {
    REQUIRE(w != nullptr);
    QImage image(w->size().isEmpty() ? QSize(400, 300) : w->size(), QImage::Format_ARGB32);
    QPainter p(&image);
    w->render(&p, QPoint(), QRegion(), QWidget::DrawChildren);
}

}  // namespace

TEST_CASE("two modules of one name are both drawn and neither hides the other", "[robust]") {
    // A duplicate name is a document `model::validate` refuses; the file format can carry it and
    // `ui::Document` holds it.
    model::Model m = project();
    m.node_models.front().modules.push_back(module_of("mac", model::ModuleKind::Other));
    Fixture f(std::move(m));
    CHECK_FALSE(f.document().validity().valid);
    const ui::NodeLayout& l = f.diagram()->layout();
    CHECK(l.modules.size() == 7);
    // Each gets a column of its own, so they do not overlap and one cannot swallow the other's
    // clicks. The commands address a module by name and reach the FIRST of them, which is what
    // `detail::ByName`'s stable sort guarantees and what this view's own lookup does too.
    int macs = 0;
    for (const ui::ModuleBox& b : l.modules) {
        if (b.name == "mac") ++macs;
    }
    CHECK(macs == 2);
    paint_once(f.diagram()->viewport());
}

TEST_CASE("a connection with a dangling end is listed, selectable and deletable", "[robust]") {
    model::Model m = project();
    m.node_models.front().connections.push_back(stream("ghost", "mac", 7, "nowhere", 0));
    Fixture f(std::move(m));
    CHECK_FALSE(f.document().validity().valid);
    // In the table, because a connection the user cannot see is one they cannot delete.
    bool listed = false;
    for (int row = 0; row < f.node()->connection_table()->rowCount(); ++row) {
        if (f.node()->connection_table()->item(row, 0)->text() == QStringLiteral("ghost")) {
            listed = true;
            f.node()->connection_table()->selectRow(row);
        }
    }
    CHECK(listed);
    pump();
    // Not drawn: there is nothing to draw it between.
    for (const ui::WireRoute& w : f.diagram()->layout().wires) {
        if (w.name == "ghost") CHECK_FALSE(w.resolved);
    }
    paint_once(f.diagram()->viewport());
    f.node()->action_disconnect()->trigger();
    pump();
    CHECK(connection_in(f.model(), "station", "ghost") == nullptr);
    CHECK(f.document().validity().valid);
}

TEST_CASE("a wire that crosses a box loses the click to the box", "[robust]") {
    // The layout puts the bands in rows, so a wire between two bands that are not adjacent runs
    // across the band between them and may pass over a box there. The boxes are painted LAST,
    // so it reads as passing behind them, and the box wins the hit test - the project canvas's
    // precedence rule (`ui::hit_test_all`). It is a stated rule, not an accident; orthogonal
    // routing is in `sim/docs/ui-node.md` 9.
    Fixture f;
    const ui::NodeLayout& l = f.diagram()->layout();
    const ui::WireRoute* rx_mac = nullptr;
    for (const ui::WireRoute& w : l.wires) {
        if (w.name == "rx_mac") rx_mac = &w;
    }
    REQUIRE(rx_mac != nullptr);
    // Its midpoint is inside `drain`'s box, which sits in the band between them.
    const auto module = ui::module_at(l, rx_mac->via);
    REQUIRE(module.has_value());
    CHECK(*module == "drain");
    click_point(f.diagram()->viewport(), f.diagram()->to_pixel(rx_mac->via).toPoint());
    CHECK(f.diagram()->pick().kind == netlab::ui::node::PickKind::Module);
    CHECK(f.diagram()->pick().name == "drain");
}

TEST_CASE("an empty node model and an empty format are drawn, not crashed on", "[robust]") {
    model::Model m;
    m.name = "bare";
    model::NodeModel nm;
    nm.name = "nothing";
    m.node_models.push_back(nm);
    model::PacketFormat pf;
    pf.name = "nothing";
    m.packet_formats.push_back(pf);
    Fixture f(std::move(m));
    CHECK(f.node()->node_model() == "nothing");
    CHECK(f.diagram()->layout().modules.empty());
    CHECK(f.stack()->layout().fields.empty());
    CHECK(f.packet()->total_text().contains(QStringLiteral("0 bits")));
    paint_once(f.diagram()->viewport());
    paint_once(f.stack()->viewport());
    // Zoom to fit on nothing leaves the view standing.
    f.node()->action_zoom_fit()->trigger();
    pump();
    CHECK(f.diagram()->scale() > 0.0);
}

TEST_CASE("a document with no node models and no formats leaves both editors usable",
          "[robust]") {
    model::Model m;
    m.name = "empty";
    Fixture f(std::move(m));
    CHECK(f.node()->node_model().empty());
    CHECK(f.packet()->packet_format().empty());
    CHECK_FALSE(f.node()->action_add_module()->isEnabled());
    CHECK_FALSE(f.packet()->action_add_field()->isEnabled());
    // Pressing what is off does nothing, and reading the status says why rather than crashing.
    f.node()->action_delete_module()->trigger();
    f.packet()->action_delete_field()->trigger();
    pump();
    paint_once(f.diagram()->viewport());
    paint_once(f.stack()->viewport());
}

TEST_CASE("a name the file format cannot carry is refused in words", "[robust]") {
    Fixture f;
    const model::Model before = f.model();
    // A control character, which `detail::check_name` refuses because the format's own
    // `check_name` does.
    f.node()->new_name_field()->setText(QString::fromUtf8("bad\x01name"));
    f.node()->action_add_module()->trigger();
    pump();
    CHECK(f.model() == before);
    CHECK(f.node()->status_text().contains(QStringLiteral("not a name")));

    // And one that is too long: 257 bytes against `model::kMaxNameLength`.
    f.node()->new_name_field()->setText(QString(257, QLatin1Char('x')));
    f.node()->action_add_module()->trigger();
    pump();
    CHECK(f.model() == before);
    CHECK(f.node()->status_text().contains(QStringLiteral("not a name")));
}

TEST_CASE("a format carrying one that is not there is drawn with no width", "[robust]") {
    model::Model m = project();
    model::PacketFormat pf;
    pf.name = "orphan";
    pf.fields = {int_field("tag", 8), packet_field("inner", "gone")};
    m.packet_formats.push_back(pf);
    Fixture f(std::move(m));
    auto* box = f.packet()->format_box();
    box->setCurrentIndex(box->findText(QStringLiteral("orphan")));
    pump();
    REQUIRE(f.stack()->layout().fields.size() == 2);
    CHECK(f.stack()->layout().fields[1].unresolved);
    CHECK(f.stack()->layout().total.bits == 8);
    paint_once(f.stack()->viewport());
}

TEST_CASE("a long chain of carried formats does not recurse", "[robust]") {
    // The number of formats in a file is bounded only by the file's size, so a chain 4000 long
    // is a document the loader accepts. One stack frame per link in it is not a stack this
    // process has; `ui::format_widths` is iterative and memoised.
    model::Model m;
    m.name = "chain";
    constexpr int kChain = 4000;
    for (int i = 0; i < kChain; ++i) {
        model::PacketFormat pf;
        pf.name = "f" + std::to_string(i);
        if (i == 0) {
            pf.fields = {int_field("leaf", 1)};
        } else {
            pf.fields = {packet_field("inner", ("f" + std::to_string(i - 1)).c_str())};
        }
        m.packet_formats.push_back(pf);
    }
    Fixture f(std::move(m));
    auto* box = f.packet()->format_box();
    box->setCurrentIndex(box->findText(QStringLiteral("f3999")));
    pump();
    CHECK(f.stack()->layout().total.bits == 1);
    CHECK(f.stack()->layout().fields.size() == 1);
    paint_once(f.stack()->viewport());
}

TEST_CASE("a node model wider than the window is navigable and still hit-tests", "[robust]") {
    model::Model m;
    m.name = "wide";
    model::NodeModel nm;
    nm.name = "big";
    for (int i = 0; i < 200; ++i) {
        nm.modules.push_back(module_of(("q" + std::to_string(i)).c_str(), model::ModuleKind::Queue));
    }
    m.node_models.push_back(nm);
    Fixture f(std::move(m));
    CHECK(f.diagram()->layout().modules.size() == 200);
    f.node()->action_zoom_fit()->trigger();
    pump();
    // NOT at the fitted zoom, and this assertion used to say otherwise. 200 modules are 33 214
    // layout units wide; fitting them in this pane needs a scale of 0.016 and `kMinScale` is
    // 0.125, so `zoom_to_fit` clamps and `q199` sits 4141 pixels to the right of a 546-pixel
    // viewport. The click below still "worked", because the arithmetic that turns a pixel into
    // a layout point does not care whether the pixel is on screen - so the test passed while
    // asserting a gesture no mouse can make (the cost review's item 5, sim/docs/ui-node.md 7.4).
    CHECK(f.diagram()->scale() == netlab::ui::node::NodeDiagram::kMinScale);
    CHECK(f.node()->status_text().contains(QStringLiteral("too wide to fit")));
    CHECK_FALSE(f.diagram()->viewport()->rect().contains(f.pixel_of("q199")));
    // What a user CAN do is scroll to it, and then the hit test lands on it: the hit radii are
    // in layout units divided by the scale, so the target is the same size on screen at every
    // zoom.
    f.diagram()->horizontalScrollBar()->setValue(f.diagram()->horizontalScrollBar()->maximum());
    pump();
    const QPoint at = f.pixel_of("q199");
    REQUIRE(f.diagram()->viewport()->rect().contains(at));
    click_point(f.diagram()->viewport(), at);
    CHECK(f.diagram()->pick().name == "q199");
    paint_once(f.diagram()->viewport());
    // And the 170-odd boxes that are now off to the left are not painted at all: at this scale
    // the viewport is 4368 layout units wide, which is twenty-seven boxes of 166.
    CHECK(f.diagram()->boxes_painted() < 40);
    CHECK(f.diagram()->boxes_painted() > 0);
}

TEST_CASE("a hundred rounds of edit, undo and redo leave the model where it started",
          "[robust]") {
    Fixture f;
    const model::Model before = f.model();
    auto* undo_action = f.window().findChild<QAction*>(QStringLiteral("edit.undo"));
    auto* redo_action = f.window().findChild<QAction*>(QStringLiteral("edit.redo"));
    REQUIRE(undo_action != nullptr);
    REQUIRE(redo_action != nullptr);
    for (int round = 0; round < 100; ++round) {
        f.node()->new_name_field()->setText(QStringLiteral("m%1").arg(round));
        f.node()->new_kind_box()->setCurrentIndex(
            f.node()->new_kind_box()->findText(QStringLiteral("other")));
        f.node()->action_add_module()->trigger();
        pump();
        REQUIRE(undo_action->isEnabled());
        undo_action->trigger();
        pump();
        REQUIRE(redo_action->isEnabled());
        redo_action->trigger();
        pump();
        undo_action->trigger();
        pump();
    }
    CHECK(f.model() == before);
    CHECK_FALSE(f.document().can_undo());
}

TEST_CASE("the document is replaced under the editors and they let go of it", "[robust]") {
    // This also writes the fixture out as a real `.nlm`, which is the file the manual check of
    // `netlab-studio` in sim/docs/ui-node.md section 8 opens. One fixture, one file: a JSON
    // model kept beside this test would be a second description of the same thing.
    namespace fs = std::filesystem;
    const fs::path path = fs::temp_directory_path() / "netlab-ui-node-fixture.nlm";
    {
        ui::Document doc{project()};
        const auto saved = doc.save_as(path.string());
        REQUIRE(saved.has_value());  // the fixture is a VALID model, which the writer insists on
    }
    std::printf("wrote a packed fixture model to %s\n", path.string().c_str());

    Fixture f;
    click_point(f.diagram()->viewport(), f.pixel_of("mac"));
    click_point(f.stack()->viewport(), QPoint(4, 15));
    REQUIRE_FALSE(f.diagram()->pick().empty());
    REQUIRE_FALSE(f.stack()->selected().empty());

    f.window().set_open_chooser(
        [&path](const QString&) -> std::optional<QString> {
            return QString::fromStdString(path.string());
        });
    auto* open_action = f.window().findChild<QAction*>(QStringLiteral("file.open"));
    REQUIRE(open_action != nullptr);
    open_action->trigger();
    pump();
    // The names happen to match in the new document, and that does not make them the same
    // objects: the frame dropped the selection before telling anyone, and both editors rebuilt.
    CHECK(f.node()->selection().empty());
    CHECK(f.packet()->selection().empty());
    CHECK(f.node()->node_model() == "station");
    CHECK(f.diagram()->layout().modules.size() == 6);
    CHECK(f.packet()->packet_format() == "eth_frame");
    CHECK(f.stack()->layout().total.bits == 480);
    CHECK(f.document().validity().valid);
    // And the round trip kept the module and field ORDER, which is what the computed layout is
    // keyed on: a save and a reload must not move a box.
    const model::NodeModel* nm = node_model_of(f.model(), "station");
    REQUIRE(nm != nullptr);
    CHECK(nm->modules.front().name == "tx");
    CHECK(nm->modules.back().name == "drain");
    CHECK(field_names(f.model(), "eth_frame") ==
          std::vector<std::string>{"dst", "src", "type", "payload"});
}

TEST_CASE("a file that is not a model is refused by name", "[robust]") {
    namespace fs = std::filesystem;
    const fs::path path = fs::temp_directory_path() / "netlab-ui-node-not-a-model.txt";
    {
        std::FILE* file = std::fopen(path.string().c_str(), "wb");
        REQUIRE(file != nullptr);
        std::fputs("this is not a .nlm\n", file);
        std::fclose(file);
    }
    Fixture f;
    const model::Model before = f.model();
    QString complaint;
    f.window().set_error_reporter([&complaint](const QString& text) { complaint = text; });
    f.window().set_open_chooser(
        [&path](const QString&) -> std::optional<QString> {
            return QString::fromStdString(path.string());
        });
    auto* open_action = f.window().findChild<QAction*>(QStringLiteral("file.open"));
    REQUIRE(open_action != nullptr);
    open_action->trigger();
    pump();
    // The negative control: a silence proves nothing, so the refusal has to be visible and has
    // to name the file.
    CHECK_FALSE(complaint.isEmpty());
    CHECK(complaint.contains(QStringLiteral("netlab-ui-node-not-a-model.txt")));
    CHECK(f.model() == before);
}

// --- coordinates out of a document -----------------------------------------------------
//
// A node model carries presentation now (`sim/docs/model-authoring.md` 4a), so the two shapes
// `sim/docs/ui-canvas.md` 3.9 found on the project canvas are reachable here as well: a
// coordinate that is not finite, and one that is finite and absurd. The guards for them are in
// `ui::layout_of_node_model`, and these are the cases that say so from the widget's side.

TEST_CASE("a module whose position is not finite is still drawn and still clickable",
          "[robust]") {
    model::Model m = project();
    for (model::Module& mod : m.node_models.front().modules) {
        if (mod.name == "queue") {
            mod.has_position = true;
            mod.x = std::numeric_limits<double>::quiet_NaN();
            mod.y = 10.0;
        }
    }
    Fixture f(std::move(m));
    // The document is one the validator complains about, and it opens anyway.
    CHECK_FALSE(f.document().validity().valid);
    const ui::NodeLayout& l = f.diagram()->layout();
    CHECK(l.modules.size() == 6);
    paint_once(f.diagram()->viewport());
    // The layout engine answered for it, so it has a box, it is on screen and it can be picked -
    // which matters because this diagram is the only handle a module has: a module that cannot
    // be clicked cannot be renamed, deleted or placed properly either.
    const std::optional<QPoint> at = f.diagram()->pixel_of_module("queue");
    REQUIRE(at.has_value());
    click_point(f.diagram()->viewport(), *at);
    pump();
    CHECK(f.diagram()->pick().name == "queue");
    // And it can be dragged, which is how a user gets it out of that state.
    drag(f.diagram()->viewport(), *at, *at + QPoint(50, 20), 6);
    pump();
    const model::Module* q = module_in(f.model(), "station", "queue");
    REQUIRE(q != nullptr);
    CHECK(std::isfinite(q->x));
    CHECK(f.document().validity().valid);
}

TEST_CASE("a module at 1e300 does not make the rest of the diagram unreachable", "[robust]") {
    // The worse of the two, because this document is VALID: `model::validate` asks a coordinate
    // to be finite and nothing else. On the project canvas one node out here put the origin at
    // -1e300 and nothing on the sheet could be clicked any more.
    model::Model m = project();
    for (model::Module& mod : m.node_models.front().modules) {
        if (mod.name == "drain") {
            mod.has_position = true;
            mod.x = 1e300;
            mod.y = -1e300;
        }
    }
    Fixture f(std::move(m));
    CHECK(f.document().validity().valid);
    paint_once(f.diagram()->viewport());
    const ui::NodeLayout& l = f.diagram()->layout();
    CHECK(std::isfinite(l.bounds.x0));
    CHECK(std::isfinite(l.bounds.x1));
    CHECK(std::abs(l.bounds.x1) < ui::kLayoutCoordLimit * 1.1);
    // Every OTHER module is still where a pointer can reach it.
    for (const ui::ModuleBox& b : l.modules) {
        if (b.name == "drain") continue;
        CHECK(ui::module_at(l, b.centre()) == std::optional<std::string>(b.name));
    }
    // The scroll range is a number of pixels, not an infinity.
    f.diagram()->zoom_to_fit();
    pump();
    CHECK(f.diagram()->horizontalScrollBar()->maximum() >= 0);
    CHECK(f.diagram()->verticalScrollBar()->maximum() >= 0);
    // And `drain` itself is at the far edge of what can be reached, so it can be dragged back.
    CHECK(ui::module_at(l, ui::Point{ui::kLayoutCoordLimit, -ui::kLayoutCoordLimit}) ==
          std::optional<std::string>("drain"));
}

TEST_CASE("a dragged position survives a save and a reload", "[robust]") {
    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "netlab-ui-node-geometry.nlm";
    double x = 0.0, y = 0.0;
    {
        Fixture f;
        const QPoint from = f.pixel_of("queue");
        drag(f.diagram()->viewport(), from, from + QPoint(70, 50), 8);
        pump();
        const model::Module* q = module_in(f.model(), "station", "queue");
        REQUIRE(q != nullptr);
        REQUIRE(q->has_position);
        x = q->x;
        y = q->y;
        REQUIRE(model::write_file(f.model(), path.string()).has_value());
    }
    auto reopened = ui::Document::open(path.string());
    REQUIRE(reopened.has_value());
    // Nothing had to be arranged, because everything had a position: the drag's own, and the
    // ones the other modules were given when the fixture's document was opened or dragged.
    const model::NodeModel* nm = node_model_of(reopened->model(), "station");
    REQUIRE(nm != nullptr);
    for (const model::Module& mod : nm->modules) {
        if (mod.name != "queue") continue;
        CHECK(mod.has_position);
        CHECK(mod.x == x);
        CHECK(mod.y == y);
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);
}
