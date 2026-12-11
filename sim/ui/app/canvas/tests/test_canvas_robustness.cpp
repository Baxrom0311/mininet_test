// The documents this editor has to survive, and what it costs.
//
// A canvas is handed whatever the document holds, and a document is ALLOWED to be invalid while
// it is being built (sim/docs/ui-frame.md 2): a coordinate that is not finite, a link to a node
// that is not there, a subnet that is its own parent, a parent chain that closes into a cycle.
// None of those may stop it drawing and none of them may make it spin.
#include "canvas_fixture.hpp"

#include <QElapsedTimer>
#include <QToolButton>
#include <QPixmap>
#include <QTemporaryDir>
#include <chrono>
#include <cmath>
#include <cstdio>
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

ObjectRef node(std::string name) { return ObjectRef{ObjectKind::Node, std::move(name)}; }
ObjectRef subnet(std::string name) { return ObjectRef{ObjectKind::Subnet, std::move(name)}; }

// The eleven-line host `sim/docs/ui-frame.md` says to write a test against: three functions, no
// window, no tabs. It is what lets this file put the model into a state no command can produce.
class StubHost final : public frame::DocumentHost {
public:
    explicit StubHost(model::Model m) : doc_(std::move(m)) {}
    const model::Model& model() const override { return doc_.model(); }
    const ui::Validity& validity() const override { return doc_.validity(); }
    ui::EditError submit(ui::CommandPtr c) override { return doc_.run(std::move(c)); }
    // `submit_coalescing` is deliberately NOT overridden: the default forwards to `submit`, and a
    // canvas driving a host like that must still work - a drag is then many undo entries.
    ui::Document& document() { return doc_; }

private:
    ui::Document doc_;
};

// Which build these numbers came from, so that a figure can never be quoted without it: the
// development build is unoptimised with ASan and UBSan, and an interface ships optimised. They
// differ by about thirty times.
#if defined(__SANITIZE_ADDRESS__)
constexpr const char* kBuild = "unoptimised, ASan+UBSan";
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
constexpr const char* kBuild = "unoptimised, ASan+UBSan";
#else
constexpr const char* kBuild = "optimised, no sanitizers";
#endif
#else
constexpr const char* kBuild = "optimised, no sanitizers";
#endif

// How long a repaint takes, forced through the real paint path.
double paint_ms(CanvasView* view, int rounds = 5) {
    QElapsedTimer clock;
    clock.start();
    for (int i = 0; i < rounds; ++i) {
        const QPixmap shot = view->viewport()->grab();
        REQUIRE(!shot.isNull());
    }
    return static_cast<double>(clock.nsecsElapsed()) / 1e6 / static_cast<double>(rounds);
}

// A campus-sized project: `nodes` nodes and `links` links in one scope, which is what
// sim/docs/ui-core.md section 9 measures the queries at.
model::Model big(std::size_t nodes, std::size_t links) {
    model::Model m;
    m.name = "big";
    model::NodeModel nm;
    nm.name = "station";
    m.node_models.push_back(nm);
    model::LinkModel lm;
    lm.name = "ptp";
    lm.rate_bps = 1e9;
    m.link_models.push_back(lm);
    for (std::size_t i = 0; i < nodes; ++i) {
        model::Node n;
        n.name = "n" + std::to_string(i);
        n.node_model = "station";
        n.x = static_cast<double>((i * 37) % 2000);
        n.y = static_cast<double>((i * 53) % 1500);
        m.nodes.push_back(n);
    }
    for (std::size_t i = 0; i < links; ++i) {
        model::Link l;
        l.name = "l" + std::to_string(i);
        l.link_model = "ptp";
        l.a = "n" + std::to_string(i % nodes);
        l.b = "n" + std::to_string((i * 7 + 1) % nodes);
        if (l.a == l.b) continue;
        m.links.push_back(l);
    }
    return m;
}

}  // namespace

TEST_CASE("a document the validator rejects is drawn, not refused") {
    Fixture f;
    QWidget* sheet = f.view()->viewport();

    SECTION("a coordinate that is not finite") {
        REQUIRE(f.host().submit(std::make_unique<ui::MoveNode>(
                    "a", std::numeric_limits<double>::infinity(), 0.0)) == ui::EditError::Ok);
        REQUIRE_FALSE(f.document().validity().valid);
        // Still drawing, and still drawing the rest of the sheet.
        CHECK(f.view()->items().size() == 5);
        CHECK(paint_ms(f.view()) < 2000.0);
        // And the object the validator is complaining about is the one marked, which is what
        // sim/docs/ui-frame.md "not done" item 6 asked the canvas for.
        CHECK(f.view()->invalid_object() == node("a"));
        // The frame is saying it in words at the same time.
        CHECK(f.window().validity_text().contains(QStringLiteral("finite")));
        // The sheet still works: the other objects are still clickable.
        click(sheet, f.pixel_of_node("b"));
        CHECK(f.view()->selection().single() == node("b"));
    }
    SECTION("a coordinate that is a NaN") {
        REQUIRE(f.host().submit(std::make_unique<ui::MoveNode>(
                    "b", std::numeric_limits<double>::quiet_NaN(),
                    std::numeric_limits<double>::quiet_NaN())) == ui::EditError::Ok);
        CHECK(paint_ms(f.view()) < 2000.0);
        CHECK(f.view()->invalid_object() == node("b"));
        // A drag of the node that is nowhere is refused by arithmetic rather than by a crash:
        // there is no pixel for it, so there is nothing to grab.
        CHECK_NOTHROW(click(sheet, QPoint(100, 100)));
    }
    SECTION("a coordinate so large that a pixel is not an int") {
        REQUIRE(f.host().submit(std::make_unique<ui::MoveNode>("a", 1e300, -1e300)) ==
                ui::EditError::Ok);
        // `static_cast<int>` of that is undefined behaviour, and this build has UBSan on, so a
        // conversion that was not clamped would fail here rather than quietly draw nothing.
        CHECK(paint_ms(f.view()) < 2000.0);
        f.view()->zoom_to_fit();
        CHECK(paint_ms(f.view()) < 2000.0);
        CHECK(std::isfinite(f.view()->scale()));
    }
    SECTION("a link to a node that is not there") {
        // No command can do this, so the model is edited through a host of this file's own.
        model::Model m = project();
        m.links[0].b = "ghost";
        StubHost host(std::move(m));
        CanvasEditor editor(host);
        editor.resize(800, 600);
        editor.show();
        QApplication::processEvents();
        CHECK_FALSE(host.validity().valid);
        // The link is simply not drawn - one of its ends is not an object of any scope - and
        // everything else is.
        CHECK(editor.view()->item(ui::ObjectRef{ObjectKind::Link, "a_b"}) == nullptr);
        CHECK(editor.view()->item(node("a")) != nullptr);
        CHECK(paint_ms(editor.view()) < 2000.0);
    }
}

TEST_CASE("a subnet parent chain that closes into a cycle") {
    // The loader refuses this and `ui::Reparent` will not create it, but a document is allowed to
    // be invalid while it is being built, and the frame's own outline had to be fixed twice for
    // exactly this shape. A canvas repaints between any two commands.
    model::Model m = project();
    m.subnets[0].parent = "floor1";  // campus inside floor1 inside campus
    StubHost host(std::move(m));
    CanvasEditor editor(host);
    editor.resize(800, 600);
    editor.show();
    QApplication::processEvents();

    SECTION("the top level still draws, and the subnets in the cycle are not in it") {
        // Neither campus nor floor1 has the top level as its parent any more.
        CHECK(editor.view()->item(subnet("campus")) == nullptr);
        CHECK(editor.view()->item(node("a")) != nullptr);
        CHECK(paint_ms(editor.view()) < 2000.0);
    }
    SECTION("standing inside the cycle: the breadcrumb ends, and so does going up") {
        editor.view()->set_scope("floor1");
        CHECK(editor.view()->scope() == "floor1");
        CHECK(editor.view()->scope_chain_broken());
        // Bounded by the subnet count, so it answers rather than walking for ever - and no
        // step appears twice, so the row is a containment and not a lap of the cycle.
        CHECK(editor.view()->scope_chain().size() <= host.model().subnets.size() + 1);
        CHECK(editor.scope_text().contains(QStringLiteral("floor1")));
        CHECK(editor.crumbs().size() >= 1);
        CHECK(paint_ms(editor.view()) < 2000.0);
        // And there is always a way back to the top, however broken the chain is: inside a cycle
        // "up" goes to the top in one step rather than walking round the cycle for ever.
        CHECK(editor.view()->go_up());
        CHECK(editor.view()->scope().empty());
    }
    SECTION("a subnet that is its own parent") {
        model::Model self = project();
        self.subnets[0].parent = "campus";
        StubHost own(std::move(self));
        CanvasEditor one(own);
        one.resize(800, 600);
        one.show();
        QApplication::processEvents();
        one.view()->set_scope("campus");
        CHECK(one.view()->scope_chain_broken());
        CHECK(paint_ms(one.view()) < 2000.0);
        CHECK(one.view()->go_up());
        CHECK(one.view()->scope().empty());
    }
}

TEST_CASE("the scope is a name, and the name can stop meaning anything") {
    SECTION("a scope that is not a subnet of this document falls back to the top level") {
        Fixture f;
        f.view()->set_scope("no_such_subnet");
        CHECK(f.view()->scope().empty());
        CHECK(f.editor()->status_text().contains(QStringLiteral("no subnet called")));
    }
    SECTION("a subnet that goes away under the canvas takes it back to the top") {
        // Nothing in the command set deletes a subnet (sim/docs/ui-core.md 8.1), so this is the
        // guard being exercised the only way it can be: the model is changed underneath and the
        // editor is told what it would be told after an edit.
        StubHost host(project());
        CanvasEditor editor(host);
        editor.resize(800, 600);
        editor.show();
        QApplication::processEvents();
        editor.view()->set_scope("floor1");
        REQUIRE(editor.view()->scope() == "floor1");
        REQUIRE(editor.view()->selection().empty());
        editor.view()->select_all();
        REQUIRE(editor.view()->selection().size() == 3);

        model::Model without = project();
        without.subnets.erase(without.subnets.begin() + 1);  // floor1 goes
        host.document() = ui::Document(std::move(without));
        editor.document_changed(frame::ChangeScope::Edited);

        CHECK(editor.view()->scope().empty());
        CHECK(editor.view()->selection().empty());  // nothing of that sheet is on this one
        CHECK(editor.scope_text() == "Top");
    }
    SECTION("a selected object that stops being drawn here is dropped") {
        StubHost host(project());
        CanvasEditor editor(host);
        editor.resize(800, 600);
        editor.show();
        QApplication::processEvents();
        editor.view()->select_all();
        REQUIRE(editor.view()->selection().contains(node("a")));
        // `a` is moved into a subnet, so it is drawn at the campus icon from now on.
        REQUIRE(host.submit(std::make_unique<ui::Reparent>(ui::Reparent::Kind::Node, "a",
                                                           "campus")) == ui::EditError::Ok);
        editor.document_changed(frame::ChangeScope::Edited);
        CHECK_FALSE(editor.view()->selection().contains(node("a")));
        CHECK(editor.view()->item(node("a")) == nullptr);
    }
    SECTION("a deleted object is dropped from the selection, and the sheet") {
        Fixture f;
        f.editor()->action_select_all()->trigger();
        REQUIRE(f.host().submit(std::make_unique<ui::DeleteNode>("a")) == ui::EditError::Ok);
        CHECK_FALSE(f.view()->selection().contains(node("a")));
        CHECK(f.view()->item(node("a")) == nullptr);
        CHECK(f.window().inspector()->target().object != "a");
    }
}

TEST_CASE("a breadcrumb for a document nested deeper than a window is wide") {
    // Nothing in the `.nlm` format or in `model::validate` limits how deep subnets nest, and one
    // button per level would be two hundred widgets in a row for this document.
    model::Model m;
    m.name = "deep";
    for (int i = 0; i < 200; ++i) {
        model::Subnet s;
        s.name = "s" + std::to_string(i);
        if (i > 0) s.parent = "s" + std::to_string(i - 1);
        m.subnets.push_back(s);
    }
    StubHost host(std::move(m));
    CanvasEditor editor(host);
    editor.resize(800, 600);
    editor.show();
    editor.view()->set_scope("s199");
    QApplication::processEvents();
    CHECK(editor.view()->scope_chain().size() == 201);
    CHECK(editor.crumbs().size() <= CanvasEditor::kMaxCrumbs);
    // The deepest levels are the ones worth showing, and the first button is the way out.
    CHECK(editor.crumbs().back()->text() == "s199");
    editor.crumbs().front()->click();
    CHECK(editor.view()->scope().empty());
}

TEST_CASE("the document being replaced leaves nothing of the old one behind") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("other.nlm"));
    // A DIFFERENT document that uses the SAME names, which is the case a name-keyed view gets
    // wrong: `File > Open` on it must not leave the old selection resolving to the new objects.
    model::Model other = project();
    other.name = "other";
    other.nodes[0].x = 999.0;
    REQUIRE(model::write_file(other, path.toStdString()).has_value());

    Fixture f;
    f.view()->set_scope("floor1");
    click(f.view()->viewport(), f.pixel_of_node("d"));
    REQUIRE(f.view()->selection().single() == node("d"));

    REQUIRE(f.window().do_open_path(path));
    CHECK(f.view()->scope().empty());  // back to the top of the new document
    CHECK(f.view()->selection().empty());
    CHECK(f.window().inspector()->target().empty());
    CHECK(f.view()->scale() == 1.0);
    CHECK(node_of(f.model(), "a")->x == 999.0);
    CHECK(f.view()->item(node("a")) != nullptr);

    SECTION("File > New leaves an empty sheet that still takes a placement") {
        f.window().action(frame::MainWindow::Action::New)->trigger();
        CHECK(f.view()->items().empty());
        CHECK(f.view()->selection().empty());
        // A new document defines no node models, so the palette has nothing to offer and the
        // place action is not live.
        CHECK(f.editor()->catalogue().visible().empty());
        CHECK_FALSE(f.editor()->action_place()->isEnabled());
    }
    SECTION("a library opened against the old document does not follow into the new one") {
        const QString lib = dir.filePath(QStringLiteral("lib.nlm"));
        REQUIRE(model::write_file(library(), lib.toStdString()).has_value());
        REQUIRE(f.editor()->open_library(lib));
        REQUIRE(f.editor()->catalogue().find(ui::PaletteKind::NodeModel, "lib_station") !=
                nullptr);
        f.window().action(frame::MainWindow::Action::New)->trigger();
        CHECK(f.editor()->catalogue().find(ui::PaletteKind::NodeModel, "lib_station") == nullptr);
    }
}

TEST_CASE("a host that does not coalesce still gets a working drag") {
    // `DocumentHost::submit_coalescing` defaults to `submit`, so an editor written against this
    // contract works with a host that has never heard of a gesture: the drag is many undo entries
    // instead of one, which is worse and not wrong.
    StubHost host(project());
    CanvasEditor editor(host);
    editor.resize(900, 700);
    editor.show();
    QApplication::processEvents();
    const QPoint from = editor.view()->to_pixel(*editor.view()->item_position(node("a"))).toPoint();
    drag(editor.view()->viewport(), from, from + QPoint(50, 50), 10);
    CHECK(node_of(host.model(), "a")->x == 50.0);
    CHECK(host.document().can_undo());
}

TEST_CASE("what a campus-sized project costs", "[scale]") {
    // Measured on this machine, in THIS build - which is the unoptimised development build with
    // ASan and UBSan on. sim/docs/ui-canvas.md section 8 carries the optimised numbers beside
    // these; they differ by about thirty times and the document says which is which.
    const model::Model m = big(2000, 4000);
    REQUIRE(model::validate(m).has_value());
    Fixture f(m);
    const std::size_t drawn = f.view()->items().size();
    REQUIRE(drawn > 5000);

    QElapsedTimer clock;
    clock.start();
    for (int i = 0; i < 10; ++i) (void)ui::layout_of_scope(f.model(), "");
    const double layout = static_cast<double>(clock.nsecsElapsed()) / 1e6 / 10.0;

    const double paint_all = paint_ms(f.view(), 3);
    f.view()->set_scale(4.0, QPoint(0, 0));
    const double paint_zoomed = paint_ms(f.view(), 3);
    f.view()->zoom_reset();

    clock.restart();
    for (int i = 0; i < 20; ++i) {
        click(f.view()->viewport(), QPoint(100 + i, 100 + i));
    }
    const double per_click = static_cast<double>(clock.nsecsElapsed()) / 1e6 / 20.0;

    // What a drag costs per mouse-move event: one command through the document (which
    // revalidates), then this view re-reading the scope and repainting.
    const QPoint from = f.pixel_of_node("n1");
    clock.restart();
    const int steps = 20;
    press(f.view()->viewport(), from);
    for (int i = 1; i <= steps; ++i) move_to(f.view()->viewport(), from + QPoint(i * 3, i));
    release(f.view()->viewport(), from + QPoint(steps * 3, steps));
    const double per_move = static_cast<double>(clock.nsecsElapsed()) / 1e6 /
                            static_cast<double>(steps);

    std::printf("canvas on %zu nodes / %zu links (%zu drawn objects), %s build:\n",
                f.model().nodes.size(), f.model().links.size(), drawn, kBuild);
    std::printf("  layout_of_scope          %.1f ms\n", layout);
    std::printf("  repaint, whole sheet     %.1f ms\n", paint_all);
    std::printf("  repaint, zoomed 4x       %.1f ms\n", paint_zoomed);
    std::printf("  click (hit test)         %.1f ms\n", per_click);
    // The move handler submits the command and re-reads the scope; the repaint it asks for
    // happens when the event loop next runs, which a test never lets it do. A real drag event
    // therefore costs this PLUS the repaint above, and the pair is what the document quotes.
    std::printf("  drag, per mouse move     %.1f ms (the repaint it schedules is extra)\n",
                per_move);

    // And the drag was still ONE undo entry, with 20 events in it.
    CHECK(f.document().undo_text() == "move n1");
    f.window().action(frame::MainWindow::Action::Undo)->trigger();
    CHECK_FALSE(f.document().can_undo());
}

TEST_CASE("the cost of a scope does not grow with the whole document", "[canvas][cost]") {
    // Not a benchmark - a shape test, because this server is shared and a threshold in
    // milliseconds would fail on a busy afternoon and pass at night. A repaint is bounded by what
    // is DRAWN, so a scope of three objects in a project of six thousand costs what three objects
    // cost. The ratio is the assertion.
    model::Model m = big(2000, 4000);
    model::Subnet quiet;
    quiet.name = "quiet";
    m.subnets.push_back(quiet);
    for (int i = 0; i < 3; ++i) {
        model::Node n;
        n.name = "q" + std::to_string(i);
        n.node_model = "station";
        n.subnet = "quiet";
        n.x = static_cast<double>(i * 40);
        n.y = 10.0;
        m.nodes.push_back(n);
    }
    Fixture f(m);
    const double top = paint_ms(f.view(), 3);
    f.view()->set_scope("quiet");
    REQUIRE(f.view()->items().size() == 3);
    const double inner = paint_ms(f.view(), 5);
    CHECK(inner < top);
    std::printf("  repaint: %.1f ms for 6000 objects, %.1f ms for 3 in a subnet of the same "
                "document\n", top, inner);
}
