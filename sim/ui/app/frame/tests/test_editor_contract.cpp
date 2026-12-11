// The editor contract, attacked at the places where "it works" and "it works correctly" come
// apart: a selection carried across a document that was replaced, a list that a schema nests one
// level down, text that parses as a number but is not one, and a value edit that must not pull
// the sheet apart under the widget that asked for it.
//
// Every test here is written against the frame's own stated rules (sim/docs/ui-frame.md and the
// comments in editor.hpp / inspector.hpp), not against what the code happens to do.
#include <QAction>
#include <QCoreApplication>
#include <QEvent>
#include <QCheckBox>
#include <QLineEdit>
#include <QPointer>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QTreeWidgetItemIterator>
#include <catch2/catch_test_macros.hpp>
#include <functional>
#include <memory>
#include <optional>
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
using netlab::ui::frame::FrameHost;
using netlab::ui::frame::MainWindow;
using netlab::ui::frame::OutlineEditor;
using netlab::ui::frame::SaveAnswer;
using netlab::ui::frame::Selection;

namespace {

// The eleven-line host again, because a sheet needs no window: it records what was submitted and
// replays what the frame does after an accepted edit.
class RecordingHost final : public ui::frame::DocumentHost {
public:
    explicit RecordingHost(model::Model m) : doc_(std::move(m)) {}

    const model::Model& model() const override { return doc_.model(); }
    const ui::Validity& validity() const override { return doc_.validity(); }
    ui::EditError submit(ui::CommandPtr c) override {
        log.push_back(c->describe());
        const ui::EditError e = doc_.run(std::move(c));
        if (e == ui::EditError::Ok && after) after();
        return e;
    }

    ui::Document doc_;
    std::vector<std::string> log;
    std::function<void()> after;
};

Selection node_sel(const char* name) {
    Selection s;
    s.kind = Selection::Kind::Node;
    s.object = name;
    return s;
}

model::AttrDef attr(std::string name, model::ValueKind kind, bool promoted) {
    model::AttrDef d;
    d.name = std::move(name);
    d.kind = kind;
    d.promoted = promoted;
    return d;
}

// Three nodes, one link, one promoted int attribute: the smallest document that can be selected
// in, edited and re-opened.
model::Model net() {
    model::Model m;
    m.name = "net";

    model::NodeModel nm;
    nm.name = "station";
    nm.attributes.push_back(attr("mtu", model::ValueKind::Int, true));
    m.node_models.push_back(nm);

    model::LinkModel lm;
    lm.name = "l10";
    lm.rate_bps = 1e7;
    m.link_models.push_back(lm);

    for (const char* n : {"n1", "n2", "n3"}) {
        model::Node node;
        node.name = n;
        node.node_model = "station";
        m.nodes.push_back(node);
    }
    model::Link l;
    l.name = "l1";
    l.link_model = "l10";
    l.a = "n1";
    l.b = "n2";
    m.links.push_back(l);
    return m;
}

// Every modal question answered by the test rather than by a dialog.
struct Answers {
    std::optional<QString> open_path;
    std::optional<QString> save_path;
    SaveAnswer answer = SaveAnswer::Discard;
    int errors = 0;
    QString last_error;

    void install(MainWindow& w) {
        w.set_save_prompt([this](const QString&) { return answer; });
        w.set_open_chooser([this](const QString&) { return open_path; });
        w.set_save_chooser([this](const QString&) { return save_path; });
        w.set_error_reporter([this](const QString& m) {
            ++errors;
            last_error = m;
        });
    }
};

const model::Value* assigned(const model::Model& m, const char* node, const char* name) {
    for (const model::Node& n : m.nodes) {
        if (n.name != node) continue;
        for (const model::NamedValue& nv : n.attrs) {
            if (nv.name == name) return &nv.value;
        }
    }
    return nullptr;
}

// The row of the sheet whose label is `leaf`, reached through the widget tree because the current
// row is what the two list buttons follow and nothing else can set it.
QTreeWidgetItem* row_item(AttributeInspector& sheet, const QString& leaf) {
    auto* tree = sheet.findChild<QTreeWidget*>(QStringLiteral("inspector.tree"));
    if (tree == nullptr) return nullptr;
    for (QTreeWidgetItemIterator it(tree); *it != nullptr; ++it) {
        if ((*it)->text(0) == leaf) return *it;
    }
    return nullptr;
}

void focus_row(AttributeInspector& sheet, const QString& leaf) {
    auto* tree = sheet.findChild<QTreeWidget*>(QStringLiteral("inspector.tree"));
    REQUIRE(tree != nullptr);
    QTreeWidgetItem* item = row_item(sheet, leaf);
    REQUIRE(item != nullptr);
    tree->setCurrentItem(item);
}

}  // namespace

// --- the selection across a document that was replaced -------------------------------------

TEST_CASE("a replaced document leaves no selection behind, even when the names survive",
          "[ui][frame]") {
    // The frame's rule (editor.hpp, ChangeScope::Reloaded): "everything you cached is rubbish".
    // A name is the one thing an editor is told it may cache - across an EDIT. Across a reload it
    // is a name in a document that is gone, and the fact that the new document happens to use the
    // same name does not make it the same object.
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("same_names.nlm"));
    model::Model other = net();
    other.name = "other";
    other.nodes[1].attrs.push_back(model::NamedValue{"mtu", model::Value::integer(9000)});
    REQUIRE(model::write_file(other, path.toStdString()).has_value());

    FrameHost host{ui::Document{net()}};
    MainWindow window(host);
    Answers answers;
    answers.install(window);
    auto* outline = new OutlineEditor(host);
    window.add_editor(outline);

    REQUIRE(outline->select(node_sel("n2")));
    REQUIRE(window.inspector()->target() == node_sel("n2"));

    answers.open_path = path;
    window.action(MainWindow::Action::Open)->trigger();
    REQUIRE(host.model().name == "other");
    REQUIRE(answers.errors == 0);

    // The selection belonged to the document that was closed.
    CHECK(outline->selection().empty());

    // And the user can get the sheet back by selecting that node again. This is the part that
    // costs correctness: `report_selection` suppresses what it believes is an unchanged
    // selection, so an editor still holding the old name emits nothing when the user clicks the
    // row - the object is highlighted in the view and the inspector refuses to show it.
    REQUIRE(outline->select(node_sel("n2")));
    CHECK(window.inspector()->target() == node_sel("n2"));
    CHECK_FALSE(window.inspector()->rows().isEmpty());
}

// --- a list the schema nests one level down --------------------------------------------------

namespace {

// A promoted compound with a list field. `promoted` is a property of the ATTRIBUTE, which is what
// `model::validate`'s `check_assignment` looks at: it reads the root attribute's `promoted` and
// `derived` and never descends. So the nested field's own flag says nothing about whether the
// assignment is legal, and the inspector must not read it as if it did.
model::Model nested_list_model(bool root_promoted, bool field_promoted) {
    model::Model m;
    m.name = "nested";

    model::AttrDef cfg = attr("cfg", model::ValueKind::Compound, root_promoted);
    model::AttrDef ports = attr("ports", model::ValueKind::List, field_promoted);
    ports.element_kind = model::ValueKind::Int;
    cfg.fields.push_back(ports);

    model::NodeModel nm;
    nm.name = "station";
    nm.attributes.push_back(cfg);
    m.node_models.push_back(nm);

    model::Node n;
    n.name = "n1";
    n.node_model = "station";
    m.nodes.push_back(n);
    return m;
}

}  // namespace

TEST_CASE("a list nested in a promoted compound can be grown and shrunk", "[ui][inspector]") {
    RecordingHost host(nested_list_model(true, false));
    REQUIRE(host.validity().valid);
    AttributeInspector sheet(host);
    host.after = [&sheet] { sheet.refresh(); };
    sheet.set_target(node_sel("n1"));

    REQUIRE(sheet.rows() == QStringList{QStringLiteral("cfg"), QStringLiteral("cfg.ports")});

    // The assignment this would produce is one `model::validate` accepts, so the sheet must
    // produce it rather than refuse an edit the document allows.
    REQUIRE(sheet.append_list_item(QStringLiteral("cfg.ports")));
    REQUIRE(host.log == std::vector<std::string>{"set cfg on n1"});
    CHECK(host.validity().valid);
    const model::Value* cfg = assigned(host.model(), "n1", "cfg");
    REQUIRE(cfg != nullptr);
    REQUIRE(cfg->fields.size() == 1);
    CHECK(cfg->fields[0].name == "ports");
    CHECK(cfg->fields[0].value.items.size() == 1);

    // The buttons say the same thing the API does.
    focus_row(sheet, QStringLiteral("ports"));
    CHECK(sheet.add_item_button()->isEnabled());

    focus_row(sheet, QStringLiteral("[0]"));
    CHECK(sheet.remove_item_button()->isEnabled());

    REQUIRE(sheet.remove_list_item(QStringLiteral("cfg.ports"), 0));
    cfg = assigned(host.model(), "n1", "cfg");
    REQUIRE(cfg != nullptr);
    REQUIRE(cfg->fields.size() == 1);
    CHECK(cfg->fields[0].value.items.empty());
    CHECK(host.validity().valid);
}

TEST_CASE("a list under an attribute that is not promoted offers no edit at all",
          "[ui][inspector]") {
    // The mirror of the test above, and the one that costs the document: the root attribute
    // refuses an instance assignment, so an append would be an edit the validator rejects. An
    // enabled button that submits one turns a valid document into one that cannot even be saved.
    RecordingHost host(nested_list_model(false, true));
    REQUIRE(host.validity().valid);
    AttributeInspector sheet(host);
    host.after = [&sheet] { sheet.refresh(); };
    sheet.set_target(node_sel("n1"));

    REQUIRE(sheet.rows() == QStringList{QStringLiteral("cfg"), QStringLiteral("cfg.ports")});

    focus_row(sheet, QStringLiteral("ports"));
    CHECK_FALSE(sheet.add_item_button()->isEnabled());

    CHECK_FALSE(sheet.append_list_item(QStringLiteral("cfg.ports")));
    CHECK(host.log.empty());
    CHECK(host.validity().valid);
    CHECK(assigned(host.model(), "n1", "cfg") == nullptr);
}

// --- text that parses as a number but is not one ---------------------------------------------

namespace {

model::Model double_model() {
    model::Model m;
    m.name = "doubles";

    model::AttrDef rate = attr("rate", model::ValueKind::Double, true);
    rate.has_range = true;
    rate.min = 0.0;
    rate.max = 1e9;
    model::AttrDef mtu = attr("mtu", model::ValueKind::Int, true);

    model::NodeModel nm;
    nm.name = "station";
    nm.attributes.push_back(rate);
    nm.attributes.push_back(mtu);
    m.node_models.push_back(nm);

    model::Node n;
    n.name = "n1";
    n.node_model = "station";
    m.nodes.push_back(n);
    return m;
}

}  // namespace

TEST_CASE("a double that is not finite is not an edit", "[ui][inspector]") {
    // `model::check_value` requires a double to be finite, and the attribute carries a range
    // besides. "nan" and "inf" parse as doubles, pass through a min/max clamp untouched (every
    // comparison against a NaN is false), and land in the document as a value no file can hold:
    // `model::write_file` validates, so from then on the document cannot be saved at all.
    RecordingHost host(double_model());
    REQUIRE(host.validity().valid);
    AttributeInspector sheet(host);
    host.after = [&sheet] { sheet.refresh(); };
    sheet.set_target(node_sel("n1"));

    auto* line = qobject_cast<QLineEdit*>(sheet.editor_for(QStringLiteral("rate")));
    REQUIRE(line != nullptr);

    for (const char* text : {"nan", "inf", "-inf"}) {
        line->setText(QString::fromLatin1(text));
        line->editingFinished();
        CHECK(host.log.empty());
        CHECK(host.validity().valid);
        CHECK(assigned(host.model(), "n1", "rate") == nullptr);
        // And the widget is put back to what the model says, as it is for any other text that is
        // not a number of this type.
        CHECK(line->text() == QStringLiteral("0"));
    }

    // A number inside the range still goes through, so the guard is not a ban on numbers.
    line->setText(QStringLiteral("1.5e8"));
    line->editingFinished();
    REQUIRE(host.log == std::vector<std::string>{"set rate on n1"});
    REQUIRE(assigned(host.model(), "n1", "rate") != nullptr);
    CHECK(assigned(host.model(), "n1", "rate")->d == 1.5e8);
}

TEST_CASE("the sheet shows the value the document holds, not the text that was typed",
          "[ui][inspector]") {
    // "007" parses to 7, which is what the model already holds, so there is no edit to make -
    // but leaving "007" in the widget leaves the sheet stating a value the document does not
    // have, which is the same lie as a stale modified flag, one row down.
    RecordingHost host(double_model());
    AttributeInspector sheet(host);
    host.after = [&sheet] { sheet.refresh(); };
    sheet.set_target(node_sel("n1"));

    auto* line = qobject_cast<QLineEdit*>(sheet.editor_for(QStringLiteral("mtu")));
    REQUIRE(line != nullptr);
    line->setText(QStringLiteral("7"));
    line->editingFinished();
    REQUIRE(host.log == std::vector<std::string>{"set mtu on n1"});

    line->setText(QStringLiteral("007"));
    line->editingFinished();
    CHECK(host.log.size() == 1);  // nothing changed, so nothing was submitted
    CHECK(line->text() == QStringLiteral("7"));

    line->setText(QStringLiteral("  7  "));
    line->editingFinished();
    CHECK(host.log.size() == 1);
    CHECK(line->text() == QStringLiteral("7"));
}

// --- a value edit must not pull the sheet apart ----------------------------------------------

namespace {

// A document whose assigned value has the wrong KIND for its list attribute. The frame's premise
// is that a document is allowed to be invalid while it is being built, so the sheet is handed
// documents like this one; it must not react to them by destroying the widget it is being driven
// from.
model::Model broken_list_model() {
    model::Model m;
    m.name = "broken";

    model::AttrDef hops = attr("hops", model::ValueKind::List, true);
    hops.element_kind = model::ValueKind::Int;

    model::NodeModel nm;
    nm.name = "station";
    nm.attributes.push_back(hops);
    nm.attributes.push_back(attr("mtu", model::ValueKind::Int, true));
    m.node_models.push_back(nm);

    model::Node n;
    n.name = "n1";
    n.node_model = "station";
    n.attrs.push_back(model::NamedValue{"hops", model::Value::integer(5)});  // not a list
    m.nodes.push_back(n);
    return m;
}

}  // namespace

TEST_CASE("a value edit does not rebuild the sheet under the widget that asked for it",
          "[ui][inspector]") {
    RecordingHost host(broken_list_model());
    REQUIRE_FALSE(host.validity().valid);  // the validator sees the mismatch too
    AttributeInspector sheet(host);
    host.after = [&sheet] { sheet.refresh(); };
    sheet.set_target(node_sel("n1"));

    QPointer<QWidget> before = sheet.editor_for(QStringLiteral("mtu"));
    REQUIRE(before != nullptr);
    auto* line = qobject_cast<QLineEdit*>(before.data());
    REQUIRE(line != nullptr);

    line->setText(QStringLiteral("1500"));
    line->editingFinished();
    REQUIRE(host.log == std::vector<std::string>{"set mtu on n1"});

    // The refresh the frame runs after the edit found the row set unchanged, so the widget whose
    // signal we are in is the same widget. A rebuild here deletes it while Qt is still inside its
    // `editingFinished` emission, which is a use-after-free in a real window - the sheet's own
    // rule (inspector.hpp) is that a rebuild "must never run from inside one of their signals".
    CHECK(sheet.editor_for(QStringLiteral("mtu")) == before.data());
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    CHECK(before != nullptr);
}

// --- deleting an object that something else refers to ----------------------------------------

TEST_CASE("deleting a node a scenario refers to takes its override and gives it back", "[ui][frame]") {
    // This case was written to PIN a defect, and it now asserts the fix instead. As written, the
    // node's links went with it and came back, but the scenario's override was left pointing at a
    // name that was no longer there: a document that could not be SAVED, that nothing in the
    // frame could repair except undo, because there is no scenario editor yet. The note left here
    // said the fix belonged in `ui::DeleteNode`, symmetric with `ui::RenameNode`, which already
    // rewrites overrides and statistic selections.
    //
    // The review of sim/ui/core found the same defect independently, from inside that layer, and
    // did exactly that - two reviewers of two different pieces, one bug. So the assertions below
    // are the fixed behaviour, and the half worth testing is not that the delete removes the
    // override, which a count would show, but that an undo brings it back AT ITS POSITION in the
    // scenario it belonged to - which is what `host.model() == original` says and a count does not.
    //
    // The scenario's STATISTIC SELECTION still names the deleted node, and that is CORRECT,
    // which is worth stating here because it looks like the same defect and is not. A
    // selection's `scope` is a PATTERN, not a reference: `netmodel`'s own parameter is called
    // `owner_pattern` (network.cpp, `request_vectors`) and the statistics layer matches it, so a
    // scope that names nothing collects nothing and costs nothing - and a scope the user wrote
    // to match objects they have not created yet is a scope a delete must not touch. The
    // override was different in kind: it made the document INVALID and unsaveable.
    //
    // The asymmetry with `RenameNode`, which does rewrite an exactly-matching scope, is
    // deliberate too: a rename keeps a selection meaning what it meant, where a sweep on delete
    // would destroy one. sim/docs/ui-core.md section 4 is where that decision is recorded.
    model::Model m = net();
    model::Scenario s;
    s.name = "base";
    s.seed = 7;
    s.duration = SimTime::from_ms(1000);
    model::Override o;
    o.target_kind = model::TargetKind::Node;
    o.target = "n2";
    o.attr = "mtu";
    o.value = model::Value::integer(1500);
    s.overrides.push_back(o);
    model::StatSelection ss;
    ss.scope = "n2";
    ss.name = "throughput";
    s.statistics.push_back(ss);
    m.scenarios.push_back(s);

    const model::Model original = m;
    FrameHost host{ui::Document{std::move(m)}};
    MainWindow window(host);
    Answers answers;
    answers.install(window);
    auto* outline = new OutlineEditor(host);
    window.add_editor(outline);
    REQUIRE(host.validity().valid);

    REQUIRE(outline->select(node_sel("n2")));
    QAction* del = outline->menu_actions().front();
    REQUIRE(del->isEnabled());
    del->trigger();

    // Gone, with its link and with the override that named it - and the document is still valid,
    // so the status area has nothing to report and no dialog was raised.
    CHECK(host.model().nodes.size() == 2);
    CHECK(host.model().links.empty());
    CHECK(host.model().scenarios.at(0).overrides.empty());
    CHECK(host.validity().valid);
    CHECK(answers.errors == 0);
    CHECK_FALSE(window.validity_text().startsWith(QStringLiteral("Invalid:")));
    // The one that is left, pinned so that fixing it has to come back here: the statistic
    // selection still names a node that is gone, and the document calls itself valid anyway.
    CHECK(host.model().scenarios.at(0).statistics.size() == 1);
    CHECK(host.model().scenarios.at(0).statistics.at(0).scope == "n2");

    window.action(MainWindow::Action::Undo)->trigger();
    CHECK(host.model() == original);  // every list in the order it was in, the override included
    CHECK(host.validity().valid);
    CHECK_FALSE(host.document().modified());  // undone back to where the document started
    CHECK(window.windowTitle() == QStringLiteral("net - NetLab"));

    window.action(MainWindow::Action::Redo)->trigger();
    CHECK(host.model().nodes.size() == 2);
    CHECK(host.model().scenarios.at(0).overrides.empty());
    CHECK(host.validity().valid);

    // And it SAVES in that state, which is the point of the fix: before it, this document could
    // only be rescued by an undo. Saving moves the save point, so the undo that follows leaves the
    // document modified again - one step away from the file on disk - and the title says so.
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    CHECK(window.do_save_to(dir.filePath(QStringLiteral("deleted.nlm"))));
    CHECK(answers.errors == 0);
    CHECK_FALSE(host.document().modified());
    CHECK(window.windowTitle() == QStringLiteral("deleted.nlm - NetLab"));

    window.action(MainWindow::Action::Undo)->trigger();
    CHECK(host.model() == original);
    CHECK(host.document().modified());
    CHECK(window.windowTitle() == QStringLiteral("*deleted.nlm - NetLab"));
}

// --- the save point, undone past and redone forward -----------------------------------------

TEST_CASE("the modified flag follows the save point in both directions", "[ui][frame]") {
    // What a user means by "has this been saved": not "has anything happened", but "does the file
    // on disk hold what is in front of me". Undoing back to the point of the last save has to
    // clear the flag, redoing away from it has to set it again, and an edit made from BEFORE the
    // save point discards the branch the save was on, after which no amount of undo can honestly
    // call the document saved again.
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("point.nlm"));

    FrameHost host{ui::Document{net()}};
    MainWindow window(host);
    Answers answers;
    answers.install(window);
    auto* outline = new OutlineEditor(host);
    window.add_editor(outline);

    auto set_mtu = [&host](std::int64_t v) {
        REQUIRE(host.submit(std::make_unique<ui::SetAttr>(ui::SetAttr::Target::Node, "n1", "mtu",
                                                          model::Value::integer(v))) ==
                ui::EditError::Ok);
    };

    set_mtu(1000);
    CHECK(host.document().modified());
    answers.save_path = path;
    window.action(MainWindow::Action::SaveAs)->trigger();
    REQUIRE(answers.errors == 0);
    REQUIRE_FALSE(host.document().modified());

    set_mtu(2000);
    CHECK(host.document().modified());
    CHECK(window.windowTitle() == QStringLiteral("*point.nlm - NetLab"));

    // Back to the save point: the file holds this.
    window.action(MainWindow::Action::Undo)->trigger();
    CHECK_FALSE(host.document().modified());
    CHECK(window.windowTitle() == QStringLiteral("point.nlm - NetLab"));

    // Past it: the file holds something the document no longer does.
    window.action(MainWindow::Action::Undo)->trigger();
    CHECK(host.document().modified());

    // Forward again through the save point.
    window.action(MainWindow::Action::Redo)->trigger();
    CHECK_FALSE(host.document().modified());
    window.action(MainWindow::Action::Redo)->trigger();
    CHECK(host.document().modified());

    SECTION("an edit from before the save point discards the branch the save was on") {
        window.action(MainWindow::Action::Undo)->trigger();
        window.action(MainWindow::Action::Undo)->trigger();  // before the save
        REQUIRE(host.document().modified());
        set_mtu(3000);  // the saved state is now unreachable
        CHECK(host.document().modified());
        CHECK_FALSE(window.action(MainWindow::Action::Redo)->isEnabled());
        window.action(MainWindow::Action::Undo)->trigger();
        CHECK(host.document().modified());  // and undo cannot honestly clear the flag
        CHECK_FALSE(window.action(MainWindow::Action::Undo)->isEnabled());
    }
}

// --- what ChangeScope::Edited may and may not promise ----------------------------------------

TEST_CASE("a rename moves the names an editor was told it could cache", "[ui][frame]") {
    // `ChangeScope::Edited` tells an editor the model is the same model, which the frame's own
    // documentation turned into "your cached object NAMES still mean what they meant". That is
    // true of every command in the set except `ui::RenameNode`, which exists: it rewrites the
    // name and everything that referred to it, and an editor holding the old one is holding
    // nothing. This test pins what the frame actually does about it today - the outline cannot
    // find the name, so it drops the selection, and the sheet goes with it - so that the author
    // of a canvas (which is where renaming will live) finds the behaviour stated rather than
    // discovering it. Carrying the selection across a rename needs the command to be able to say
    // what it renamed, which is a change to `ui::Command` in sim/ui/core.
    FrameHost host{ui::Document{net()}};
    MainWindow window(host);
    Answers answers;
    answers.install(window);
    auto* outline = new OutlineEditor(host);
    window.add_editor(outline);

    REQUIRE(outline->select(node_sel("n1")));
    REQUIRE(window.inspector()->target() == node_sel("n1"));
    REQUIRE_FALSE(window.inspector()->rows().isEmpty());

    REQUIRE(host.submit(std::make_unique<ui::RenameNode>("n1", "edge")) == ui::EditError::Ok);
    // The link that ended on it followed the rename; the selection did not.
    CHECK(host.model().links.front().a == "edge");
    CHECK(outline->selection().empty());
    CHECK(window.inspector()->target().empty());

    // Undo puts the name back, and the selection stays dropped rather than reappearing.
    window.action(MainWindow::Action::Undo)->trigger();
    CHECK(host.model().nodes.front().name == "n1");
    CHECK(outline->selection().empty());
}

// --- a containment chain that loops ----------------------------------------------------------

TEST_CASE("a subnet parented below itself is shown, not woven into a loop", "[ui][frame]") {
    // `model::validate` refuses a containment cycle and `ui::Reparent` returns `WouldCycle`
    // rather than making one, so this document cannot be reached through the frame today - but
    // the frame's premise is that it displays whatever the document holds, and the outline is the
    // editor the next four authors will copy. Two subnets each naming the other as parent must
    // not become two tree items each owning the other: neither would be reachable from the
    // tree's root, so neither would be drawn, and nothing would ever delete them.
    model::Model m = net();
    model::Subnet a;
    a.name = "a";
    a.parent = "b";
    model::Subnet b;
    b.name = "b";
    b.parent = "a";
    m.subnets.push_back(a);
    m.subnets.push_back(b);
    for (model::Node& n : m.nodes) n.subnet = "a";

    FrameHost host{ui::Document{std::move(m)}};
    REQUIRE_FALSE(host.validity().valid);  // the validator sees the loop
    MainWindow window(host);
    auto* outline = new OutlineEditor(host);
    window.add_editor(outline);

    auto* tree = outline->findChild<QTreeWidget*>(QStringLiteral("outline.tree"));
    REQUIRE(tree != nullptr);
    int subnets_in_tree = 0;
    for (QTreeWidgetItemIterator it(tree); *it != nullptr; ++it) {
        if ((*it)->text(1) == QStringLiteral("subnet")) ++subnets_in_tree;
    }
    CHECK(subnets_in_tree == 2);
    // And they are still objects the user can select, which is the point of showing an invalid
    // document rather than refusing to draw it.
    CHECK(tree->topLevelItemCount() > 0);
}
