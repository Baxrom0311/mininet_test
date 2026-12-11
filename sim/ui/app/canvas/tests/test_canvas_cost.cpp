// What the canvas costs on a real document, and what grows faster than the document does.
//
// The branch's own `[scale]` case measures a click, a repaint, a layout and a drag. This file is
// the rest of the bill, written by the review that went looking for the gestures nobody had
// priced: a placement, a delete of what is selected, a zoom, a scope change, a breadcrumb over a
// deeply nested document, a palette with more rows than a window can show, and what a hundred
// rounds of editing and reloading do to the process's memory.
//
// Two kinds of case live here and they are not the same kind of test:
//
//  * the DEFENCES, which assert. Each of them fails without the fix beside it, and each asserts a
//    SHAPE - a ratio between two measurements taken seconds apart on the same machine, or a count
//    of something that is not a time at all - because this machine is shared with other agents
//    and a threshold in milliseconds fails on a busy afternoon and passes at night.
//  * the MEASUREMENTS, which print. Every figure says which build it came from, and
//    `sim/docs/ui-canvas.md` section 8.1 carries them in pairs.
#include "canvas_fixture.hpp"

#include <QElapsedTimer>
#include <QListWidget>
#include <QPixmap>
#include <catch2/catch_test_macros.hpp>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include <QTemporaryDir>

#include "netlab/model/io.hpp"
#include "netlab/ui/commands.hpp"
#include "netlab/ui/palette.hpp"

using namespace netlab;
using namespace netlab::ui::canvas;
using namespace netlab::ui::canvas::test;
using netlab::ui::ObjectKind;
using netlab::ui::ObjectRef;

namespace {

// Which build these numbers came from, so that a figure can never be quoted without it.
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

// A campus-sized project whose objects carry the names THIS EDITOR gives them (`node_1`,
// `link_1`, ...), which is what a project built by placing things looks like - and which is the
// document the name search was quadratic on.
model::Model campus(std::size_t nodes, std::size_t links) {
    model::Model m;
    m.name = "campus";
    model::NodeModel nm;
    nm.name = "station";
    m.node_models.push_back(nm);
    model::LinkModel lm;
    lm.name = "ptp";
    lm.rate_bps = 1e9;
    m.link_models.push_back(lm);
    for (std::size_t i = 1; i <= nodes; ++i) {
        model::Node n;
        n.name = "node_" + std::to_string(i);
        n.node_model = "station";
        n.x = static_cast<double>((i * 37) % 2000);
        n.y = static_cast<double>((i * 53) % 1500);
        m.nodes.push_back(n);
    }
    for (std::size_t i = 1; i <= links; ++i) {
        model::Link l;
        l.name = "link_" + std::to_string(i);
        l.link_model = "ptp";
        l.a = "node_" + std::to_string(1 + (i % nodes));
        l.b = "node_" + std::to_string(1 + ((i * 7 + 1) % nodes));
        if (l.a == l.b) continue;
        m.links.push_back(l);
    }
    return m;
}

// The same project with names that do not collide with what the editor would call a new object,
// so that a placement's name search finds its first candidate free.
model::Model campus_renamed(std::size_t nodes, std::size_t links) {
    model::Model m = campus(nodes, links);
    const auto renamed = [](const std::string& old) {
        return "wkst" + old.substr(old.find('_') + 1);
    };
    for (model::Node& n : m.nodes) n.name = renamed(n.name);
    for (model::Link& l : m.links) {
        l.a = renamed(l.a);
        l.b = renamed(l.b);
    }
    return m;
}

// A subnet chain `deep` levels long with one node at the bottom. Nothing in the `.nlm` format or
// in `model::validate` limits the nesting, so this is a document a user can be handed.
model::Model chain(std::size_t deep) {
    model::Model m;
    m.name = "deep";
    model::NodeModel nm;
    nm.name = "station";
    m.node_models.push_back(nm);
    std::string parent;
    for (std::size_t i = 0; i < deep; ++i) {
        model::Subnet s;
        s.name = "s" + std::to_string(i);
        s.parent = parent;
        s.x = 100.0;
        s.y = 100.0;
        m.subnets.push_back(s);
        parent = s.name;
    }
    model::Node n;
    n.name = "leaf";
    n.node_model = "station";
    n.subnet = parent;
    m.nodes.push_back(n);
    return m;
}

double ms_since(QElapsedTimer& t) { return static_cast<double>(t.nsecsElapsed()) / 1e6; }

double paint_ms(CanvasView* view, int rounds = 3) {
    QElapsedTimer clock;
    clock.start();
    for (int i = 0; i < rounds; ++i) {
        const QPixmap shot = view->viewport()->grab();
        REQUIRE(!shot.isNull());
    }
    return ms_since(clock) / static_cast<double>(rounds);
}

// Resident set size in KiB, from the kernel rather than from an allocator's own accounting: what
// a long session does to a process is what the operating system says it is holding.
long rss_kib() {
    long size = 0, resident = 0;
    std::FILE* f = std::fopen("/proc/self/statm", "r");
    if (f == nullptr) return 0;
    if (std::fscanf(f, "%ld %ld", &size, &resident) != 2) resident = 0;
    std::fclose(f);
    return resident * 4;  // pages of 4 KiB
}

// Arms the palette with the entry whose row begins with `name`, the way a user does: by selecting
// the row, which is what emits `itemSelectionChanged`.
void arm(CanvasEditor* editor, const QString& name) {
    QListWidget* list = editor->palette_list();
    for (int i = 0; i < list->count(); ++i) {
        if (list->item(i)->text().startsWith(name)) {
            list->setCurrentRow(i);
            return;
        }
    }
    FAIL("no palette row called " << name.toStdString());
}

// An editor that does nothing but COUNT what the frame tells it. A notification per object is the
// cost that made a sheet-sized delete minutes long, and a count is not a time: this is the one
// assertion in the file that cannot fail because the machine is busy.
class CountingEditor final : public frame::Editor {
public:
    explicit CountingEditor(frame::DocumentHost& host) : frame::Editor(host) {}
    QString tab_title() const override { return QStringLiteral("Counter"); }
    void document_changed(frame::ChangeScope scope) override {
        if (scope == frame::ChangeScope::Metadata) return;
        ++told_;
    }
    int told() const { return told_; }
    void reset() { told_ = 0; }

private:
    int told_ = 0;
};

}  // namespace

// --- the defences -------------------------------------------------------------------------

TEST_CASE("deleting a selection is one edit and one notification", "[canvas]") {
    // Before: one command per object, so one revalidation, one selection prune, one notification
    // to every editor and one rebuilt scope PER OBJECT. On a project of 2000 nodes and 4000
    // links, deleting what `Select all` selects measured 337 624 ms in the development build and
    // 10 069 ms optimised - and left one undo entry per object, so the Undo after it brought back
    // one object.
    Fixture f(campus(40, 60));
    auto* counter = new CountingEditor(f.host());
    f.window().add_editor(counter);
    f.editor()->action_select_all()->trigger();
    const std::size_t drawn = f.view()->items().size();
    REQUIRE(drawn > 90);
    counter->reset();
    f.editor()->action_delete()->trigger();
    CHECK(f.model().nodes.empty());
    CHECK(f.model().links.empty());
    // ONE, whatever the selection's size. Without `ui::DeleteObjects` this is `drawn`.
    CHECK(counter->told() == 1);
    CHECK(f.document().undo_text() == "delete 100 objects");
    CHECK(f.editor()->status_text().contains(QStringLiteral("deleted 40 node(s)")));
}

TEST_CASE("a gesture in progress when the document is replaced", "[canvas]") {
    // Lifetime, not cost, and the one the canvas is most exposed to: the pointer is holding a node
    // by NAME and the document underneath it is replaced by another one that uses the SAME names.
    // Nothing of the old document may be read afterwards and the drag may not keep editing.
    Fixture f(campus(20, 10));
    QWidget* sheet = f.view()->viewport();
    const QPoint from = f.pixel_of_node("node_3");
    press(sheet, from);
    move_to(sheet, from + QPoint(30, 20));
    REQUIRE(f.document().can_undo());  // the drag has begun
    f.host().reset(ui::Document{campus(20, 10)});
    // The pointer is still down and still moving. The gesture was abandoned by the reload, so
    // these move nothing - and in particular they do not move `node_3` of the NEW document.
    move_to(sheet, from + QPoint(60, 40));
    release(sheet, from + QPoint(60, 40));
    CHECK_FALSE(f.document().can_undo());
    CHECK(f.model() == campus(20, 10));
    CHECK(f.view()->selection().empty());
    CHECK(f.view()->scope().empty());
}

TEST_CASE("a placement from the first library after a second one is opened", "[canvas]") {
    // `ui::Palette` hands out a pointer to the library a placement has to import from, and the
    // editor keeps its libraries in a vector that GROWS. A palette built before the vector
    // reallocated would hand out a pointer into freed memory - which under this build's ASan is a
    // failed test and in a shipped one is a crash on a click.
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString first = dir.filePath(QStringLiteral("first.nlm"));
    const QString second = dir.filePath(QStringLiteral("second.nlm"));
    model::Model lib = library();
    REQUIRE(model::write_file(lib, first.toStdString()).has_value());
    model::Model other = library();
    other.name = "other";
    other.node_models[0].name = "other_station";
    other.process_models[0].name = "other_proc";
    other.node_models[0].modules[0].process_model = "other_proc";
    other.link_models[0].name = "other_bus";
    REQUIRE(model::write_file(other, second.toStdString()).has_value());

    Fixture f;
    REQUIRE(f.editor()->open_library(first));
    for (int i = 0; i < 4; ++i) REQUIRE(f.editor()->open_library(second));  // the vector grows
    arm(f.editor(), QStringLiteral("lib_station"));
    click(f.view()->viewport(), QPoint(300, 300));
    CHECK(node_of(f.model(), "node_1") != nullptr);
    // The import came with it, from the library that was opened first.
    bool imported = false;
    for (const model::ProcessModel& pm : f.model().process_models) {
        if (pm.name == "lib_proc") imported = true;
    }
    CHECK(imported);
    CHECK(model::validate(f.model()).has_value());
}

TEST_CASE("the cost of a placement does not grow with the square of the project", "[canvas]") {
    // The editor names a new node `node_<n>`, and the document it is placing into is full of
    // `node_1 ... node_N` because this editor named those too. The search for an unused name was
    // a scan of the document per candidate: 4000 scans of 4000 names for ONE click, which
    // measured 565 ms in the development build and 10.5 ms optimised, against 36 ms and 1.2 ms
    // into a document of the same size whose names do not collide. Sorted once and searched by
    // bisection, the colliding document costs what the free one costs, and the ratio is the
    // assertion.
    const std::size_t nodes = 4000;
    double each[2] = {0.0, 0.0};
    int which = 0;
    for (const bool colliding : {false, true}) {
        model::Model m = colliding ? campus(nodes, 0) : campus_renamed(nodes, 0);
        Fixture f(m);
        arm(f.editor(), QStringLiteral("station"));
        QElapsedTimer clock;
        clock.start();
        for (int i = 0; i < 5; ++i) click(f.view()->viewport(), QPoint(200 + i * 9, 300));
        each[which++] = ms_since(clock) / 5.0;
        REQUIRE(f.model().nodes.size() == nodes + 5);
    }
    std::printf("\nplacement into %zu nodes, %s build: %.1f ms with free names, %.1f ms into "
                "node_1..node_%zu\n",
                nodes, kBuild, each[0], each[1], nodes);
    // Generous on purpose: both measurements move together with the load on the machine, and the
    // defect this guards against measured a factor of 16 at this size and grows with the
    // project.
    CHECK(each[1] < 2.5 * each[0]);
}

TEST_CASE("the breadcrumb's walk does not grow with the square of the nesting", "[canvas]") {
    // The walk up the parent chain looked each step up with a linear search over the subnets, and
    // checked "have I been here before" with a linear search over the chain so far - quadratic
    // twice over, and paid on every edit, because an edit refreshes the breadcrumb. On a document
    // 4000 subnets deep that measured 1591 ms per edit in the development build and 24.5 ms
    // optimised, against 29 ms and 0.54 ms at 500 deep.
    double each[2] = {0.0, 0.0};
    int which = 0;
    for (const std::size_t deep : {std::size_t{500}, std::size_t{4000}}) {
        Fixture f(chain(deep));
        f.view()->set_scope("s" + std::to_string(deep - 1));
        REQUIRE(f.view()->scope_chain().size() == deep + 1);
        QElapsedTimer clock;
        clock.start();
        for (int i = 0; i < 5; ++i) {
            REQUIRE(f.host().submit(std::make_unique<ui::MoveNode>(
                        "leaf", static_cast<double>(i), 2.0)) == ui::EditError::Ok);
        }
        each[which++] = ms_since(clock) / 5.0;
    }
    std::printf("\none edit while standing at the bottom of the chain, %s build: %.2f ms at 500 "
                "deep, %.2f ms at 4000 deep\n",
                kBuild, each[0], each[1]);
    // EIGHT times deeper. Everything else an edit does here is linear in the subnet count, so
    // linear is a ratio of 8 and the quadratic walk measured 55. The threshold sits between them
    // with a factor of two either way, so neither the machine's load nor a cache decides it.
    CHECK(each[1] < 20.0 * each[0]);
}

// --- the measurements ---------------------------------------------------------------------

TEST_CASE("the gestures a campus-sized project pays for", "[canvas][cost]") {
    model::Model m = campus(2000, 4000);
    model::Subnet quiet;
    quiet.name = "quiet";
    quiet.x = 50.0;
    quiet.y = 50.0;
    m.subnets.push_back(quiet);
    REQUIRE(model::validate(m).has_value());
    Fixture f(m);
    QWidget* sheet = f.view()->viewport();
    REQUIRE(f.view()->items().size() > 5000);

    QElapsedTimer clock;

    clock.start();
    for (int i = 0; i < 5; ++i) (void)model::validate(f.model());
    const double validate = ms_since(clock) / 5.0;

    clock.restart();
    f.editor()->action_select_all()->trigger();
    const double select_all = ms_since(clock);
    const std::size_t picked = f.view()->selection().size();
    const double paint_selected = paint_ms(f.view());
    f.editor()->action_deselect()->trigger();

    // A zoom notch does the scroll-bar arithmetic and asks for a repaint; the repaint itself
    // happens when the event loop next runs, which a test never lets it do, so the pair of
    // figures is this one plus a repaint.
    clock.restart();
    for (int i = 0; i < 5; ++i) wheel(sheet, QPoint(300, 300), 1, Qt::ControlModifier);
    const double zoom_step = ms_since(clock) / 5.0;
    f.view()->zoom_reset();

    // A drag step with the WHOLE SHEET selected, against one with nothing selected. Everything a
    // selection costs on the path of a gesture is in the difference: the document prunes it after
    // every command and this view drops what the scope no longer draws, both of which walk it.
    const auto drag_step_ms = [&](const QPoint& from) {
        press(sheet, from);
        QElapsedTimer t;
        t.start();
        const int steps = 10;
        for (int i = 1; i <= steps; ++i) move_to(sheet, from + QPoint(i * 3, i));
        const double each = static_cast<double>(t.nsecsElapsed()) / 1e6 / steps;
        release(sheet, from + QPoint(steps * 3, steps));
        return each;
    };
    const double drag_alone = drag_step_ms(f.pixel_of_node("node_7"));
    f.editor()->action_select_all()->trigger();
    const double drag_selected = drag_step_ms(f.pixel_of_node("node_9"));
    f.editor()->action_deselect()->trigger();

    clock.restart();
    f.view()->set_scope("quiet");
    const double scope_in = ms_since(clock);
    clock.restart();
    f.view()->set_scope(std::string{});
    const double scope_out = ms_since(clock);

    arm(f.editor(), QStringLiteral("station"));
    clock.restart();
    click(sheet, QPoint(400, 300));
    const double placement = ms_since(clock);
    REQUIRE(f.model().nodes.size() == 2001);
    f.editor()->palette_list()->setCurrentRow(-1);

    // A delete of twenty selected nodes, which is now one command and one notification.
    ui::Selection some;
    for (std::size_t i = 1; i <= 20; ++i) {
        some.add(ObjectRef{ObjectKind::Node, "node_" + std::to_string(i)});
    }
    f.view()->set_selection(some);
    clock.restart();
    f.editor()->action_delete()->trigger();
    const double deleting = ms_since(clock);
    REQUIRE(f.model().nodes.size() < 2001);

    std::printf("\ncampus of %zu nodes / %zu links (%zu drawn), %s build:\n",
                f.model().nodes.size(), f.model().links.size(), f.view()->items().size(), kBuild);
    std::printf("  model::validate alone        %8.1f ms\n", validate);
    std::printf("  select all (%zu objects)   %8.1f ms\n", picked, select_all);
    std::printf("  repaint, all selected        %8.1f ms\n", paint_selected);
    std::printf("  one zoom notch               %8.1f ms (the repaint it schedules is extra)\n",
                zoom_step);
    std::printf("  drag step, nothing selected  %8.1f ms\n", drag_alone);
    std::printf("  drag step, whole sheet sel.  %8.1f ms\n", drag_selected);
    std::printf("  scope change, into a subnet  %8.1f ms\n", scope_in);
    std::printf("  scope change, back out       %8.1f ms\n", scope_out);
    std::printf("  one placement (a click)      %8.1f ms\n", placement);
    std::printf("  delete 20 selected nodes     %8.1f ms\n", deleting);

    // And the gesture the whole fix is about: `Select all`, then Delete, on the whole sheet.
    f.editor()->action_select_all()->trigger();
    const std::size_t all = f.view()->selection().size();
    const std::size_t nodes_before = f.model().nodes.size();
    const std::size_t links_before = f.model().links.size();
    clock.restart();
    f.editor()->action_delete()->trigger();
    const double sheet_delete = ms_since(clock);
    CHECK(f.model().nodes.empty());
    clock.restart();
    f.window().action(frame::MainWindow::Action::Undo)->trigger();
    const double undone = ms_since(clock);
    // ONE entry, so ONE undo brought the whole sheet back - every list in its original order.
    CHECK(f.model().nodes.size() == nodes_before);
    CHECK(f.model().links.size() == links_before);
    std::printf("  select all + delete (%zu)  %8.0f ms, undone in %.0f ms\n", all, sheet_delete,
                undone);
}

TEST_CASE("a subnet chain a hundred thousand deep", "[canvas][cost]") {
    // The shape the frame's own reviewer found: a 100000-deep chain is a valid document of a few
    // megabytes. The canvas is at the top level here, which is where a document opens; what this
    // asserts is that it opens, draws and edits at all - no walk of the chain, no recursion, no
    // stack.
    model::Model m = chain(100000);
    QElapsedTimer clock;
    clock.start();
    const bool ok = model::validate(m).has_value();
    const double validated = ms_since(clock);
    REQUIRE(ok);
    clock.restart();
    Fixture f(m);
    const double opened = ms_since(clock);
    const double paint = paint_ms(f.view(), 1);
    clock.restart();
    REQUIRE(f.host().submit(std::make_unique<ui::MoveNode>("leaf", 7.0, 9.0)) ==
            ui::EditError::Ok);
    const double edit = ms_since(clock);
    CHECK(f.view()->scope_chain().size() == 1);  // the top level, and no walk to get there
    std::printf("\nchain 100000 deep, at the top level, %s build: validate %.0f ms, open %.0f ms, "
                "paint %.0f ms, one edit %.0f ms\n",
                kBuild, validated, opened, paint, edit);
}

TEST_CASE("a palette with more rows than a window can show", "[canvas][cost]") {
    // `sim/docs/ui-canvas.md` 9.15 said the palette's rebuild was never measured. It is measured
    // here and it is still unbounded: there is no row limit on the list, and an edit that changes
    // what the document DEFINES rebuilds every row.
    model::Model m = campus(500, 1000);
    for (std::size_t i = 0; i < 20000; ++i) {
        model::NodeModel nm;
        nm.name = "model_" + std::to_string(i);
        m.node_models.push_back(nm);
    }
    QElapsedTimer clock;
    clock.start();
    Fixture f(m);
    const double opened = ms_since(clock);
    REQUIRE(f.editor()->palette_list()->count() == 20002);
    model::NodeModel one;
    one.name = "late";
    clock.restart();
    REQUIRE(f.host().submit(std::make_unique<ui::ImportNodeModel>(ui::ModelImport{one, {}, {}})) ==
            ui::EditError::Ok);
    const double rebuilt = ms_since(clock);
    clock.restart();
    REQUIRE(f.host().submit(std::make_unique<ui::MoveNode>("node_1", 3.0, 4.0)) ==
            ui::EditError::Ok);
    const double ordinary = ms_since(clock);
    std::printf("\npalette of %d rows, %s build: opening the document %.0f ms, an edit that "
                "changes what it defines %.0f ms, an ordinary edit %.1f ms\n",
                f.editor()->palette_list()->count(), kBuild, opened, rebuilt, ordinary);
}

TEST_CASE("a click on a node whose schema is large", "[canvas][cost]") {
    // A click reports a selection and the frame's attribute inspector builds a row per attribute
    // of the object's model, each editable row carrying an editing widget of its own. That was
    // quadratic in the number of attributes - on the path of every click, which is this editor's
    // commonest gesture - because Qt re-lays out the editors a SHOWN view already holds each time
    // another one is added to it. A canvas shows its window, which is why this is the test that
    // found it; the frame's own case for a wide interface measured a window that was never shown,
    // where Qt skips that work entirely. Fixed in the sheet (`BuiltHidden` in
    // frame/src/inspector.cpp), with the frame's own case for a shown window beside this one.
    // Figures in sim/docs/ui-canvas.md 8.3.
    double each[5] = {0.0, 0.0, 0.0, 0.0, 0.0};
    const std::size_t counts[5] = {125, 250, 500, 1000, 2000};
    for (int pass = 0; pass < 5; ++pass) {
        const std::size_t attrs = counts[pass];
        model::Model m = campus(50, 20);
        for (std::size_t i = 0; i < attrs; ++i) {
            model::AttrDef a;
            a.name = "a" + std::to_string(i);
            a.kind = model::ValueKind::Int;
            a.promoted = true;
            a.default_value = model::Value::integer(1);
            a.has_default = true;
            m.node_models[0].attributes.push_back(a);
        }
        REQUIRE(model::validate(m).has_value());
        Fixture f(m);
        const QPoint at = f.pixel_of_node("node_1");
        QElapsedTimer clock;
        clock.start();
        click(f.view()->viewport(), at);
        each[pass] = ms_since(clock);
        REQUIRE(f.window().inspector()->rows().size() == static_cast<qsizetype>(attrs));
        std::printf("a click on a node with %4zu attributes, %s build: %8.1f ms\n", attrs, kBuild,
                    each[pass]);
    }
    // Sixteen times the schema between the first pass and the last. Linear is 16; quadratic is
    // 256, and the unfixed sheet measured 220 of it (50 ms against 11 267 ms, optimised). Fifty
    // sits between them by a wide margin on a machine running other suites.
    CHECK(each[4] < each[0] * 50.0 + 100.0);
}

TEST_CASE("a hundred rounds of editing, undoing, redoing and reloading", "[canvas][cost]") {
    Fixture f(campus(300, 600));
    const long before = rss_kib();
    long worst = before;
    for (int round = 0; round < 100; ++round) {
        for (int i = 0; i < 5; ++i) {
            REQUIRE(f.host().submit(std::make_unique<ui::MoveNode>(
                        "node_" + std::to_string(i + 1), static_cast<double>(round + i),
                        2.0)) == ui::EditError::Ok);
        }
        f.host().undo();
        f.host().undo();
        f.host().redo();
        f.host().redo();
        f.editor()->action_select_all()->trigger();
        f.editor()->action_deselect()->trigger();
        f.host().reset(ui::Document{campus(300, 600)});
        worst = std::max(worst, rss_kib());
    }
    const long after = rss_kib();
    std::printf("\n100 rounds of five edits, two undos, two redos, a select-all and a reload, %s "
                "build: RSS %ld KiB -> %ld KiB (%+ld KiB), peak %ld KiB\n",
                kBuild, before, after, after - before, worst);
}
