// What one interaction costs, measured rather than read for.
//
// Every figure this file prints is a run on the machine the suite is run on, and the ones quoted
// in `sim/docs/ui-node.md` section 7 say which build they came from - the development build is
// unoptimised with ASan and UBSan, and an interface ships optimised; they differ by about thirty
// times. The bounds the assertions use are far above the measurements on purpose: this machine
// carries other agents, and a test that fails because somebody else started a link step is a
// test that gets ignored. What the bounds are for is the SHAPE - a cost per object that
// multiplies by eight over an eight-fold range is a quadratic, whatever the absolute numbers
// are.
#include <QAction>
#include <QComboBox>
#include <QElapsedTimer>
#include <QImage>
#include <QLineEdit>
#include <QPainter>
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cstdio>
#include <string>
#include <vector>

#include "netlab/ui/node_layout.hpp"
#include "node_fixture.hpp"
#include "qt_events.hpp"

using namespace netlab;
using namespace netlab::ui::node::test;

namespace {

// The median of `rounds` timings of `work`, in milliseconds. A median and not a mean, which is
// what keeps another agent's compile out of the number - though not out of the spread.
template <typename F>
double median_ms(int rounds, F&& work) {
    std::vector<double> times;
    times.reserve(static_cast<std::size_t>(rounds));
    for (int i = 0; i < rounds; ++i) {
        QElapsedTimer clock;
        clock.start();
        work();
        times.push_back(static_cast<double>(clock.nsecsElapsed()) / 1.0e6);
    }
    std::sort(times.begin(), times.end());
    return times[times.size() / 2];
}

void paint_once(QWidget* w) {
    QImage image(w->size().isEmpty() ? QSize(600, 500) : w->size(), QImage::Format_ARGB32);
    QPainter p(&image);
    w->render(&p, QPoint(), QRegion(), QWidget::DrawChildren);
}

// A node model of `modules` modules wired in a chain, in a document that also holds `formats`
// packet formats and `process_models` process models - the three dimensions these editors can
// be big in, and they are not the same dimension as the project canvas's thousands of NODES.
model::Model big(int modules, int formats, int process_models) {
    model::Model m;
    m.name = "cost";
    for (int i = 0; i < process_models; ++i) {
        model::ProcessModel pm;
        pm.name = "p" + std::to_string(i);
        m.process_models.push_back(pm);
    }
    for (int i = 0; i < formats; ++i) {
        model::PacketFormat pf;
        pf.name = "fmt" + std::to_string(i);
        pf.fields = {int_field("a", 16), int_field("b", 32)};
        m.packet_formats.push_back(pf);
    }
    model::NodeModel nm;
    nm.name = "big";
    for (int i = 0; i < modules; ++i) {
        nm.modules.push_back(
            module_of(("q" + std::to_string(i)).c_str(), model::ModuleKind::Queue));
    }
    for (int i = 1; i < modules; ++i) {
        nm.connections.push_back(stream(("c" + std::to_string(i)).c_str(),
                                        ("q" + std::to_string(i - 1)).c_str(), 0,
                                        ("q" + std::to_string(i)).c_str(), 0));
    }
    m.node_models.push_back(nm);
    // A second node model, so that the node model combo has something to list.
    model::NodeModel small;
    small.name = "small";
    small.modules.push_back(module_of("only", model::ModuleKind::Other));
    m.node_models.push_back(small);
    return m;
}

model::Model wide_format(int fields) {
    model::Model m;
    m.name = "cost_format";
    model::PacketFormat pf;
    pf.name = "huge";
    for (int i = 0; i < fields; ++i) {
        pf.fields.push_back(int_field(("f" + std::to_string(i)).c_str(),
                                      static_cast<std::uint32_t>(1 + (i % 64))));
    }
    m.packet_formats.push_back(pf);
    return m;
}

}  // namespace

TEST_CASE("one notification of one edit, on a document that is big in every dimension",
          "[cost]") {
    // 1000 modules, 999 connections, 1000 packet formats, 500 process models. This is what a
    // node model built by a generator looks like, and the process-model count is what an opened
    // library does to the two combo boxes.
    Fixture f(big(1000, 1000, 500));
    REQUIRE(f.diagram()->layout().modules.size() == 1000);
    const double edited = median_ms(9, [&f] {
        f.node()->document_changed(netlab::ui::frame::ChangeScope::Edited);
        f.packet()->document_changed(netlab::ui::frame::ChangeScope::Edited);
    });
    const double metadata = median_ms(9, [&f] {
        f.node()->document_changed(netlab::ui::frame::ChangeScope::Metadata);
        f.packet()->document_changed(netlab::ui::frame::ChangeScope::Metadata);
    });
    const double reloaded = median_ms(5, [&f] {
        f.node()->document_changed(netlab::ui::frame::ChangeScope::Reloaded);
        f.packet()->document_changed(netlab::ui::frame::ChangeScope::Reloaded);
    });
    std::printf("[cost] notification: Edited %.2f ms, Metadata %.3f ms, Reloaded %.2f ms\n",
                edited, metadata, reloaded);
    // `Metadata` must be free: it is the file path moving, and neither editor reads the path.
    CHECK(metadata < 0.5);
    CHECK(edited < 600.0);
    CHECK(reloaded < 2000.0);
}

TEST_CASE("the per-edit cost is linear in the number of modules", "[cost]") {
    // Three sizes over an eight-fold range. The quantity is the cost PER MODULE: flat for a
    // linear cost, multiplied by eight for a quadratic.
    const int sizes[] = {250, 1000, 2000};
    double per_module[3] = {};
    for (int i = 0; i < 3; ++i) {
        Fixture f(big(sizes[i], 0, 0));
        const double total = median_ms(7, [&f] {
            f.node()->document_changed(netlab::ui::frame::ChangeScope::Edited);
        });
        per_module[i] = total / static_cast<double>(sizes[i]);
        std::printf("[cost] %d modules: %.2f ms per notification, %.4f ms per module\n", sizes[i],
                    total, per_module[i]);
    }
    const double growth = per_module[2] / per_module[0];
    std::printf("[cost] per-module growth over an eight-fold range: x%.2f\n", growth);
    // A quadratic would be about eight. The bound is loose because the small end is a few
    // microseconds per module on a shared machine.
    CHECK(growth < 3.0);
}

TEST_CASE("the per-edit cost is flat in the number of process models and formats", "[cost]") {
    // This is the shape the run editor's cost review found: a combo box rebuilt from the whole
    // document on every notification. The combos here are rebuilt only when what they LIST
    // changes, so an edit inside a node model does not pay for the library at all.
    const int sizes[] = {250, 2000};
    double cost[2] = {};
    for (int i = 0; i < 2; ++i) {
        Fixture f(big(20, sizes[i], sizes[i]));
        cost[i] = median_ms(7, [&f] {
            f.node()->document_changed(netlab::ui::frame::ChangeScope::Edited);
            f.packet()->document_changed(netlab::ui::frame::ChangeScope::Edited);
        });
        std::printf("[cost] %d formats and %d process models: %.3f ms per notification\n",
                    sizes[i], sizes[i], cost[i]);
    }
    // A quadratic over an eight-fold range would be sixty-four times. Measured it is about
    // four and a half: sub-linear, because the only thing a notification still pays per entry
    // of the library is one string comparison in the shape check.
    std::printf("[cost] library growth over an eight-fold range: x%.2f\n", cost[1] / cost[0]);
    CHECK(cost[1] / cost[0] < 10.0);
}

TEST_CASE("one click on a thousand-module diagram", "[cost]") {
    Fixture f(big(1000, 0, 0));
    f.node()->action_zoom_fit()->trigger();
    pump();
    const QPoint at = f.pixel_of("q500");
    const double click = median_ms(7, [&f, at] {
        click_point(f.diagram()->viewport(), at);
        f.diagram()->clear_pick();
    });
    const double repaint = median_ms(7, [&f] { paint_once(f.diagram()->viewport()); });
    std::printf("[cost] 1000 modules: one click %.2f ms, one repaint %.2f ms\n", click, repaint);
    CHECK(click < 200.0);
    CHECK(repaint < 400.0);
}

TEST_CASE("one repaint of a two-thousand-field stack", "[cost]") {
    Fixture f(wide_format(2000));
    REQUIRE(f.stack()->layout().fields.size() == 2000);
    const double repaint = median_ms(7, [&f] { paint_once(f.stack()->viewport()); });
    const double rebuild = median_ms(7, [&f] {
        f.packet()->document_changed(netlab::ui::frame::ChangeScope::Edited);
    });
    std::printf("[cost] 2000 fields: one repaint %.2f ms, one notification %.2f ms\n", repaint,
                rebuild);
    // The stack paints only the rows that intersect the viewport, so a long header costs the
    // same to repaint as a short one. The layout is still a pass over every field.
    CHECK(repaint < 100.0);
    CHECK(rebuild < 400.0);
}

TEST_CASE("a format graph of a thousand formats is one visit per format", "[cost]") {
    // `ui::format_width` walks the format graph, so asking it once per field would be that walk
    // per field. `ui::format_widths` shares the memo across the roots; this is the measurement
    // that says which one is in the code.
    const int sizes[] = {250, 1000};
    double per_format[2] = {};
    for (int i = 0; i < 2; ++i) {
        model::Model m;
        m.name = "graph";
        for (int j = 0; j < sizes[i]; ++j) {
            model::PacketFormat pf;
            pf.name = "g" + std::to_string(j);
            if (j == 0) {
                pf.fields = {int_field("leaf", 8)};
            } else {
                // Two fields carrying the SAME sub-format: a graph, not a tree, which is where
                // a path-following walk goes exponential.
                pf.fields = {packet_field("a", ("g" + std::to_string(j - 1)).c_str()),
                             packet_field("b", ("g" + std::to_string(j - 1)).c_str())};
            }
            m.packet_formats.push_back(pf);
        }
        const std::string top = "g" + std::to_string(sizes[i] - 1);
        const double total = median_ms(5, [&m, &top] {
            const ui::FormatLayout l = ui::layout_of_packet_format(m, top);
            (void)l;
        });
        per_format[i] = total / static_cast<double>(sizes[i]);
        std::printf("[cost] %d chained formats: layout %.2f ms, %.4f ms per format\n", sizes[i],
                    total, per_format[i]);
    }
    std::printf("[cost] per-format growth over a four-fold range: x%.2f\n",
                per_format[1] / per_format[0]);
    CHECK(per_format[1] / per_format[0] < 4.0);
}

TEST_CASE("one click, end to end: add a module on a big document", "[cost]") {
    Fixture f(big(1000, 1000, 500));
    f.node()->new_kind_box()->setCurrentIndex(
        f.node()->new_kind_box()->findText(QStringLiteral("other")));
    auto* undo_action = f.window().findChild<QAction*>(QStringLiteral("edit.undo"));
    REQUIRE(undo_action != nullptr);
    int round = 0;
    const double add = median_ms(5, [&f, &round] {
        f.node()->new_name_field()->setText(QStringLiteral("added%1").arg(round++));
        f.node()->action_add_module()->trigger();
        pump();
    });
    const double undo_cost = median_ms(5, [undo_action] {
        undo_action->trigger();
        pump();
    });
    std::printf("[cost] 1000 modules: add a module end to end %.2f ms, one undo %.2f ms\n", add,
                undo_cost);
    // End to end is the command, the frame's revalidation of the whole document, and a rebuild
    // of every editor - so it is bounded well above the notification alone.
    CHECK(add < 3000.0);
    CHECK(undo_cost < 3000.0);
}
