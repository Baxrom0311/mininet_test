// The frame against a real-sized project, a document the validator has already rejected, and a
// long session.
//
// Everything here is a question of the form "what happens when this meets something bigger or
// worse than the fixture it was written against". The three classes of answer it looks for are:
// a crash or a hang (ASan/UBSan are on, and a stack overflow counts), a silent loss of objects
// the user put in the document, and a cost that grows faster than the document does.
//
// The timings are printed with WARN rather than asserted, because this server is shared and a
// wall-clock assertion would flake; what IS asserted is the shape of the cost - that a document
// ten times larger does not cost a hundred times more - and that nothing disappears.
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QFocusEvent>
#include <QLineEdit>
#include <QToolButton>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QTreeWidgetItemIterator>
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "qt_strings.hpp"

#include "netlab/model/io.hpp"
#include "netlab/ui/commands.hpp"
#include "netlab/ui/frame/host.hpp"
#include "netlab/ui/frame/inspector.hpp"
#include "netlab/ui/frame/main_window.hpp"
#include "netlab/ui/frame/outline.hpp"

using namespace netlab;
using netlab::ui::frame::AttributeInspector;
using netlab::ui::frame::ChangeScope;
using netlab::ui::frame::Editor;
using netlab::ui::frame::FrameHost;
using netlab::ui::frame::MainWindow;
using netlab::ui::frame::OutlineEditor;
using netlab::ui::frame::Selection;

namespace {

using Clock = std::chrono::steady_clock;

double ms_since(Clock::time_point t0) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}

// Resident set size in kilobytes, read from /proc. Only differences are meaningful, and under
// ASan the absolute figure is inflated by the shadow map, so this is used as an upper bound on
// what a thousand edits cost rather than as a measurement of the undo stack itself.
long rss_kb() {
    std::FILE* f = std::fopen("/proc/self/status", "re");
    if (f == nullptr) return -1;
    char line[256];
    long kb = -1;
    while (std::fgets(line, sizeof line, f) != nullptr) {
        long v = 0;
        if (std::sscanf(line, "VmRSS: %ld kB", &v) == 1) {
            kb = v;
            break;
        }
    }
    std::fclose(f);
    return kb;
}

model::AttrDef int_attr(std::string name) {
    model::AttrDef d;
    d.name = std::move(name);
    d.kind = model::ValueKind::Int;
    d.promoted = true;
    return d;
}

// A project of the size the specification calls ordinary: `nodes` nodes, `links` links and
// `subnets` subnets, all of it valid, so that what is measured is the frame and not the
// validator refusing to look at it.
model::Model big_project(std::size_t nodes, std::size_t links, std::size_t subnets) {
    model::Model m;
    m.name = "big";

    model::NodeModel nm;
    nm.name = "station";
    nm.attributes.push_back(int_attr("mtu"));
    m.node_models.push_back(nm);

    model::LinkModel lm;
    lm.name = "l10";
    lm.rate_bps = 1e7;
    m.link_models.push_back(lm);

    for (std::size_t i = 0; i < subnets; ++i) {
        model::Subnet s;
        s.name = "sub" + std::to_string(i);
        // A two-level hierarchy: half the subnets sit inside another one.
        if (i >= subnets / 2) s.parent = "sub" + std::to_string(i - subnets / 2);
        m.subnets.push_back(std::move(s));
    }
    for (std::size_t i = 0; i < nodes; ++i) {
        model::Node n;
        n.name = "n" + std::to_string(i);
        n.node_model = "station";
        if (subnets != 0) n.subnet = "sub" + std::to_string(i % subnets);
        n.x = static_cast<double>(i % 50) * 20.0;
        n.y = static_cast<double>(i / 50) * 20.0;
        m.nodes.push_back(std::move(n));
    }
    for (std::size_t i = 0; i < links && nodes >= 2; ++i) {
        model::Link l;
        l.name = "l" + std::to_string(i);
        l.link_model = "l10";
        l.a = "n" + std::to_string(i % nodes);
        l.b = "n" + std::to_string((i * 7 + 1) % nodes);
        if (l.a == l.b) l.b = "n" + std::to_string((i + 1) % nodes);
        if (l.a == l.b) continue;
        m.links.push_back(std::move(l));
    }
    return m;
}

std::size_t tree_items(const QTreeWidget* tree) {
    std::size_t n = 0;
    for (QTreeWidgetItemIterator it(const_cast<QTreeWidget*>(tree)); *it != nullptr; ++it) ++n;
    return n;
}

QTreeWidget* outline_tree(const OutlineEditor& e) {
    return e.findChild<QTreeWidget*>(QStringLiteral("outline.tree"));
}

}  // namespace

// =============================================================================================
// SCALE
// =============================================================================================

TEST_CASE("a 2000-node project opens, selects and edits without a superlinear cost") {
    const model::Model m = big_project(2000, 4000, 100);
    REQUIRE(model::validate(m).has_value());
    REQUIRE(m.nodes.size() == 2000);
    REQUIRE(m.links.size() == 4000);

    const long rss0 = rss_kb();

    auto t0 = Clock::now();
    FrameHost host{ui::Document(m)};
    const double validate_ms = ms_since(t0);

    t0 = Clock::now();
    MainWindow window(host);
    auto* outline = new OutlineEditor(host);
    window.add_editor(outline);
    const double build_ms = ms_since(t0);

    QTreeWidget* tree = outline_tree(*outline);
    REQUIRE(tree != nullptr);
    // Nothing the user put in the document is missing from the view: 100 subnets, 2000 nodes,
    // 4000 links, every one of them a row.
    REQUIRE(tree_items(tree) == 6100);

    t0 = Clock::now();
    window.inspector()->set_target([] {
        Selection s;
        s.kind = Selection::Kind::Node;
        s.object = "n1999";
        return s;
    }());
    const double select_ms = ms_since(t0);
    REQUIRE(window.inspector()->rows() == QStringList{QStringLiteral("mtu")});

    // One edit, the whole notification cycle: the command, the revalidation, every editor's
    // rebuild, the inspector, the menus and the title.
    t0 = Clock::now();
    REQUIRE(host.submit(std::make_unique<ui::SetAttr>(ui::SetAttr::Target::Node, "n1999", "mtu",
                                                      model::Value::integer(1500))) ==
            ui::EditError::Ok);
    const double edit_ms = ms_since(t0);

    // A thousand edits, which is a morning's work - timed in hundreds, so that the first
    // hundred and the last hundred can be compared. If the cost of an edit grew with the
    // history behind it, those two would differ by an order of magnitude; both are measured
    // seconds apart under the same load, so the comparison does not depend on the machine
    // being idle, which on this server it never is.
    double per_hundred[10] = {};
    const auto all = Clock::now();
    for (int h = 0; h < 10; ++h) {
        const auto h0 = Clock::now();
        for (int i = 0; i < 100; ++i) {
            REQUIRE(host.submit(std::make_unique<ui::SetAttr>(
                        ui::SetAttr::Target::Node, "n" + std::to_string(h * 100 + i), "mtu",
                        model::Value::integer(1000 + i))) == ui::EditError::Ok);
        }
        per_hundred[h] = ms_since(h0);
    }
    const double thousand_ms = ms_since(all);
    const long rss1 = rss_kb();

    // And a thousand undos, each of which revalidates and rebuilds everything.
    t0 = Clock::now();
    for (int i = 0; i < 1000; ++i) REQUIRE(host.undo());
    const double undo_ms = ms_since(t0);
    REQUIRE(host.document().can_undo());  // the first edit is still there
    REQUIRE(host.model().nodes[1999].attrs.size() == 1);

    WARN("2000 nodes / 4000 links / 100 subnets:"
         << "\n  validate on construction : " << validate_ms << " ms"
         << "\n  window + outline build   : " << build_ms << " ms"
         << "\n  select a node (inspector): " << select_ms << " ms"
         << "\n  one edit, whole cycle    : " << edit_ms << " ms"
         << "\n  1000 edits               : " << thousand_ms << " ms (" << thousand_ms / 1000.0
         << " ms each)"
         << "\n  1000 undos               : " << undo_ms << " ms"
         << "\n  first 100 edits / last 100   : " << per_hundred[0] << " / " << per_hundred[9]
         << " ms"
         << "\n  RSS before / after 1000 edits: " << rss0 << " / " << rss1 << " kB (delta "
         << (rss1 - rss0)
         << " kB, mostly the sanitizer's quarantine - the next case has a figure that means "
            "something)");

    // The shape of the cost, not its value: an edit with 900 edits behind it must cost what an
    // edit with none behind it cost. Four times leaves room for a loaded machine; anything that
    // grows with the undo stack fails this by much more.
    REQUIRE(per_hundred[9] < per_hundred[0] * 4.0 + 500.0);
}

TEST_CASE("the outline's cost grows with the document, not with its square") {
    // 200 nodes, then 2000. Ten times the document must not be a hundred times the work.
    double small_ms = 0.0;
    double large_ms = 0.0;
    for (int pass = 0; pass < 2; ++pass) {
        const std::size_t n = pass == 0 ? 200u : 2000u;
        const model::Model m = big_project(n, n * 2, 10);
        FrameHost host{ui::Document(m)};
        MainWindow window(host);
        auto* outline = new OutlineEditor(host);
        window.add_editor(outline);
        // Five rebuilds, so the figure is not one noisy sample. `Reloaded`, because that is the
        // scope that always rebuilds; `Edited` is allowed to notice that nothing it shows moved.
        const auto t0 = Clock::now();
        for (int i = 0; i < 5; ++i) outline->document_changed(ChangeScope::Reloaded);
        const double ms = ms_since(t0) / 5.0;
        if (pass == 0) small_ms = ms; else large_ms = ms;
    }
    WARN("outline rebuild: 200 nodes " << small_ms << " ms, 2000 nodes " << large_ms
                                       << " ms, ratio " << (large_ms / small_ms)
                                       << " for 10x the document");
    // Linear would be 10. 30 leaves room for cache effects and a loaded machine; quadratic
    // would be 100 and would fail.
    REQUIRE(large_ms < small_ms * 30.0 + 200.0);
}

TEST_CASE("a thousand edits cost a thousand commands, not a thousand documents") {
    // No widgets: the undo stack is measured where nothing else is allocating, because the
    // figure the window produces is dominated by the allocator churn of the rebuilds and by the
    // sanitizer's quarantine.
    const model::Model m = big_project(2000, 4000, 100);
    const long rss0 = rss_kb();
    auto doc = std::make_unique<ui::Document>(m);
    const long rss_one = rss_kb();

    const auto t0 = Clock::now();
    for (int i = 0; i < 1000; ++i) {
        REQUIRE(doc->run(std::make_unique<ui::SetAttr>(ui::SetAttr::Target::Node,
                                                       "n" + std::to_string(i), "mtu",
                                                       model::Value::integer(1000 + i))) ==
                ui::EditError::Ok);
    }
    const double ms = ms_since(t0);
    const long rss1 = rss_kb();
    WARN("undo stack, no widgets: one copy of a 2000-node document costs "
         << (rss_one - rss0) << " kB; 1000 commands on top of it cost " << (rss1 - rss_one)
         << " kB; the 1000 edits took " << ms << " ms (" << ms / 1000.0 << " ms each, all of it "
         << "the revalidation in ui::Document)");
    // RSS cannot carry a tight claim here: the sanitizer's quarantine is 256 MB by default and
    // a thousand revalidations fill it, so the figure printed above has come out anywhere
    // between -16 MB and +322 MB on an idle and a loaded machine. What it CAN carry is the
    // difference between a stack of commands and a stack of documents: a thousand copies of
    // this document would be a thousand times the first figure, which is gigabytes.
    REQUIRE(rss1 - rss_one < 1024L * 1024L);
    // And the exact claim, which needs no clock and no allocator: the stack is a thousand deep
    // and undoing all of it puts the document back to the byte.
    REQUIRE(doc->can_undo());
    for (int i = 0; i < 1000; ++i) REQUIRE(doc->undo());
    REQUIRE_FALSE(doc->can_undo());
    REQUIRE(doc->model() == m);
}

TEST_CASE("an edit that changes nothing the outline shows does not rebuild it") {
    FrameHost host{ui::Document(big_project(500, 1000, 20))};
    MainWindow window(host);
    auto* outline = new OutlineEditor(host);
    window.add_editor(outline);
    QTreeWidget* tree = outline_tree(*outline);
    REQUIRE(tree != nullptr);

    // Item identity is the test: the same pointer means the tree was not torn down. A rebuild
    // deletes every item, so this is not a timing assertion and cannot flake.
    const QTreeWidgetItem* first = tree->topLevelItem(0);
    REQUIRE(first != nullptr);
    outline->select([] {
        Selection s;
        s.kind = Selection::Kind::Node;
        s.object = "n7";
        return s;
    }());
    REQUIRE(outline->selection().object == "n7");

    // An attribute: the outline shows no attributes, so there is nothing for it to do.
    REQUIRE(host.submit(std::make_unique<ui::SetAttr>(ui::SetAttr::Target::Node, "n7", "mtu",
                                                      model::Value::integer(1500))) ==
            ui::EditError::Ok);
    REQUIRE(tree->topLevelItem(0) == first);
    // A move: the outline shows no coordinates either. This is the edit a canvas drag produces
    // sixty times a second.
    REQUIRE(host.submit(std::make_unique<ui::MoveNode>("n7", 11.0, 12.0)) == ui::EditError::Ok);
    REQUIRE(tree->topLevelItem(0) == first);
    REQUIRE(outline->selection().object == "n7");

    // A rename IS shown, so it must rebuild - and the row must read the new name.
    REQUIRE(host.submit(std::make_unique<ui::RenameNode>("n7", "edge")) == ui::EditError::Ok);
    REQUIRE(tree->topLevelItem(0) != first);
    REQUIRE(outline->select([] {
        Selection s;
        s.kind = Selection::Kind::Node;
        s.object = "edge";
        return s;
    }()));

    // So is a delete.
    const QTreeWidgetItem* again = tree->topLevelItem(0);
    const std::size_t before = tree_items(tree);
    REQUIRE(host.submit(std::make_unique<ui::DeleteNode>("n0")) == ui::EditError::Ok);
    REQUIRE(tree->topLevelItem(0) != again);
    REQUIRE(tree_items(tree) < before);
    // And the undo of it.
    REQUIRE(host.undo());
    REQUIRE(tree_items(tree) == before);
}

// =============================================================================================
// HOSTILE INPUT
//
// `model::load_file` validates fully, so a file from elsewhere cannot put a malformed model into
// the frame - that is worth stating, and worth checking. What CAN reach the frame is a document
// built in memory and a document the user has edited into invalidity, and `ui::Document` accepts
// any `model::Model` by design (a model is allowed to be invalid while it is being built). So
// these feed the widgets what the validator has already refused.
// =============================================================================================

TEST_CASE("a file that is not a model, and a file that is a malformed model, are refused") {
    FrameHost host(ui::frame::new_document());
    MainWindow window(host);
    QString last;
    window.set_error_reporter([&last](const QString& m) { last = m; });

    REQUIRE_FALSE(window.do_open_path(QStringLiteral("/nonexistent/nowhere.nlm")));
    REQUIRE_FALSE(last.isEmpty());
    // The document that was open is still open.
    REQUIRE(host.model().name == "untitled");

    // A cyclic subnet chain, a dangling link endpoint and a node in a subnet that does not
    // exist are all refused by the loader, not by the widgets - which is the right place.
    model::Model cyclic;
    cyclic.name = "cyclic";
    cyclic.subnets.push_back(model::Subnet{"a", "b", 0, 0});
    cyclic.subnets.push_back(model::Subnet{"b", "a", 0, 0});
    REQUIRE_FALSE(model::validate(cyclic).has_value());
    REQUIRE_FALSE(model::write(cyclic).has_value());  // so it cannot even be written out
}

TEST_CASE("the outline survives a document the validator has rejected") {
    // Everything wrong at once, in memory, because no file can carry it: a subnet that is its
    // own parent, a two-subnet cycle, a longer cycle, a node in a subnet that does not exist,
    // a link to a node that is not there, and names at the format's 256-byte limit.
    model::Model m;
    m.name = "broken";
    model::NodeModel nm;
    nm.name = "station";
    m.node_models.push_back(nm);
    model::LinkModel lm;
    lm.name = "l10";
    m.link_models.push_back(lm);

    m.subnets.push_back(model::Subnet{"self", "self", 0, 0});
    m.subnets.push_back(model::Subnet{"a", "b", 0, 0});
    m.subnets.push_back(model::Subnet{"b", "a", 0, 0});
    m.subnets.push_back(model::Subnet{"x", "y", 0, 0});
    m.subnets.push_back(model::Subnet{"y", "z", 0, 0});
    m.subnets.push_back(model::Subnet{"z", "x", 0, 0});
    m.subnets.push_back(model::Subnet{"orphan", "missing", 0, 0});
    const std::string long_name(model::kMaxNameLength, 'q');
    m.subnets.push_back(model::Subnet{long_name, {}, 0, 0});

    for (const char* host_name : {"in_self", "in_a", "in_x", "in_missing"}) {
        model::Node n;
        n.name = host_name;
        n.node_model = "station";
        m.nodes.push_back(n);
    }
    m.nodes[0].subnet = "self";
    m.nodes[1].subnet = "a";
    m.nodes[2].subnet = "x";
    m.nodes[3].subnet = "nowhere";
    model::Node named;
    named.name = long_name;
    named.node_model = "station";
    named.subnet = long_name;
    m.nodes.push_back(named);

    model::Link dangling;
    dangling.name = "dangling";
    dangling.link_model = "l10";
    dangling.a = "in_a";
    dangling.b = "deleted_long_ago";
    m.links.push_back(dangling);

    REQUIRE_FALSE(model::validate(m).has_value());

    FrameHost host{ui::Document(m)};
    MainWindow window(host);
    auto* outline = new OutlineEditor(host);
    window.add_editor(outline);

    QTreeWidget* tree = outline_tree(*outline);
    REQUIRE(tree != nullptr);
    // THE POINT: every object the document holds has a row. A cycle must not make objects
    // vanish from the view, and the items built for them must not be orphaned off the tree -
    // an orphan is a leak, which LeakSanitizer fails the run for.
    REQUIRE(tree_items(tree) == m.subnets.size() + m.nodes.size() + m.links.size());

    // The status area says what is wrong and raises nothing.
    REQUIRE(window.validity_text().startsWith(QStringLiteral("Invalid:")));

    // Selecting each row in turn drives the inspector over every one of them.
    for (QTreeWidgetItemIterator it(tree); *it != nullptr; ++it) {
        tree->setCurrentItem(*it);
    }
    // And an edit on top of the broken document still applies and still undoes.
    REQUIRE(host.submit(std::make_unique<ui::DeleteLink>("dangling")) == ui::EditError::Ok);
    REQUIRE(tree_items(tree) == m.subnets.size() + m.nodes.size());
    REQUIRE(host.undo());
    REQUIRE(tree_items(tree) == m.subnets.size() + m.nodes.size() + m.links.size());
}

TEST_CASE("a wide attribute interface costs the interface, not its square") {
    // Nothing limits how many attributes a node model declares either, and unlike a list this
    // one is authored rather than hostile: a rich device model with hundreds of promoted
    // attributes is an ordinary thing. Reading one row's value used to scan the whole interface
    // for the root attribute's definition and for its assignment, so putting n rows on screen
    // cost n scans - and `refresh()`, which runs after EVERY edit, did it again.
    double show[2] = {0.0, 0.0};
    double again[2] = {0.0, 0.0};
    const std::size_t counts[2] = {500, 4000};
    for (int pass = 0; pass < 2; ++pass) {
        const std::size_t n = counts[pass];
        model::Model m;
        m.name = "wide";
        model::NodeModel nm;
        nm.name = "station";
        model::Node node;
        node.name = "n1";
        node.node_model = "station";
        for (std::size_t i = 0; i < n; ++i) {
            const std::string name = "a" + std::to_string(i);
            nm.attributes.push_back(int_attr(name));
            node.attrs.push_back(model::NamedValue{name, model::Value::integer(1)});
        }
        m.node_models.push_back(std::move(nm));
        m.nodes.push_back(std::move(node));
        REQUIRE(model::validate(m).has_value());

        FrameHost host{ui::Document(m)};
        MainWindow window(host);
        Selection s;
        s.kind = Selection::Kind::Node;
        s.object = "n1";
        // Three builds and five refreshes, averaged: a single sample of a twelve-millisecond
        // operation on a machine running four other test suites is not a measurement.
        auto t0 = Clock::now();
        for (int r = 0; r < 3; ++r) {
            window.inspector()->set_target(Selection{});
            window.inspector()->set_target(s);
        }
        show[pass] = ms_since(t0) / 3.0;
        REQUIRE(window.inspector()->rows().size() == static_cast<qsizetype>(n));
        t0 = Clock::now();
        for (int r = 0; r < 5; ++r) window.inspector()->refresh();
        again[pass] = ms_since(t0) / 5.0;
        // The values are read through the hinted positions; they must still be the real ones.
        auto* line = qobject_cast<QLineEdit*>(
            window.inspector()->editor_for(QStringLiteral("a%1").arg(n - 1)));
        REQUIRE(line != nullptr);
        REQUIRE(line->text() == QStringLiteral("1"));
        line->setText(QStringLiteral("42"));
        line->editingFinished();
        REQUIRE(host.model().nodes[0].attrs[n - 1].value.i == 42);
        REQUIRE(host.model().nodes[0].attrs[0].value.i == 1);
    }
    WARN("a node model with " << counts[0] << " then " << counts[1] << " attributes: show "
                              << show[0] << " then " << show[1] << " ms; refresh " << again[0]
                              << " then " << again[1] << " ms");
    // Eight times the interface. Linear is 8; quadratic is 64, and was measured at 60 before
    // the fix. 24 sits between them with room for a loaded machine on either side.
    REQUIRE(show[1] < show[0] * 24.0 + 200.0);
    REQUIRE(again[1] < again[0] * 24.0 + 200.0);
}

TEST_CASE("a wide attribute interface on a window that is actually SHOWN") {
    // The case above measures a window that was never shown, and that is why it passed: Qt
    // re-lays out the editing widgets a view already holds every time another one is given to it,
    // and it skips that work entirely while the view is hidden. So the quadratic the case above
    // is named after was still there for every user and absent from the test - 500 attributes
    // cost 870 ms a click optimised and 3.4 s in the development build, and 2000 cost 11.3 s and
    // 27.6 s, measured through the project canvas, which shows its window because a canvas has to
    // be laid out to be clicked. The sheet is built hidden now (`BuiltHidden` in inspector.cpp).
    //
    // `window.show()` is the whole difference between this case and that one.
    double show[2] = {0.0, 0.0};
    const std::size_t counts[2] = {250, 1000};
    for (int pass = 0; pass < 2; ++pass) {
        const std::size_t n = counts[pass];
        model::Model m;
        m.name = "wide";
        model::NodeModel nm;
        nm.name = "station";
        model::Node node;
        node.name = "n1";
        node.node_model = "station";
        for (std::size_t i = 0; i < n; ++i) {
            const std::string name = "a" + std::to_string(i);
            nm.attributes.push_back(int_attr(name));
            node.attrs.push_back(model::NamedValue{name, model::Value::integer(1)});
        }
        m.node_models.push_back(std::move(nm));
        m.nodes.push_back(std::move(node));
        REQUIRE(model::validate(m).has_value());

        FrameHost host{ui::Document(m)};
        MainWindow window(host);
        window.resize(1000, 700);
        window.show();
        QApplication::processEvents();
        Selection s;
        s.kind = Selection::Kind::Node;
        s.object = "n1";
        const auto t0 = Clock::now();
        for (int r = 0; r < 3; ++r) {
            window.inspector()->set_target(Selection{});
            window.inspector()->set_target(s);
        }
        show[pass] = ms_since(t0) / 3.0;
        REQUIRE(window.inspector()->rows().size() == static_cast<qsizetype>(n));
        // And the rows are the real thing, with a working editor, not a sheet that was skipped.
        auto* line = qobject_cast<QLineEdit*>(
            window.inspector()->editor_for(QStringLiteral("a%1").arg(n - 1)));
        REQUIRE(line != nullptr);
        REQUIRE(line->isVisible());  // shown, after being built hidden
        REQUIRE(line->text() == QStringLiteral("1"));
        line->setText(QStringLiteral("42"));
        line->editingFinished();
        REQUIRE(host.model().nodes[0].attrs[n - 1].value.i == 42);
    }
    WARN("a SHOWN sheet with " << counts[0] << " then " << counts[1] << " attributes: "
                               << show[0] << " then " << show[1] << " ms");
    // Four times the interface. Linear is 4; quadratic is 16 and measured 21. Ten sits between
    // them, and both samples are taken seconds apart on the same machine.
    REQUIRE(show[1] < show[0] * 10.0 + 50.0);
}

TEST_CASE("the row a user was on is still in sight after the sheet is rebuilt") {
    // What the sheet being built HIDDEN (8.3 of sim/docs/ui-canvas.md) must not cost. Adding an
    // element to a long list rebuilds the whole sheet, and the rebuild restores which row is
    // current with `setCurrentItem`, which also scrolls to it - the question this case asks is
    // whether a view that was hidden for the build still scrolls, because a user who presses
    // "Add item" on row 150 of a list expects to still be looking at row 150.
    //
    // It does: the answer was checked both ways, with the scroll inside the hidden stretch and
    // with it after the view is shown again, and the row is in sight either way, so the sheet
    // keeps the simpler shape. The case stays because it is the only one that looks at where the
    // view is pointing after a rebuild, which is the one thing a hidden build could plausibly
    // have changed.
    model::Model m;
    m.name = "lists";
    model::NodeModel nm;
    nm.name = "station";
    model::AttrDef list;
    list.name = "ports";
    list.kind = model::ValueKind::List;
    list.element_kind = model::ValueKind::Int;
    list.promoted = true;
    nm.attributes.push_back(list);
    model::Node node;
    node.name = "n1";
    node.node_model = "station";
    model::Value v;
    v.kind = model::ValueKind::List;
    for (int i = 0; i < 200; ++i) v.items.push_back(model::Value::integer(i));
    node.attrs.push_back(model::NamedValue{"ports", v});
    m.node_models.push_back(std::move(nm));
    m.nodes.push_back(std::move(node));
    REQUIRE(model::validate(m).has_value());

    FrameHost host{ui::Document(m)};
    MainWindow window(host);
    window.resize(900, 600);
    window.show();
    QApplication::processEvents();
    AttributeInspector* sheet = window.inspector();
    Selection s;
    s.kind = Selection::Kind::Node;
    s.object = "n1";
    sheet->set_target(s);
    REQUIRE(sheet->rows().size() == 201);  // the list and its 200 elements, none elided

    auto* tree = sheet->findChild<QTreeWidget*>(QStringLiteral("inspector.tree"));
    REQUIRE(tree != nullptr);
    QTreeWidgetItem* deep = nullptr;
    for (QTreeWidgetItemIterator it(tree); *it != nullptr; ++it) {
        if ((*it)->text(0) == QStringLiteral("[150]")) deep = *it;
    }
    REQUIRE(deep != nullptr);
    tree->setCurrentItem(deep);
    tree->scrollToItem(deep);
    QApplication::processEvents();
    REQUIRE(tree->viewport()->rect().intersects(tree->visualItemRect(deep)));

    // One element more, which is a new row set and therefore a whole rebuild.
    REQUIRE(sheet->append_list_item(QStringLiteral("ports")));
    sheet->refresh();
    QApplication::processEvents();
    REQUIRE(sheet->rows().size() == 202);
    REQUIRE(sheet->current_path() == QStringLiteral("ports[150]"));
    QTreeWidgetItem* again = nullptr;
    for (QTreeWidgetItemIterator it(tree); *it != nullptr; ++it) {
        if ((*it)->text(0) == QStringLiteral("[150]")) again = *it;
    }
    REQUIRE(again != nullptr);
    CHECK(tree->currentItem() == again);
    CHECK(tree->viewport()->rect().intersects(tree->visualItemRect(again)));
}

TEST_CASE("a cyclic subnet parent chain does not hang the outline") {
    // The sharpest of the lot, and the one that is not a slowdown but a stop: Qt's own
    // `QTreeWidgetItem::addChild` never returns once the item graph it is given closes a cycle,
    // so an outline that mirrors subnet containment item-for-item spins for ever on a document
    // whose parent chain has one. Two subnets is enough. A cycle of three is the same defect one
    // step further from the `parent == self` case a one-line check catches.
    for (const int size : {2, 3, 5}) {
        model::Model m;
        m.name = "cyclic";
        model::NodeModel nm;
        nm.name = "station";
        m.node_models.push_back(nm);
        for (int i = 0; i < size; ++i) {
            model::Subnet s;
            s.name = "s" + std::to_string(i);
            s.parent = "s" + std::to_string((i + 1) % size);
            m.subnets.push_back(std::move(s));
        }
        // A subnet hanging off the cycle, and a node inside the cycle: neither may disappear.
        m.subnets.push_back(model::Subnet{"below", "s0", 0, 0});
        model::Node n;
        n.name = "inside";
        n.node_model = "station";
        n.subnet = "s1";
        m.nodes.push_back(std::move(n));
        REQUIRE_FALSE(model::validate(m).has_value());

        FrameHost host{ui::Document(m)};
        MainWindow window(host);
        auto* outline = new OutlineEditor(host);
        window.add_editor(outline);  // this is the call that used not to return
        QTreeWidget* tree = outline_tree(*outline);
        REQUIRE(tree != nullptr);
        // Every subnet and the node still have a row - an object in a cycle is shown at the top
        // level, not dropped, and no item is left orphaned off the tree (which LeakSanitizer
        // would fail the run for).
        REQUIRE(tree_items(tree) == static_cast<std::size_t>(size) + 2);
        REQUIRE(outline->select([] {
            Selection s;
            s.kind = Selection::Kind::Node;
            s.object = "inside";
            return s;
        }()));
    }
}

TEST_CASE("a deeply nested subnet chain does not take the stack with it") {
    // Nothing in the format or the validator limits how deep subnets nest: a chain of N
    // subnets, each inside the last, is a VALID model and a small file. A view that mirrors it
    // one QTreeWidgetItem per level, expands it recursively and then deletes it recursively
    // runs out of stack long before it runs out of memory.
    // 100000 overflowed the stack inside QTreeViewPrivate::layout before the outline bounded
    // the depth of the tree it builds; 20000 did not, so the number matters.
    constexpr std::size_t kDepth = 100000;
    model::Model m;
    m.name = "deep";
    m.subnets.reserve(kDepth);
    for (std::size_t i = 0; i < kDepth; ++i) {
        model::Subnet s;
        s.name = "s" + std::to_string(i);
        if (i != 0) s.parent = "s" + std::to_string(i - 1);
        m.subnets.push_back(std::move(s));
    }
    REQUIRE(model::validate(m).has_value());

    const auto t0 = Clock::now();
    {
        FrameHost host{ui::Document(m)};
        MainWindow window(host);
        auto* outline = new OutlineEditor(host);
        window.add_editor(outline);
        QTreeWidget* tree = outline_tree(*outline);
        REQUIRE(tree != nullptr);
        REQUIRE(tree_items(tree) == kDepth);
        // Every subnet has a row, and the TREE is no deeper than the outline's own bound,
        // whatever the document does.
        int deepest = 0;
        for (QTreeWidgetItemIterator it(tree); *it != nullptr; ++it) {
            int d = 0;
            for (const QTreeWidgetItem* p = (*it)->parent(); p != nullptr; p = p->parent()) ++d;
            deepest = std::max(deepest, d);
        }
        REQUIRE(deepest <= OutlineEditor::kMaxDepth);
    }  // the destructor is the other half of the test
    WARN("a " << kDepth << "-deep subnet chain: " << ms_since(t0) << " ms to show and destroy");
}

TEST_CASE("a very long list attribute does not freeze the inspector") {
    // A list's element count is not limited by the format either: a 100000-element list is a
    // valid attribute value in a file under a megabyte. The inspector builds one row, one tree
    // item and one editing widget per element.
    constexpr std::size_t kItems = 20000;
    model::Model m;
    m.name = "listy";
    model::NodeModel nm;
    nm.name = "station";
    {
        model::AttrDef d;
        d.name = "ports";
        d.kind = model::ValueKind::List;
        d.element_kind = model::ValueKind::Int;
        d.promoted = true;
        nm.attributes.push_back(d);
    }
    m.node_models.push_back(nm);
    model::Node n;
    n.name = "n1";
    n.node_model = "station";
    model::Value list;
    list.kind = model::ValueKind::List;
    for (std::size_t i = 0; i < kItems; ++i) {
        list.items.push_back(model::Value::integer(static_cast<std::int64_t>(i)));
    }
    n.attrs.push_back(model::NamedValue{"ports", list});
    m.nodes.push_back(std::move(n));
    REQUIRE(model::validate(m).has_value());

    FrameHost host{ui::Document(m)};
    MainWindow window(host);
    Selection s;
    s.kind = Selection::Kind::Node;
    s.object = "n1";

    const auto t0 = Clock::now();
    window.inspector()->set_target(s);
    const double show_ms = ms_since(t0);
    const qsizetype rows = window.inspector()->rows().size();
    WARN("a " << kItems << "-element list attribute: " << show_ms << " ms to show, " << rows
              << " rows");
    // A property sheet is a thing a human reads. However long the list is, the sheet must stay
    // bounded - the same decision the depth limit already makes - so that selecting an object
    // can never be the slow operation in the editor.
    // One row for the attribute, one per shown element, and the elements beyond the limit
    // counted in a single item that is not a row.
    REQUIRE(rows == 257);
    REQUIRE(show_ms < 5000.0);
    // The elements that are not shown are SAID to be not shown, rather than quietly dropped.
    const QTreeWidget* sheet = window.inspector()->findChild<QTreeWidget*>(
        QStringLiteral("inspector.tree"));
    REQUIRE(sheet != nullptr);
    const QTreeWidgetItem* ports = sheet->topLevelItem(0);
    REQUIRE(ports != nullptr);
    REQUIRE(ports->childCount() == 257);
    REQUIRE(ports->child(256)->text(1) ==
            QStringLiteral("%1 more elements; not shown").arg(kItems - 256));
    // And an element that IS shown still edits through its root attribute, with the 19999
    // elements the sheet is not showing left exactly as they were.
    auto* line = qobject_cast<QLineEdit*>(
        window.inspector()->editor_for(QStringLiteral("ports[3]")));
    REQUIRE(line != nullptr);
    line->setText(QStringLiteral("77"));
    line->editingFinished();
    REQUIRE(host.model().nodes[0].attrs[0].value.items.size() == kItems);
    REQUIRE(host.model().nodes[0].attrs[0].value.items[3].i == 77);
    REQUIRE(host.model().nodes[0].attrs[0].value.items[4].i == 4);
}

// =============================================================================================
// LIFETIME
// =============================================================================================

namespace {

// An editor that does what the editor contract allows and the frame did not expect: it reports a
// selection from inside `document_changed`. That is legal - only SUBMITTING from there is ruled
// out - and it arrives at the inspector while the inspector is inside one of its own widgets'
// signal handlers.
class RestlessEditor final : public Editor {
public:
    explicit RestlessEditor(ui::frame::DocumentHost& h) : Editor(h) {}

    QString tab_title() const override { return QStringLiteral("restless"); }
    void document_changed(ChangeScope) override {
        ++changes;
        Selection s;
        s.kind = Selection::Kind::Node;
        // Alternates, so every notification really does move the inspector's target.
        s.object = (changes % 2 == 0) ? "n1" : "n2";
        report_selection(s);
    }

    int changes = 0;
};

model::Model two_nodes() {
    model::Model m;
    m.name = "two";
    model::NodeModel nm;
    nm.name = "station";
    nm.attributes.push_back(int_attr("mtu"));
    m.node_models.push_back(nm);
    for (const char* name : {"n1", "n2"}) {
        model::Node n;
        n.name = name;
        n.node_model = "station";
        m.nodes.push_back(n);
    }
    return m;
}

}  // namespace

TEST_CASE("an edit made through the inspector survives the inspector being rebuilt under it") {
    FrameHost host{ui::Document(two_nodes())};
    MainWindow window(host);
    auto* restless = new RestlessEditor(host);
    window.add_editor(restless);
    window.show_editor(0);

    Selection s;
    s.kind = Selection::Kind::Node;
    s.object = "n1";
    window.inspector()->set_target(s);
    auto* line = qobject_cast<QLineEdit*>(window.inspector()->editor_for(QStringLiteral("mtu")));
    REQUIRE(line != nullptr);

    // The edit lands, the editor answers the notification by moving the selection, and the
    // inspector rebuilds - destroying the very widget whose signal is still on the stack.
    line->setText(QStringLiteral("1492"));
    line->editingFinished();

    REQUIRE(host.model().nodes[0].attrs.size() == 1);
    REQUIRE(host.model().nodes[0].attrs[0].value.i == 1492);
    REQUIRE(restless->changes > 0);
    // The sheet now shows whatever the editor last asked for, and is still usable.
    REQUIRE(window.inspector()->target().object == restless->selection().object);
    REQUIRE(window.inspector()->rows() == QStringList{QStringLiteral("mtu")});

    // Again, but with the signal genuinely in flight inside QLineEdit's own focus handler
    // rather than emitted by the test. That is the path on which a widget destroyed by the
    // rebuild would be written to after the slot returned, and it is the path a user takes
    // every time they type a number and press Tab.
    const std::string target = window.inspector()->target().object;
    auto* again = qobject_cast<QLineEdit*>(
        window.inspector()->editor_for(QStringLiteral("mtu")));
    REQUIRE(again != nullptr);
    again->setText(QStringLiteral("9000"));
    QFocusEvent out(QEvent::FocusOut, Qt::TabFocusReason);
    QApplication::sendEvent(again, &out);
    const model::Node* edited = nullptr;
    for (const model::Node& n : host.model().nodes) {
        if (n.name == target) edited = &n;
    }
    REQUIRE(edited != nullptr);
    REQUIRE(edited->attrs.size() == 1);
    REQUIRE(edited->attrs[0].value.i == 9000);
    // The sheet is still a working sheet afterwards.
    REQUIRE(window.inspector()->rows() == QStringList{QStringLiteral("mtu")});
    REQUIRE(window.inspector()->editor_for(QStringLiteral("mtu")) != nullptr);
}

TEST_CASE("the host outliving the window announces to nobody") {
    FrameHost host{ui::Document(two_nodes())};
    {
        auto window = std::make_unique<MainWindow>(host);
        window->add_editor(new OutlineEditor(host));
        REQUIRE(host.submit(std::make_unique<ui::SetAttr>(ui::SetAttr::Target::Node, "n1", "mtu",
                                                          model::Value::integer(1))) ==
                ui::EditError::Ok);
    }
    // Every edit route the host offers, with the window gone. The observer must be gone too.
    REQUIRE(host.submit(std::make_unique<ui::SetAttr>(ui::SetAttr::Target::Node, "n2", "mtu",
                                                      model::Value::integer(2))) ==
            ui::EditError::Ok);
    REQUIRE(host.undo());
    REQUIRE(host.redo());
    host.reset(ui::frame::new_document());
    REQUIRE(host.model().nodes.empty());
}

TEST_CASE("a document replaced under an editor leaves nothing pointing into the old one") {
    FrameHost host{ui::Document(two_nodes())};
    MainWindow window(host);
    auto* outline = new OutlineEditor(host);
    window.add_editor(outline);

    QTreeWidget* tree = outline_tree(*outline);
    REQUIRE(tree != nullptr);
    tree->setCurrentItem(tree->topLevelItem(0));
    REQUIRE(outline->selection().kind == Selection::Kind::Node);
    REQUIRE(window.inspector()->rows() == QStringList{QStringLiteral("mtu")});

    // A different document, with an object of the same name but a different interface: a stale
    // cached definition would show the old attribute against the new node.
    model::Model other;
    other.name = "other";
    model::NodeModel nm;
    nm.name = "router";
    nm.attributes.push_back(int_attr("hops"));
    other.node_models.push_back(nm);
    model::Node n;
    n.name = "n1";
    n.node_model = "router";
    other.nodes.push_back(n);
    host.reset(ui::Document(other));

    // The outline must not keep a row highlighted for "the same name" in a different document:
    // the frame has dropped the inspector's target, and `report_selection` emits only on a
    // change, so a kept selection makes the object unselectable until something else is picked.
    REQUIRE(outline->selection().empty());
    REQUIRE(window.inspector()->target().empty());
    REQUIRE(window.inspector()->rows().isEmpty());  // the sheet says "Nothing selected"
    tree->setCurrentItem(tree->topLevelItem(0));
    REQUIRE(outline->selection().object == "n1");
    REQUIRE(window.inspector()->rows() == QStringList{QStringLiteral("hops")});
}

TEST_CASE("a double the format cannot hold is not an edit, typed or already there") {
    // An attribute carrying a value no file could have held - a double that is not finite - is
    // what an in-progress document looks like after a bad edit. Tabbing through the sheet reads
    // the widget back and compares it with the model; if that comparison says "different" for a
    // value equal to itself, merely LOOKING at the object edits the document, which costs the
    // user an undo step and a modified flag they did not ask for.
    model::Model m;
    m.name = "nan";
    model::NodeModel nm;
    nm.name = "station";
    {
        model::AttrDef d;
        d.name = "rate";
        d.kind = model::ValueKind::Double;
        d.promoted = true;
        nm.attributes.push_back(d);
    }
    m.node_models.push_back(nm);
    model::Node n;
    n.name = "n1";
    n.node_model = "station";
    n.attrs.push_back(
        model::NamedValue{"rate", model::Value::real(std::numeric_limits<double>::quiet_NaN())});
    m.nodes.push_back(std::move(n));

    FrameHost host{ui::Document(m)};
    MainWindow window(host);
    Selection s;
    s.kind = Selection::Kind::Node;
    s.object = "n1";
    window.inspector()->set_target(s);

    auto* line = qobject_cast<QLineEdit*>(window.inspector()->editor_for(QStringLiteral("rate")));
    REQUIRE(line != nullptr);
    const bool was_modified = host.document().modified();
    line->editingFinished();  // focus left the field; nothing was typed
    line->editingFinished();
    REQUIRE(host.document().modified() == was_modified);
    REQUIRE_FALSE(host.document().can_undo());

    // And the way a user gets there in the first place: `QString::toDouble` reports SUCCESS for
    // "nan", "inf" and "-inf", so a sheet that trusts it writes a value `model::validate`
    // refuses - which costs the user the ability to save the document at all, because
    // `model::write` validates before it serialises.
    for (const char* typed : {"nan", "inf", "-inf", "NaN"}) {
        line->setText(QString::fromLatin1(typed));
        line->editingFinished();
        REQUIRE_FALSE(host.document().can_undo());
        // The field is put back to what the model says, as it is for "twelve".
        REQUIRE(line->text() == QStringLiteral("nan"));
    }
    // A finite one still edits.
    line->setText(QStringLiteral("2.5e9"));
    line->editingFinished();
    REQUIRE(host.document().can_undo());
    REQUIRE(host.model().nodes[0].attrs[0].value.d == 2.5e9);
    REQUIRE(model::write(host.model()).has_value());  // and the document can be saved
}
