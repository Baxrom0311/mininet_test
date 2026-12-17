// What these two editors cost on a document that HURTS, and what they do when it is hostile.
//
// This is the cost review's suite, and it exists because `test_cost.cpp` grows the dimensions the
// author expected to matter. The four defects below were all invisible to it, each because it
// grew the wrong thing:
//
//   * it measures a repaint at the ZOOM-TO-FIT scale, where every box really is on screen, so a
//     view that paints what the viewport cannot show looked free;
//   * it grows the module count with the connections TIED to it (`connections == modules - 1`),
//     so a cost per connection could not be told from a cost per module;
//   * it grows the document's packet formats but never asks what a selection change costs;
//   * and nothing in it has a project around the node model at all, so a refusal that walks the
//     links against the nodes had nothing to walk.
//
// Every figure printed here is a run on the machine the suite is run on. The pairs in
// `sim/docs/ui-node.md` section 7.4 say which build each column came from: the development build
// is unoptimised with ASan and UBSan, the other is -O2 with the sanitizers off, and they differ
// by about thirty times.
//
// The assertions are SHAPES, not absolute times, wherever one can be written: a growth factor
// over a range of sizes, a count of what a repaint drew, or a cost normalised against another
// measurement taken in the same run on the same machine. This machine carries other agents, and a
// test that fails because somebody else started a link step is a test that gets ignored.
#include <QAction>
#include <QComboBox>
#include <QElapsedTimer>
#include <QImage>
#include <QLineEdit>
#include <QPainter>
#include <QTableWidget>
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "netlab/ui/node_layout.hpp"
#include "netlab/ui/node_model_commands.hpp"
#include "netlab/ui/packet_commands.hpp"
#include "node_fixture.hpp"
#include "qt_events.hpp"

using namespace netlab;
using namespace netlab::ui::node::test;

namespace {

template <typename F>
double med_ms(int rounds, F&& work) {
    std::vector<double> t;
    t.reserve(static_cast<std::size_t>(rounds));
    for (int i = 0; i < rounds; ++i) {
        QElapsedTimer c;
        c.start();
        work();
        t.push_back(static_cast<double>(c.nsecsElapsed()) / 1.0e6);
    }
    std::sort(t.begin(), t.end());
    return t[t.size() / 2];
}

// The median of `b`'s cost divided by `a`'s, with the two INTERLEAVED and the ratio taken per
// round rather than two medians divided.
//
// That is not pedantry: this machine carries other agents, its load moves between one median and
// the next, and a ratio of two separately-measured medians wandered across the bound below and
// failed once in three runs before this was written this way. Interleaving them makes both halves
// of each ratio see the same machine.
template <typename A, typename B>
double med_ratio(int rounds, A&& a, B&& b) {
    std::vector<double> r;
    r.reserve(static_cast<std::size_t>(rounds));
    for (int i = 0; i < rounds; ++i) {
        QElapsedTimer ca;
        ca.start();
        a();
        const double ta = static_cast<double>(ca.nsecsElapsed());
        QElapsedTimer cb;
        cb.start();
        b();
        const double tb = static_cast<double>(cb.nsecsElapsed());
        r.push_back(tb / std::max(1.0, ta));
    }
    std::sort(r.begin(), r.end());
    return r[r.size() / 2];
}

void paint_once(QWidget* w) {
    QImage image(w->size().isEmpty() ? QSize(900, 600) : w->size(), QImage::Format_ARGB32);
    QPainter p(&image);
    w->render(&p, QPoint(), QRegion(), QWidget::DrawChildren);
}

long rss_kb() {
    std::ifstream in("/proc/self/status");
    std::string key;
    while (in >> key) {
        if (key == "VmRSS:") {
            long v = 0;
            in >> v;
            return v;
        }
    }
    return 0;
}

// `modules` modules and `conns` connections, and the two are INDEPENDENT - which is the whole
// point, because `test_cost.cpp`'s `big()` ties them together.
model::Model wired(int modules, int conns) {
    model::Model m;
    m.name = "wired";
    model::NodeModel nm;
    nm.name = "big";
    for (int i = 0; i < modules; ++i) {
        nm.modules.push_back(
            module_of(("q" + std::to_string(i)).c_str(), model::ModuleKind::Queue));
    }
    const int n = std::max(1, modules);
    for (int i = 0; i < conns; ++i) {
        nm.connections.push_back(stream(("c" + std::to_string(i)).c_str(),
                                        ("q" + std::to_string(i % n)).c_str(), i / n,
                                        ("q" + std::to_string((i + 1) % n)).c_str(), i / n));
    }
    m.node_models.push_back(nm);
    return m;
}

// One module carrying `n` attributes. A module's attributes have NO schema in this format, so
// nothing anywhere bounds how many a file may give it.
model::Model attr_heavy(int n) {
    model::Model m;
    m.name = "attrs";
    model::NodeModel nm;
    nm.name = "big";
    model::Module mod = module_of("fat", model::ModuleKind::Queue);
    for (int i = 0; i < n; ++i) {
        mod.attrs.push_back(
            model::NamedValue{"a" + std::to_string(i), model::Value::integer(i)});
    }
    nm.modules.push_back(mod);
    nm.modules.push_back(module_of("thin", model::ModuleKind::Other));
    m.node_models.push_back(nm);
    return m;
}

// A project whose links all name one module of `station` as a port, with the node that really
// uses `station` LAST, so that a scan which does not return early runs to the end of both lists.
// A module name shared between two node models is the ordinary case: `project()` shares `mac`.
model::Model port_project(int nodes) {
    model::Model m;
    m.name = "proj";
    model::ProcessModel pm;
    pm.name = "p";
    m.process_models.push_back(pm);
    model::LinkModel lm;
    lm.name = "ptp";
    m.link_models.push_back(lm);

    model::NodeModel station;
    station.name = "station";
    station.modules = {module_of("tx", model::ModuleKind::Transmitter),
                       module_of("mac", model::ModuleKind::Processor, "p")};
    station.connections = {stream("mac_tx", "mac", 0, "tx", 0)};
    m.node_models.push_back(station);
    model::NodeModel other;
    other.name = "other_model";
    other.modules = {module_of("tx", model::ModuleKind::Transmitter)};
    m.node_models.push_back(other);

    for (int i = 0; i < nodes; ++i) {
        model::Node n;
        n.name = "n" + std::to_string(i);
        n.node_model = "other_model";
        m.nodes.push_back(n);
    }
    model::Node target;
    target.name = "target";
    target.node_model = "station";
    m.nodes.push_back(target);
    for (int i = 0; i < 2 * nodes; ++i) {
        model::Link l;
        l.name = "l" + std::to_string(i);
        l.link_model = "ptp";
        l.a = i + 1 == 2 * nodes ? "target" : "n" + std::to_string(i % std::max(1, nodes));
        l.a_module = "tx";
        l.b = "n" + std::to_string((i + 1) % std::max(1, nodes));
        l.b_module = "tx";
        m.links.push_back(l);
    }
    return m;
}

// A chain of `depth` formats, each carrying the one below. The top is `g<depth-1>` and the leaf
// `g0`, which carries nothing.
model::Model format_chain(int depth) {
    model::Model m;
    m.name = "chain";
    for (int i = 0; i < depth; ++i) {
        model::PacketFormat pf;
        pf.name = "g" + std::to_string(i);
        if (i == 0) {
            pf.fields = {int_field("leaf", 8)};
        } else {
            pf.fields = {packet_field("inner", ("g" + std::to_string(i - 1)).c_str())};
        }
        m.packet_formats.push_back(pf);
    }
    return m;
}

}  // namespace

// --- the diagram paints what the viewport can show, and nothing else ----------------------

TEST_CASE("a repaint draws what is on screen, not what the node model holds", "[review-cost]") {
    // 2000 modules of one kind are 2000 columns of one band: the layout is 330 000 units wide
    // and the window shows about seven of them. A view with no culling paints the other 1993
    // boxes and all 4000 wires, and each box costs two `QFontMetrics::elidedText` measurements.
    Fixture f(wired(2000, 4000));
    REQUIRE(f.diagram()->layout().modules.size() == 2000);
    REQUIRE(f.diagram()->layout().wires.size() == 4000);
    f.diagram()->set_scale(1.0);  // the zoom the editor OPENS at
    pump();
    paint_once(f.diagram()->viewport());
    std::printf("[review] 2000 modules / 4000 wires at scale 1.0: painted %zu boxes, %zu wires\n",
                f.diagram()->boxes_painted(), f.diagram()->wires_painted());
    // A 1200x800 window at scale 1 shows under a dozen boxes of a 132-unit-wide band.
    CHECK(f.diagram()->boxes_painted() < 40);
    CHECK(f.diagram()->boxes_painted() > 0);  // and it does paint the ones that ARE there
    // The wires fan out by `wire_spacing` per wire in a lane, so a lane of a hundred reaches
    // 900 units up and down and genuinely crosses the viewport. Still a small fraction of 4000.
    CHECK(f.diagram()->wires_painted() < 4000 / 2);

    // `Zoom to fit` does NOT fit this one, and that is worth stating where somebody will read
    // it: the diagram is 330 000 layout units wide, fitting it in a 1200-pixel window needs a
    // scale of 0.0036, and `NodeDiagram::kMinScale` is 0.125. The view clamps, so the user is
    // left scrolling - see `sim/docs/ui-node.md` 7.4, item 5.
    f.node()->action_zoom_fit()->trigger();
    pump();
    paint_once(f.diagram()->viewport());
    std::printf("[review] the same, zoomed to fit (scale %.4f, clamped at %.4f): painted %zu "
                "boxes, %zu wires\n", f.diagram()->scale(), netlab::ui::node::NodeDiagram::kMinScale,
                f.diagram()->boxes_painted(), f.diagram()->wires_painted());
    CHECK(f.diagram()->scale() == netlab::ui::node::NodeDiagram::kMinScale);
    CHECK(f.node()->status_text().contains(QStringLiteral("too wide to fit")));

    // On a node model that DOES fit, every box is on screen and every one is drawn: the rule is
    // "what the viewport can show", not "a fixed budget".
    Fixture small(wired(3, 3));
    small.node()->action_zoom_fit()->trigger();
    pump();
    paint_once(small.diagram()->viewport());
    std::printf("[review] 3 modules zoomed to fit (scale %.4f): painted %zu boxes, %zu wires\n",
                small.diagram()->scale(), small.diagram()->boxes_painted(),
                small.diagram()->wires_painted());
    CHECK(small.diagram()->boxes_painted() == 3);
    CHECK(small.diagram()->wires_painted() == 3);
    CHECK_FALSE(small.node()->status_text().contains(QStringLiteral("too wide to fit")));
}

TEST_CASE("one repaint, one drag step and one scroll step on a big node model",
          "[review-cost]") {
    Fixture f(wired(2000, 4000));
    f.diagram()->set_scale(1.0);
    pump();
    const double repaint = med_ms(5, [&f] { paint_once(f.diagram()->viewport()); });
    auto* vp = f.diagram()->viewport();
    const QPoint from = f.pixel_of("q0");
    press(vp, from);
    int i = 0;
    const double step = med_ms(5, [vp, from, &i] {
        move_to(vp, from + QPoint(10 + (i++ % 5), 4));
        pump();
    });
    release(vp, from + QPoint(12, 4));
    pump();
    const double click = med_ms(5, [&f, from] {
        click_point(f.diagram()->viewport(), from);
        f.diagram()->clear_pick();
        pump();
    });
    // What one EDIT of this document costs end to end: the command, the revalidation of a
    // 2000-module node model, the selection prune and every pane rebuilding itself.
    int n = 0;
    const double edit = med_ms(5, [&f, &n] {
        f.host().submit(std::make_unique<ui::MoveModule>("big", "q0", 10.0 * ++n, 0.0));
        pump();
    });
    std::printf("[review] 2000/4000: repaint %.2f ms, one drag step %.2f ms, one click %.2f ms, "
                "one edit %.2f ms\n",
                repaint, step, click, edit);
    // A drag step used to be a repaint and nothing else. Since 2026-12-17 a module has a
    // position of its own, so a drag step is an EDIT (`sim/docs/model-authoring.md` 4a) and the
    // bound is what an edit of this document costs rather than what a repaint costs - there is
    // nothing cheaper it could be. What it must NOT be is several edits: `submit_coalescing`
    // collapses the drag into one undo entry, but each step still applies one command, so a
    // step that cost a multiple of an edit would mean the view was submitting more than one.
    CHECK(step < edit * 3.0 + 5.0);
}

// --- a selection change is not a document change ------------------------------------------

TEST_CASE("a selection change does not rewrite the connection table", "[review-cost]") {
    // The deterministic form of this: write into a cell behind the editor's back and see whether
    // a pick change puts it back. A connection's row can only change when the DOCUMENT changes,
    // and this used to rewrite all five columns of all 4000 rows on every click.
    Fixture f(wired(40, 400));
    auto* table = f.node()->connection_table();
    REQUIRE(table->rowCount() == 400);
    REQUIRE(table->item(0, 0) != nullptr);
    table->item(0, 0)->setText(QStringLiteral("TAMPERED"));
    f.diagram()->set_pick(netlab::ui::node::Pick{netlab::ui::node::PickKind::Module, "q3"});
    pump();
    CHECK(table->item(0, 0)->text() == QStringLiteral("TAMPERED"));
    // And the highlight still follows a wire, which is the one thing a pick change owes it.
    f.diagram()->set_pick(netlab::ui::node::Pick{netlab::ui::node::PickKind::Wire, "c7"});
    pump();
    CHECK(table->currentRow() == 7);
    // A real document change does rewrite it.
    f.node()->document_changed(netlab::ui::frame::ChangeScope::Edited);
    CHECK(table->item(0, 0)->text() == QStringLiteral("c0"));
}

TEST_CASE("a selection change is flat in the number of connections", "[review-cost]") {
    // No `pump()` inside the timing: a repaint is measured by its own test above, and what this
    // one is about is the work the editor does before one is even asked for.
    const int sizes[] = {500, 8000};
    double cost[2] = {};
    for (int i = 0; i < 2; ++i) {
        Fixture f(wired(40, sizes[i]));
        pump();
        bool flip = false;
        cost[i] = med_ms(11, [&f, &flip] {
            flip = !flip;
            f.diagram()->set_pick(netlab::ui::node::Pick{netlab::ui::node::PickKind::Module,
                                                         flip ? "q1" : "q2"});
        });
        std::printf("[review] %d connections: one selection change %.3f ms\n", sizes[i], cost[i]);
    }
    std::printf("[review] selection-change growth over a SIXTEEN-fold range: x%.2f\n",
                cost[1] / cost[0]);
    // Linear in the connections would be sixteen. It is flat, because the rows are not touched.
    CHECK(cost[1] / cost[0] < 4.0);
}

// --- the refusal that walked the links against the nodes ----------------------------------

TEST_CASE("a refused kind change is linear in the project, not quadratic", "[review-cost]") {
    // `NodeEditor::why_kind_refused` says WHICH link is in the way. It used to find out by
    // scanning every node for every link that names the module - nodes x links, the shape
    // `ui::SetModuleKind` itself was given an index for by an earlier review.
    // A SIXTEEN-fold range, so that the two shapes are far apart: linear is about sixteen and
    // quadratic - both lists grow together - is about two hundred and fifty.
    const int sizes[] = {250, 4000};
    double cost[2] = {};
    for (int i = 0; i < 2; ++i) {
        Fixture f(port_project(sizes[i]));
        f.diagram()->set_pick(netlab::ui::node::Pick{netlab::ui::node::PickKind::Module, "tx"});
        pump();
        auto* kinds = f.node()->kind_box();
        // Nine rounds, not five: the small end is a few milliseconds and most of that is the
        // event loop, so a median of five on a machine carrying other agents moved the ratio
        // between x10 and x30 across runs. The bound below is for the SHAPE and is far above
        // either, but a test whose number wanders is a test whose number stops being read.
        cost[i] = med_ms(9, [kinds] {
            kinds->setCurrentIndex(kinds->findText(QStringLiteral("queue")));
            pump();
        });
        // It really is the refusal path: the edit did not happen and the user was told why.
        CHECK(f.node()->status_text().contains(QStringLiteral("uses it as the port")));
        CHECK(module_in(f.model(), "station", "tx")->kind == model::ModuleKind::Transmitter);
        std::printf("[review] %d nodes / %d links: one refused kind change %.2f ms\n", sizes[i],
                    2 * sizes[i], cost[i]);
    }
    std::printf("[review] refusal growth over a sixteen-fold range: x%.2f\n",
                cost[1] / cost[0]);
    CHECK(cost[1] / cost[0] < 60.0);
}

// --- one walk over the format graph, not two ----------------------------------------------

TEST_CASE("a packet format's layout is one walk of the graph", "[review-cost]") {
    // Normalised against `ui::format_widths` of the same document in the same run, so the
    // assertion survives a machine that is busy: the question is how many of those walks a
    // layout is worth, and the answer has to be one.
    model::Model m = format_chain(20000);
    const std::string top = "g19999";
    const auto walk = [&m] { (void)ui::format_widths(m); };
    const double all = med_ms(3, walk);
    const double carrying = med_ms(3, [&m, &top] { (void)ui::layout_of_packet_format(m, top); });
    const double leaf = med_ms(3, [&m] { (void)ui::layout_of_packet_format(m, "g0"); });
    const double carrying_ratio =
        med_ratio(5, walk, [&m, &top] { (void)ui::layout_of_packet_format(m, top); });
    const double leaf_ratio =
        med_ratio(5, walk, [&m] { (void)ui::layout_of_packet_format(m, "g0"); });
    std::printf("[review] 20000 chained formats: format_widths %.2f ms, layout of the top "
                "%.2f ms (x%.2f), layout of the LEAF %.2f ms (x%.3f)\n",
                all, carrying, carrying_ratio, leaf, leaf_ratio);
    // The top carries something, so the layout is one `format_widths` plus one index over the
    // document. Two walks - which is what a separate `format_width` for the total was - is two.
    CHECK(carrying_ratio < 2.0);
    // The leaf carries nothing, so it resolves nothing, so it must not build the by-name index
    // of every format in the document at all: that index is a sort of the whole list.
    CHECK(leaf_ratio < 0.1);
    // And the answers are unchanged.
    CHECK(ui::layout_of_packet_format(m, top).total.bits == 8);
    CHECK(ui::format_width(m, top).bits == 8);
    CHECK(ui::layout_of_packet_format(m, "g0").total.bits == 8);
}

TEST_CASE("a packet format 500 fields deep, each carrying a format of its own",
          "[review-cost]") {
    model::Model m;
    m.name = "deep";
    for (int i = 0; i < 500; ++i) {
        model::PacketFormat pf;
        pf.name = "leaf" + std::to_string(i);
        pf.fields = {int_field("x", 8)};
        m.packet_formats.push_back(pf);
    }
    model::PacketFormat top;
    top.name = "top";
    for (int i = 0; i < 500; ++i) {
        top.fields.push_back(packet_field(("f" + std::to_string(i)).c_str(),
                                          ("leaf" + std::to_string(i)).c_str()));
    }
    m.packet_formats.push_back(top);
    Fixture f(std::move(m));
    f.packet()->open_packet_format("top");
    pump();
    REQUIRE(f.stack()->layout().fields.size() == 500);
    CHECK(f.stack()->layout().total.bits == 500 * 8);
    const double notif = med_ms(5, [&f] {
        f.packet()->document_changed(netlab::ui::frame::ChangeScope::Edited);
    });
    const double repaint = med_ms(5, [&f] { paint_once(f.stack()->viewport()); });
    std::printf("[review] 500 carried formats: notification %.2f ms, repaint %.2f ms\n", notif,
                repaint);
}

TEST_CASE("a chain of fifty nested formats, and one of twenty thousand", "[review-cost]") {
    for (const int depth : {50, 20000}) {
        Fixture f(format_chain(depth));
        f.packet()->open_packet_format("g" + std::to_string(depth - 1));
        pump();
        const double notif = med_ms(3, [&f] {
            f.packet()->document_changed(netlab::ui::frame::ChangeScope::Edited);
        });
        // Iterative and memoised, so the depth is a loop and not a stack.
        CHECK(f.stack()->layout().total.bits == 8);
        CHECK(f.stack()->layout().fields.size() == 1);
        std::printf("[review] a chain %d deep: one notification %.2f ms\n", depth, notif);
    }
}

// --- the dimensions that are linear, measured so that the next change can be compared ------

TEST_CASE("a module with thousands of attributes", "[review-cost]") {
    // There is no schema for a module's attributes, so there is no limit on how many a file may
    // give one, and the table shows all of them. Linear, and that is the whole claim.
    const int sizes[] = {500, 4000};
    double cost[2] = {};
    for (int i = 0; i < 2; ++i) {
        Fixture f(attr_heavy(sizes[i]));
        f.diagram()->set_pick(netlab::ui::node::Pick{netlab::ui::node::PickKind::Module, "fat"});
        pump();
        CHECK(f.node()->attribute_table()->rowCount() == sizes[i]);
        cost[i] = med_ms(5, [&f] {
            f.node()->document_changed(netlab::ui::frame::ChangeScope::Edited);
        });
        std::printf("[review] a module of %d attributes: one notification %.2f ms\n", sizes[i],
                    cost[i]);
    }
    std::printf("[review] attribute growth over an eight-fold range: x%.2f\n",
                cost[1] / cost[0]);
    CHECK(cost[1] / cost[0] < 20.0);  // a quadratic would be sixty-four
}

TEST_CASE("the size of the node model's attribute SCHEMA costs this editor nothing",
          "[review-cost]") {
    // The dimension nobody expects, and the one the frame's own attribute sheet was quadratic in
    // (`sim/docs/ui-frame.md`): `NodeModel::attributes` is a list of `model::AttrDef` that
    // arrives with the model library rather than with anything the user did. This editor reads a
    // MODULE's attributes, which have no schema, and never touches the node model's - so the
    // claim is that the cost is flat, and this is what holds it to that.
    const int sizes[] = {0, 8000};
    double cost[2] = {};
    for (int i = 0; i < 2; ++i) {
        model::Model m = wired(200, 400);
        for (int j = 0; j < sizes[i]; ++j) {
            model::AttrDef d;
            d.name = "def" + std::to_string(j);
            d.kind = model::ValueKind::Int;
            d.promoted = true;
            m.node_models.front().attributes.push_back(d);
        }
        Fixture f(std::move(m));
        cost[i] = med_ms(7, [&f] {
            f.node()->document_changed(netlab::ui::frame::ChangeScope::Edited);
        });
        std::printf("[review] a node model with %d attribute DEFINITIONS: one notification "
                    "%.2f ms\n", sizes[i], cost[i]);
    }
    CHECK(cost[1] < cost[0] * 2.0 + 1.0);
}

TEST_CASE("one edit end to end on a node model of 2000 modules and 4000 connections",
          "[review-cost]") {
    Fixture f(wired(2000, 4000));
    f.node()->new_kind_box()->setCurrentIndex(
        f.node()->new_kind_box()->findText(QStringLiteral("other")));
    auto* undo = f.window().findChild<QAction*>(QStringLiteral("edit.undo"));
    REQUIRE(undo != nullptr);
    int round = 0;
    const double add = med_ms(5, [&f, &round] {
        f.node()->new_name_field()->setText(QStringLiteral("added%1").arg(round++));
        f.node()->action_add_module()->trigger();
        pump();
    });
    const double undone = med_ms(5, [undo] {
        undo->trigger();
        pump();
    });
    std::printf("[review] 2000/4000: add a module end to end %.2f ms, one undo %.2f ms\n", add,
                undone);
}

TEST_CASE("the hostile node model is a real .nlm, and the editor opens it", "[review-cost]") {
    // `model::Document::save_as` refuses an invalid model, so this also says that 2000 modules
    // and 4000 streams is a document the product can really carry - and it leaves the file where
    // the manual check of `netlab-studio` in `sim/docs/ui-node.md` 7.4 opens it. One generator,
    // one file: a packed model kept beside this test would be a second description of it.
    namespace fs = std::filesystem;
    const fs::path path = fs::temp_directory_path() / "netlab-ui-node-hostile.nlm";
    {
        ui::Document doc{wired(2000, 4000)};
        REQUIRE(doc.validity().valid);
        const auto saved = doc.save_as(path.string());
        REQUIRE(saved.has_value());
    }
    std::printf("[review] wrote a packed hostile model (%ju bytes) to %s\n",
                static_cast<std::uintmax_t>(fs::file_size(path)), path.string().c_str());

    Fixture f;
    f.window().set_open_chooser([&path](const QString&) -> std::optional<QString> {
        return QString::fromStdString(path.string());
    });
    auto* open_action = f.window().findChild<QAction*>(QStringLiteral("file.open"));
    REQUIRE(open_action != nullptr);
    const double opened = med_ms(1, [open_action] {
        open_action->trigger();
        pump();
    });
    std::printf("[review] File > Open of it, every editor rebuilt: %.2f ms\n", opened);
    CHECK(f.node()->node_model() == "big");
    CHECK(f.diagram()->layout().modules.size() == 2000);
    CHECK(f.diagram()->layout().wires.size() == 4000);
    CHECK(f.document().validity().valid);
    paint_once(f.diagram()->viewport());
    CHECK(f.diagram()->boxes_painted() < 40);
}

// --- keys ----------------------------------------------------------------------------------

TEST_CASE("no key either editor leaves unhandled changes the document", "[review-cost]") {
    // The run dialog's defect was Return in a text field SAVING THE DOCUMENT AND STARTING A
    // SIMULATION, because the dialog's default button ate it. These are not dialogs and neither
    // editor registers a keyboard shortcut, so there should be nothing for a key to reach - and
    // "should be" is not an answer, so every key goes to every widget that takes typing.
    //
    // WHAT THIS DOES NOT SAY: a `QKeyEvent` delivered this way does not pass through Qt's
    // shortcut map, so it says nothing about `canvas.delete` and `outline.delete`, which both
    // carry `QKeySequence::Delete` in the same window. See `sim/docs/ui-node.md` 7.4.
    Fixture f;
    click_point(f.diagram()->viewport(), f.pixel_of("queue"));
    REQUIRE(f.diagram()->pick().name == "queue");
    REQUIRE(f.node()->attribute_table()->rowCount() == 4);
    f.node()->attribute_table()->selectRow(0);
    f.node()->connection_table()->selectRow(0);
    pump();

    QWidget* targets[] = {f.diagram()->viewport(),
                          f.node()->attribute_table(),
                          f.node()->connection_table(),
                          f.node()->new_name_field(),
                          f.node()->attr_name_field(),
                          f.node()->attr_value_field(),
                          f.stack()->viewport(),
                          f.packet()->new_name_field(),
                          f.packet()->bits_field()};
    const Qt::Key keys[] = {Qt::Key_Return, Qt::Key_Enter,  Qt::Key_Delete, Qt::Key_Backspace,
                            Qt::Key_Escape, Qt::Key_Space,  Qt::Key_Tab,    Qt::Key_F2};
    const model::Model before = f.model();
    int sent = 0;
    for (QWidget* w : targets) {
        REQUIRE(w != nullptr);
        for (const Qt::Key key : keys) {
            w->setFocus();
            press_key(w, key);
            ++sent;
        }
    }
    std::printf("[review] %d key presses over %zu widgets: the document is unchanged %d\n", sent,
                std::size(targets), static_cast<int>(f.model() == before));
    CHECK(f.model() == before);
    CHECK_FALSE(f.document().modified());
    // And neither editor has put a shortcut in the window for one of them to find.
    for (QAction* a : f.node()->menu_actions()) CHECK(a->shortcut().isEmpty());
    for (QAction* a : f.packet()->menu_actions()) CHECK(a->shortcut().isEmpty());
}

// --- a long session ------------------------------------------------------------------------

TEST_CASE("a hundred sessions of edit, undo, redo and reload do not grow the process",
          "[review-cost]") {
    // The run editor's cost review found 2.57 GB and 80 000 combo boxes left behind by a hundred
    // of these. The warm-up is not a fudge: the first sessions are the allocator reaching its
    // working set, and measuring from zero would report that as a leak.
    Fixture f(wired(200, 400));
    auto* undo = f.window().findChild<QAction*>(QStringLiteral("edit.undo"));
    auto* redo = f.window().findChild<QAction*>(QStringLiteral("edit.redo"));
    REQUIRE(undo != nullptr);
    REQUIRE(redo != nullptr);
    f.node()->new_kind_box()->setCurrentIndex(
        f.node()->new_kind_box()->findText(QStringLiteral("other")));
    const auto session = [&](int i) {
        f.node()->new_name_field()->setText(QStringLiteral("added%1").arg(i));
        f.node()->action_add_module()->trigger();
        pump();
        undo->trigger();
        pump();
        redo->trigger();
        pump();
        f.host().reset(ui::Document{wired(200, 400)});
        pump();
    };
    for (int i = 0; i < 20; ++i) session(i);
    const long before = rss_kb();
    for (int i = 0; i < 100; ++i) session(i + 20);
    const long after = rss_kb();
    std::printf("[review] 100 sessions after a warm-up: RSS %ld -> %ld kB (%+ld kB, %+ld kB per "
                "session)\n", before, after, after - before, (after - before) / 100);
    // Nothing is held: the editors keep names, the tables keep their rows and the document's
    // history is budgeted. A megabyte a session would be 100 MB and is nowhere near the figure.
    CHECK(after - before < 100 * 1024);
    // And the editor is still the right size for the document it ended on.
    CHECK(f.node()->connection_table()->rowCount() == 400);
    CHECK(f.diagram()->layout().modules.size() == 200);
}
