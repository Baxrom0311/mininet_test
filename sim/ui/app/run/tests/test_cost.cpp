// What this editor costs on a real document, and what it does when something goes wrong.
//
// Every case here is tagged `[cost]`. They are measurements first and assertions second, and the
// assertions are deliberately RATIOS rather than absolute times wherever the machine's load
// could move the figure: this server carries other agents' builds, and a test that fails because
// somebody else started a link step is a test that gets disabled. Where an absolute bound is
// used it is far above the measured figure and the measured figure is printed beside it, so a
// reader of a failure can see which of the two moved.
//
// The figures these print are in sim/docs/ui-run.md section 7, with the build each came from.
#include <QApplication>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QTableWidget>
#include <QTreeWidget>
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "cost_fixture.hpp"
#include "netlab/ui/commands.hpp"
#include "netlab/ui/frame/host.hpp"
#include "netlab/ui/run/run_editor.hpp"
#include "netlab/ui/scenario_commands.hpp"
#include "qt_events.hpp"
#include "run_fixture.hpp"

using netlab::model::Model;
using netlab::ui::run::RunDialog;
using netlab::ui::run::RunEditor;
using netlab::ui::run::test::campus;
using netlab::ui::run::test::median_ms;
using netlab::ui::run::test::ms_since;
using netlab::ui::run::test::pump;
using netlab::ui::run::test::rss_kb;
using netlab::ui::run::test::TempDir;
using netlab::ui::run::test::write_many_vectors;
namespace ui = netlab::ui;
namespace model = netlab::model;

namespace {

// The same shape as `test_run_dialog.cpp`'s harness, over whatever model is handed to it.
class CostHarness {
public:
    explicit CostHarness(Model m, const std::string& tag = "cost")
        : dir_(tag), host_(ui::Document(std::move(m))) {
        model_path_ = dir_.file("m.nlm");
        netlab::ui::run::DocumentFile file;
        file.path = [this] { return host_.document().path(); };
        file.modified = [this] { return host_.document().modified(); };
        file.save = [this] {
            const auto saved =
                host_.document().path().empty() ? host_.save_as(model_path_) : host_.save();
            return saved.has_value();
        };
        editor_ = std::make_unique<RunEditor>(host_, file);
        host_.set_observer(
            [this](ui::frame::ChangeScope scope) { editor_->document_changed(scope); });
        editor_->resize(1000, 700);
        editor_->show();
        editor_->dialog()->resize(900, 900);
        editor_->dialog()->show();
        pump();
    }

    ui::frame::FrameHost& host() { return host_; }
    RunEditor& editor() { return *editor_; }
    RunDialog& dialog() { return *editor_->dialog(); }
    const TempDir& dir() const { return dir_; }

private:
    TempDir dir_;
    ui::frame::FrameHost host_;
    std::string model_path_;
    std::unique_ptr<RunEditor> editor_;
};

void report(const char* what, double ms) {
    std::printf("[cost] %-58s %9.2f ms\n", what, ms);
    std::fflush(stdout);
}

}  // namespace

// --- one notification, one click, one scope change ---------------------------------------------

TEST_CASE("one edit of a campus document costs the dialog a bounded amount", "[cost]") {
    // 2000 nodes, 4000 links, 2000 statistic selections and 500 overrides: a campus model whose
    // scenario records something on every node, which is the ordinary way a user asks for a
    // throughput figure per building.
    CostHarness h(campus(2000, 4000, 2000, 500));

    const double edited = median_ms(7, [&h] {
        h.editor().document_changed(ui::frame::ChangeScope::Edited);
    });
    const double metadata = median_ms(7, [&h] {
        h.editor().document_changed(ui::frame::ChangeScope::Metadata);
    });
    const double reloaded = median_ms(3, [&h] {
        h.editor().document_changed(ui::frame::ChangeScope::Reloaded);
    });
    report("document_changed(Edited), 2000 nodes / 2000 stats", edited);
    report("document_changed(Metadata)", metadata);
    report("document_changed(Reloaded)", reloaded);

    // The same document with nothing in the scenario and no objects to override: what the
    // dialog costs per edit when the DOCUMENT is small is the baseline the figure above has to
    // be compared against, because the frame's validation is in neither.
    CostHarness small(campus(4, 4, 1, 0), "cost_small");
    const double small_edited = median_ms(7, [&small] {
        small.editor().document_changed(ui::frame::ChangeScope::Edited);
    });
    report("document_changed(Edited), 4 nodes / 1 stat", small_edited);
    std::printf("[cost] edit cost ratio campus/small: %.1fx\n", edited / std::max(small_edited, 1e-3));
    std::fflush(stdout);

    // An interactive editor has about 16 ms of budget for a frame. One notification is allowed
    // to cost more than that in the sanitized development build, but not a hundred times more:
    // a user dragging a node on the canvas produces one of these per mouse move. Before the
    // caches in `rebuild_statistics` and `rebuild_override_targets` this was 875 ms.
    CHECK(edited < 120.0);
    // `File > Open` is one of these, and it is allowed to cost more than an edit - but a second
    // and a half of it was the whole statistic table built twice over. It was 1720 ms.
    CHECK(reloaded < 400.0);
}

TEST_CASE("where one edit's cost is", "[cost]") {
    // The same notification against documents that are big in one dimension at a time, so that
    // the 2000-node figure can be attributed rather than guessed at.
    struct Case {
        const char* what;
        int nodes, links, stats, overrides;
    };
    for (const Case& c : {Case{"nothing big", 4, 4, 1, 0},
                          Case{"2000 nodes, 4000 links, no selections", 2000, 4000, 0, 0},
                          Case{"4 nodes, 2000 statistic selections", 4, 4, 2000, 0},
                          Case{"500 nodes, 500 overrides", 500, 500, 1, 500},
                          Case{"all of it", 2000, 4000, 2000, 500}}) {
        CostHarness h(campus(c.nodes, c.links, c.stats, c.overrides), "cost_break");
        const double ms =
            median_ms(5, [&h] { h.editor().document_changed(ui::frame::ChangeScope::Edited); });
        std::printf("[cost] per-edit, %-42s %9.2f ms\n", c.what, ms);
        std::fflush(stdout);
    }
}

TEST_CASE("one real click on a campus document", "[cost]") {
    CostHarness h(campus(2000, 4000, 2000, 500));
    auto* scope = h.dialog().findChild<QLineEdit*>(QStringLiteral("run.stat_scope"));
    auto* name = h.dialog().findChild<QLineEdit*>(QStringLiteral("run.stat_name"));
    auto* add = h.dialog().findChild<QPushButton*>(QStringLiteral("run.add_statistic"));
    REQUIRE(scope != nullptr);
    REQUIRE(name != nullptr);
    REQUIRE(add != nullptr);
    scope->setText(QStringLiteral("n7"));
    name->setText(QStringLiteral("a statistic nobody has"));
    pump();

    const auto t0 = std::chrono::steady_clock::now();
    netlab::ui::run::test::click(add);
    const double clicked = ms_since(t0);
    report("one click: add a statistic (command + every rebuild)", clicked);

    const auto t1 = std::chrono::steady_clock::now();
    REQUIRE(h.host().undo());
    pump();
    const double undone = ms_since(t1);
    report("one Edit > Undo of it", undone);
    // The click adds a row, so the table really is rebuilt from the row it changed onwards; the
    // undo takes it away again. Before the fix these were 756 ms and 403 ms.
    CHECK(clicked < 400.0);
    CHECK(undone < 200.0);
}

TEST_CASE("one scope change: selecting the other scenario", "[cost]") {
    Model m = campus(2000, 4000, 2000, 500);
    model::Scenario other = m.scenarios.front();
    other.name = "loaded";
    m.scenarios.push_back(other);
    CostHarness h(std::move(m));

    const double change = median_ms(5, [&h] {
        h.dialog().select_scenario(h.dialog().scenario() == QStringLiteral("base")
                                       ? QStringLiteral("loaded")
                                       : QStringLiteral("base"));
        pump();
    });
    report("one scope change (scenario), 2000 selections each", change);
    // Two scenarios whose selection lists are IDENTICAL, which is what a second scenario of the
    // same experiment is: the table's rows do not change and the cache says so, so the cost is
    // the scan and not the table. It was 582 ms.
    CHECK(change < 150.0);
}

// --- is anything quadratic? --------------------------------------------------------------------

TEST_CASE("the dialog's cost per edit is linear in the document, not quadratic", "[cost]") {
    // Four sizes an order of magnitude apart in total. If the cost per notification is linear the
    // ratio between the two biggest is about the ratio of their sizes; a quadratic is the square
    // of it, and at these sizes the two are 4x apart, which no amount of machine noise reaches.
    struct Point {
        int nodes, links, stats;
        double ms;
    };
    std::vector<Point> points{{500, 1000, 500, 0}, {1000, 2000, 1000, 0}, {2000, 4000, 2000, 0},
                              {4000, 8000, 4000, 0}};
    for (Point& p : points) {
        CostHarness h(campus(p.nodes, p.links, p.stats, 0), "cost_lin");
        p.ms = median_ms(9, [&h] { h.editor().document_changed(ui::frame::ChangeScope::Edited); });
        std::printf("[cost] per-edit, %5d nodes %5d links %5d stats: %9.2f ms (%.5f ms/node)\n",
                    p.nodes, p.links, p.stats, p.ms, p.ms / static_cast<double>(p.nodes));
        std::fflush(stdout);
    }
    // The COST PER OBJECT across the whole eight-fold range, not the ratio of two adjacent
    // points. Two points a factor of two apart are two numbers of a few milliseconds each on a
    // machine carrying other agents' builds, and their ratio flakes; the per-object cost over a
    // range of eight averages the noise and is the quantity the question is actually about.
    // Linear holds it flat, a quadratic multiplies it by eight.
    const double first = points.front().ms / static_cast<double>(points.front().nodes);
    const double last = points.back().ms / static_cast<double>(points.back().nodes);
    const double growth = last / std::max(first, 1e-9);
    std::printf("[cost] eight times the document multiplies the cost PER OBJECT by %.2f\n", growth);
    std::fflush(stdout);
    // Flat is 1.0. Before the caches, over the four-fold range this test used to cover, the cost
    // per node rose from 0.175 ms to 0.395 ms - a factor of 2.26, and still climbing at the top
    // of the range, which is what a quadratic looks like before it dominates.
    CHECK(growth < 1.8);
}

TEST_CASE("the dialog's cost per edit is linear in the size of the schema", "[cost]") {
    // The dimension nobody expects: the number of ATTRIBUTES a node model declares. The override
    // area offers the promoted ones of whatever object is chosen, so a schema with a thousand
    // tunables is a thousand rows of work per notification if nothing caches.
    for (const int attrs : {25, 100, 400, 1600}) {
        CostHarness h(campus(200, 200, 50, 0, attrs), "cost_schema");
        const double ms =
            median_ms(9, [&h] { h.editor().document_changed(ui::frame::ChangeScope::Edited); });
        std::printf("[cost] per-edit, schema of %5d attributes: %9.2f ms\n", attrs, ms);
        std::fflush(stdout);
        // An ABSOLUTE bound, and no ratio: at these sizes the optimised build's figure is at the
        // resolution of the clock, and a ratio of two numbers at the clock's floor measures the
        // clock. What discriminates is that refilling the attribute combo on every notification
        // cost 21.7 ms per edit at the biggest of these schemas.
        if (attrs == 1600) CHECK(ms < 5.0);
    }
}

TEST_CASE("the statistic list of a run is linear in the number of statistics", "[cost]") {
    // A campus run records a series per statistic per module. The viewer lists all of them, and
    // the list is where "no row limit" would show up as a quadratic.
    const TempDir dir("cost_vectors");
    double per_row_first = 0;
    double biggest = 0;
    for (const int vectors : {500, 1000, 2000, 4000}) {
        const std::filesystem::path run = dir.path() / ("run-" + std::to_string(vectors));
        write_many_vectors(run, vectors, 4);
        CostHarness h(campus(4, 4, 1, 0), "cost_vlist");
        const auto t0 = std::chrono::steady_clock::now();
        REQUIRE(h.editor().results()->open(QString::fromStdString(run.string())));
        const double ms = ms_since(t0);
        const double per_row = ms / static_cast<double>(vectors);
        std::printf("[cost] ResultsView::open, %5d sample series listed: %9.2f ms (%.4f ms/row)\n",
                    vectors, ms, per_row);
        std::fflush(stdout);
        CHECK(h.editor().results()->statistic_names().size() >= vectors);
        if (vectors == 500) per_row_first = per_row;
        if (vectors == 4000) {
            const double growth = per_row / std::max(per_row_first, 1e-9);
            std::printf("[cost] eight times the series count multiplies the cost PER ROW by %.2f\n",
                        growth);
            std::fflush(stdout);
            biggest = ms;
            // The per-row figure, across an eight-fold range, for the same reason as the
            // document's. This one was already flat before the change and is here because "a
            // list with no row limit" is one of the questions this review had to answer: the
            // answer is that the list has no limit and does not need one.
            CHECK(growth < 3.0);
        }
    }
    report("ResultsView::open, 4000 series", biggest);
}

// --- the plot, which is what a resize costs ----------------------------------------------------

TEST_CASE("resizing the plot does not re-walk the whole series", "[cost]") {
    const TempDir dir("cost_plot");
    const std::filesystem::path run = dir.path() / "run";
    std::vector<std::pair<std::int64_t, double>> samples;
    samples.reserve(400000);
    for (int i = 0; i < 400000; ++i) {
        samples.emplace_back(1000LL * (i + 1), static_cast<double>(i % 97));
    }
    netlab::ui::run::test::write_series_run(run, "n1.proc", "throughput", samples);

    CostHarness h(campus(4, 4, 1, 0), "cost_plotdoc");
    REQUIRE(h.editor().results()->open(QString::fromStdString(run.string())));
    REQUIRE(h.editor().results()->show_first_series());
    REQUIRE(h.editor().results()->series().samples.size() == samples.size());
    auto* plot = h.editor().results()->plot();
    REQUIRE(plot != nullptr);
    plot->resize(600, 160);
    pump();
    plot->repaint();

    // A drag of the splitter, or of the window's edge, is one of these per pixel.
    int width = 600;
    const double step = median_ms(20, [&plot, &width] {
        width = width == 600 ? 601 : 600;
        plot->resize(width, 160);
        plot->repaint();
    });
    report("one resize step of the plot, 400000 samples", step);

    // And a repaint at an unchanged size, which is every expose event.
    const double same = median_ms(20, [&plot] { plot->repaint(); });
    report("one repaint of the plot at an unchanged size", same);

    std::printf("[cost] a resize step costs %.1fx a repaint\n", step / std::max(same, 1e-3));
    std::fflush(stdout);
    // A resize must not cost a full pass over the series. 400000 samples is a tenth of a second
    // in this build; the envelope it is reduced to is four thousand buckets.
    CHECK(step < 20.0);
}

// --- memory over a long session ----------------------------------------------------------------

TEST_CASE("a hundred open-edit-undo-redo-reload cycles do not grow the editor", "[cost]") {
    CostHarness h(campus(400, 800, 200, 20), "cost_mem");
    const TempDir dir("cost_mem_runs");
    const std::filesystem::path run = dir.path() / "run";
    netlab::ui::run::test::write_series_run(run, "n1.proc", "throughput", {{1000, 1.0}, {2000, 2.0}});

    const auto cycle = [&] {
        REQUIRE(h.host().submit(std::make_unique<ui::SetScenarioSeed>("base", 99)) ==
                ui::EditError::Ok);
        pump();
        REQUIRE(h.host().undo());
        pump();
        REQUIRE(h.host().redo());
        pump();
        h.editor().results()->open(QString::fromStdString(run.string()));
        h.editor().results()->show_first_series();
        h.host().reset(ui::Document(campus(400, 800, 200, 20)));
        pump();
    };

    for (int i = 0; i < 10; ++i) cycle();  // let every allocator arena settle first
    const std::size_t before = rss_kb();
    const std::size_t widgets_before =
        static_cast<std::size_t>(h.dialog().findChildren<QComboBox*>().size());
    for (int i = 0; i < 100; ++i) cycle();
    const std::size_t after = rss_kb();
    const std::size_t widgets_after =
        static_cast<std::size_t>(h.dialog().findChildren<QComboBox*>().size());

    std::printf("[cost] 100 cycles: RSS %zu -> %zu KiB (%+lld KiB), QComboBox children %zu -> %zu\n",
                before, after, static_cast<long long>(after) - static_cast<long long>(before),
                widgets_before, widgets_after);
    std::fflush(stdout);

    // The widget count is the sharp one: the statistic table is rebuilt from the document on
    // every notification and puts a combo box in every row, so a rebuild that does not take the
    // previous row's widget with it leaves one behind per row per edit.
    CHECK(widgets_after <= widgets_before + 4);
    // 100 cycles of a 400-node document must not cost 200 MB. The undo stack is emptied by each
    // reload, so what is left to grow is this library's own.
    CHECK(after < before + 200u * 1024u);
}

// --- what it does when something goes wrong ----------------------------------------------------

TEST_CASE("a run of a document that has since been closed does not fill the viewer") {
    // The one in-flight case `document_changed(Reloaded)` cannot deal with on its own. Closing
    // the viewer at the moment of the reload is right and is already tested; what this adds is
    // that the run which was still going must not put its results there when it ends, because
    // they belong to the document that was closed - which is the one thing section 3 of
    // sim/docs/ui-run.md says a results viewer must not do.
    CostHarness h(campus(4, 4, 1, 0), "cost_outlive");
    h.dialog().simulator_field()->setText(QString::fromLatin1(netlab::ui::run::test::simulator()));
    const QString out = QString::fromStdString(h.dir().file("outlived"));
    h.dialog().out_dir_field()->setText(out);
    // Long enough that the child cannot have finished by the time the next two lines have run,
    // and short enough that it finishes on its own and writes a COMPLETE results directory -
    // which is what makes this test about the defect rather than about a torn file.
    REQUIRE(h.host().submit(std::make_unique<ui::SetScenarioDuration>(
                "base", netlab::SimTime::from_seconds(0.5))) == ui::EditError::Ok);
    pump();

    netlab::ui::run::test::click(h.dialog().run_button());
    // If this fails the simulation outran the test rather than the editor misbehaving, and the
    // failure says so instead of passing quietly.
    REQUIRE(h.editor().controller().busy());
    // `File > Open`: a different document, while the run is still going.
    h.host().reset(ui::Document(campus(4, 4, 1, 0)));
    pump();
    CHECK(h.editor().results()->statistic_names().isEmpty());
    // The run is NOT stopped: it is a run of a file, and that file is still on disk.
    CHECK(h.editor().controller().busy());

    REQUIRE(netlab::ui::run::test::pump_until([&h] { return !h.editor().controller().busy(); },
                                              180'000));
    pump();
    CHECK(h.editor().controller().state() == netlab::ui::RunState::Finished);
    // It ended well and what it wrote stayed out of the viewer, with the banner saying why.
    CHECK(h.editor().results()->statistic_names().isEmpty());
    CHECK(h.editor().results()->run_dir().isEmpty());
    const QString banner = h.editor().findChild<QLabel*>(QStringLiteral("run.banner"))->text();
    CHECK(banner.contains(QStringLiteral("has since been closed")));
    // And the directory it wrote really is one the viewer would have shown: without the fix
    // these are the numbers that would be on screen under the new document's name.
    CHECK(h.editor().results()->open(out));
    CHECK_FALSE(h.editor().results()->statistic_names().isEmpty());
}

TEST_CASE("nothing the dialog can set changes what a run produces") {
    // The determinism rule of sim/CONTRACT.md, aimed at this editor: the same scenario and the
    // same seed must produce the same series, and the interface must not be able to move that.
    // Two fields of this dialog are NOT saved with the document and are therefore the two that
    // could - the THREAD COUNT, which the contract says changes nothing, and the fact that this
    // dialog always asks for `--progress`, which steps the kernel in windows and so cuts a run
    // differently from a plain command-line run of the same scenario.
    //
    // Both runs below are real simulations of the same saved file, started through the dialog.
    CostHarness h(campus(4, 4, 1, 0), "cost_determinism");
    h.dialog().simulator_field()->setText(QString::fromLatin1(netlab::ui::run::test::simulator()));
    auto* threads = h.dialog().findChild<QSpinBox*>(QStringLiteral("run.threads"));
    REQUIRE(threads != nullptr);

    const auto run_into = [&h](const QString& dir, int thread_count) {
        auto* box = h.dialog().findChild<QSpinBox*>(QStringLiteral("run.threads"));
        box->setValue(thread_count);
        h.dialog().out_dir_field()->setText(dir);
        pump();
        REQUIRE(h.dialog().start_run());
        REQUIRE(netlab::ui::run::test::pump_until(
            [&h] { return !h.editor().controller().busy(); }, 180'000));
        REQUIRE(h.editor().controller().state() == netlab::ui::RunState::Finished);
    };

    const QString one = QString::fromStdString(h.dir().file("threads1"));
    const QString four = QString::fromStdString(h.dir().file("threads4"));
    run_into(one, 1);
    run_into(four, 4);

    // Byte-for-byte, on everything that is a result. The manifest is deliberately left out of
    // this comparison: `sim/modules/cli/src/run.cpp` records the thread count in it on purpose,
    // as a diagnostic of how the run was driven, and says so.
    const auto bytes = [](const std::filesystem::path& p) {
        std::ifstream in(p, std::ios::binary);
        REQUIRE(in.good());
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    };
    const std::filesystem::path a(one.toStdString());
    const std::filesystem::path b(four.toStdString());
    REQUIRE(std::filesystem::exists(a / "scalars.bin"));
    CHECK(bytes(a / "scalars.bin") == bytes(b / "scalars.bin"));
    int compared = 0;
    for (const auto& entry : std::filesystem::directory_iterator(a / "vectors")) {
        const std::filesystem::path other = b / "vectors" / entry.path().filename();
        REQUIRE(std::filesystem::exists(other));
        CHECK(bytes(entry.path()) == bytes(other));
        ++compared;
    }
    // The scenario's one real selection produced one, so there is something to have compared.
    CHECK(compared >= 1);

    // And the same file run WITHOUT `--progress`, which is what a plain command-line run of the
    // same scenario is. The dialog always asks for progress (it has a bar to fill), and
    // `--progress` steps the kernel, so if that changed the series then the interface would be
    // producing numbers nobody could reproduce from the command line.
    const QString plain = QString::fromStdString(h.dir().file("noprogress"));
    netlab::ui::RunRequest r = h.dialog().request();
    r.progress = false;
    r.threads = 1;
    r.out_dir = plain.toStdString();
    QString error;
    REQUIRE(h.editor().controller().start(r, &error));
    REQUIRE(netlab::ui::run::test::pump_until([&h] { return !h.editor().controller().busy(); },
                                              180'000));
    REQUIRE(h.editor().controller().state() == netlab::ui::RunState::Finished);
    const std::filesystem::path c(plain.toStdString());
    CHECK(bytes(a / "scalars.bin") == bytes(c / "scalars.bin"));
    for (const auto& entry : std::filesystem::directory_iterator(a / "vectors")) {
        const std::filesystem::path other = c / "vectors" / entry.path().filename();
        REQUIRE(std::filesystem::exists(other));
        CHECK(bytes(entry.path()) == bytes(other));
    }
}

TEST_CASE("a subnet chain a hundred thousand deep does not take the dialog with it") {
    // The shape that overflowed the frame's stack: a ~4 MB file the loader would refuse but
    // `ui::Document` holds anyway, because an editor has to be able to show what it is given.
    // Nothing in this library walks the subnet tree, and this is the test that says so rather
    // than the absence of a recursive function saying it.
    model::Model m = campus(4, 4, 1, 0);
    m.subnets.clear();
    for (int i = 0; i < 100000; ++i) {
        model::Subnet s;
        s.name = "s" + std::to_string(i);
        s.parent = i == 0 ? std::string() : ("s" + std::to_string(i - 1));
        m.subnets.push_back(std::move(s));
    }
    m.nodes.front().subnet = "s99999";
    CostHarness h(std::move(m), "cost_deep");
    CHECK(h.dialog().scenario() == QStringLiteral("base"));
    // And one notification of it, which is where a walk would be.
    h.editor().document_changed(ui::frame::ChangeScope::Edited);
    CHECK(h.dialog().statistics_table()->rowCount() == 1);
    // The deep chain is the document's business; the dialog's job is to still be here.
    CHECK(h.editor().results()->statistic_names().isEmpty());
}

// --- lifetime ----------------------------------------------------------------------------------

TEST_CASE("the run dialog is destroyed before the controller it talks to", "[cost]") {
    // `~RunDialog` has a body for a reason the comment on it explains, and that body calls
    // `controller_.disconnect(this)`. The controller is a MEMBER of the editor and the dialog is
    // a Qt CHILD of it, so unless the editor says otherwise the member goes first and the
    // dialog's destructor then reaches into an object that is already gone.
    //
    // The order is the assertion, rather than the sanitizer's report of the consequence: a
    // use-after-destruction inside one still-live allocation is exactly what ASan cannot see.
    TempDir dir("cost_order");
    ui::frame::FrameHost host{ui::Document(campus(4, 4, 1, 0))};
    netlab::ui::run::DocumentFile file;
    file.path = [&host] { return host.document().path(); };
    file.modified = [&host] { return host.document().modified(); };
    file.save = [] { return false; };

    std::vector<std::string> order;
    {
        auto editor = std::make_unique<RunEditor>(host, file);
        QObject::connect(editor->dialog(), &QObject::destroyed, editor->dialog(),
                         [&order] { order.push_back("dialog"); });
        QObject::connect(&editor->controller(), &QObject::destroyed, &editor->controller(),
                         [&order] { order.push_back("controller"); });
        editor->show();
        editor->dialog()->show();
        pump();
        // The focus is in a line edit of the dialog, which is the state that made the
        // destructor's body necessary in the first place.
        editor->dialog()->seed_field()->setFocus();
        pump();
    }
    REQUIRE(order.size() == 2);
    CHECK(order[0] == "dialog");
    CHECK(order[1] == "controller");
}
