// The window, driven through its actions rather than through its private methods: find the
// QAction, trigger it, and look at what the document and the widgets then say.
//
// A frame whose tests only construct widgets has not been tested, so nothing here calls an
// internal helper that a user could not reach.
#include <QAction>
#include <QFile>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <catch2/catch_test_macros.hpp>
#include <expected>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "qt_strings.hpp"

#include "netlab/model/io.hpp"
#include "netlab/ui/commands.hpp"
#include "netlab/ui/frame/host.hpp"
#include "netlab/ui/frame/main_window.hpp"
#include "netlab/ui/frame/outline.hpp"

using namespace netlab;
using netlab::ui::frame::ChangeScope;
using netlab::ui::frame::Editor;
using netlab::ui::frame::FrameHost;
using netlab::ui::frame::MainWindow;
using netlab::ui::frame::OutlineEditor;
using netlab::ui::frame::SaveAnswer;
using netlab::ui::frame::Selection;

namespace {

// The shortest thing that satisfies the editor interface: it counts what the frame tells it, and
// lets a test play the part of the user selecting something and asking for an edit.
class ProbeEditor final : public Editor {
public:
    ProbeEditor(ui::frame::DocumentHost& host, QString title)
        : Editor(host), title_(std::move(title)) {
        own_ = new QAction(QStringLiteral("Probe thing"), this);
        own_->setObjectName(QStringLiteral("probe.thing"));
    }

    QString tab_title() const override { return title_; }
    void document_changed(ChangeScope scope) override {
        ++changes;
        scopes.push_back(scope);
    }
    QList<QAction*> menu_actions() const override { return {own_}; }

    void pick(const Selection& s) { report_selection(s); }
    ui::EditError ask(ui::CommandPtr c) { return submit(std::move(c)); }
    std::size_t node_count() const { return model().nodes.size(); }

    int changes = 0;
    std::vector<ChangeScope> scopes;

private:
    QString title_;
    QAction* own_ = nullptr;
};

model::Model net() {
    model::Model m;
    m.name = "net";

    model::NodeModel nm;
    nm.name = "station";
    model::AttrDef mtu;
    mtu.name = "mtu";
    mtu.kind = model::ValueKind::Int;
    mtu.promoted = true;
    nm.attributes.push_back(mtu);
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

Selection node_sel(const char* name) {
    Selection s;
    s.kind = Selection::Kind::Node;
    s.object = name;
    return s;
}

// Every modal question the frame can ask, answered by the test instead of by a dialog.
struct Answers {
    int prompts = 0;
    int errors = 0;
    SaveAnswer answer = SaveAnswer::Discard;
    std::optional<QString> open_path;
    std::optional<QString> save_path;
    QString last_error;

    void install(MainWindow& w) {
        w.set_save_prompt([this](const QString&) {
            ++prompts;
            return answer;
        });
        w.set_open_chooser([this](const QString&) { return open_path; });
        w.set_save_chooser([this](const QString&) { return save_path; });
        w.set_error_reporter([this](const QString& m) {
            ++errors;
            last_error = m;
        });
    }
};

}  // namespace

TEST_CASE("an editor is told about every edit, whoever made it", "[ui][frame]") {
    FrameHost host{ui::Document{net()}};
    MainWindow window(host);
    auto* a = new ProbeEditor(host, QStringLiteral("A"));
    auto* b = new ProbeEditor(host, QStringLiteral("B"));
    window.add_editor(a);
    window.add_editor(b);
    REQUIRE(window.editor_count() == 2);
    a->changes = 0;
    b->changes = 0;

    // An editor submits; both editors hear about it, the submitter included.
    REQUIRE(a->ask(std::make_unique<ui::AddNode>("n4", "station", 1.0, 2.0)) == ui::EditError::Ok);
    CHECK(a->changes == 1);
    CHECK(b->changes == 1);
    CHECK(a->scopes.back() == ChangeScope::Edited);
    CHECK(a->node_count() == 4);

    // A refused edit changed nothing, so nobody is told to rebuild.
    CHECK(a->ask(std::make_unique<ui::AddNode>("n4", "station", 0.0, 0.0)) ==
          ui::EditError::NameInUse);
    CHECK(a->changes == 1);
    CHECK(b->changes == 1);
    CHECK(a->node_count() == 4);
}

TEST_CASE("undo and redo move the model, and the menu says what they will do", "[ui][frame]") {
    FrameHost host{ui::Document{net()}};
    MainWindow window(host);
    auto* outline = new OutlineEditor(host);
    window.add_editor(outline);

    QAction* undo = window.action(MainWindow::Action::Undo);
    QAction* redo = window.action(MainWindow::Action::Redo);
    REQUIRE(undo != nullptr);
    REQUIRE(redo != nullptr);
    CHECK_FALSE(undo->isEnabled());
    CHECK(undo->text() == "Undo");
    CHECK_FALSE(redo->isEnabled());

    // The user selects a node in an editor and asks that editor to delete it.
    REQUIRE(outline->select(node_sel("n2")));
    REQUIRE(outline->delete_action()->isEnabled());
    outline->delete_action()->trigger();

    CHECK(host.model().nodes.size() == 2);
    CHECK(host.model().links.empty());  // the link that ended on n2 went with it
    REQUIRE(undo->isEnabled());
    CHECK(undo->text() == "Undo delete n2");

    undo->trigger();
    CHECK(host.model().nodes.size() == 3);
    CHECK(host.model().links.size() == 1);
    CHECK_FALSE(undo->isEnabled());
    CHECK(undo->text() == "Undo");
    REQUIRE(redo->isEnabled());
    CHECK(redo->text() == "Redo delete n2");

    redo->trigger();
    CHECK(host.model().nodes.size() == 2);
    CHECK(undo->text() == "Undo delete n2");
    CHECK_FALSE(redo->isEnabled());
}

TEST_CASE("the title shows the document and whether it has been changed", "[ui][frame]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("net.nlm"));

    FrameHost host{ui::Document{net()}};
    MainWindow window(host);
    Answers answers;
    answers.install(window);
    auto* probe = new ProbeEditor(host, QStringLiteral("P"));
    window.add_editor(probe);

    CHECK(window.windowTitle() == "net - NetLab");

    REQUIRE(probe->ask(std::make_unique<ui::MoveNode>("n1", 10.0, 20.0)) == ui::EditError::Ok);
    CHECK(window.windowTitle() == "*net - NetLab");

    // Save As through the action, with the chooser answering for the dialog.
    answers.save_path = path;
    probe->scopes.clear();
    window.action(MainWindow::Action::SaveAs)->trigger();
    CHECK(answers.errors == 0);
    CHECK(window.windowTitle() == "net.nlm - NetLab");
    // A save changes no model data, and an editor is told exactly that rather than being made
    // to rebuild: it is the one notification almost every editor ignores.
    REQUIRE(probe->scopes.size() == 1);
    CHECK(probe->scopes.front() == ChangeScope::Metadata);
    CHECK_FALSE(host.document().modified());
    // And what was written is a model the loader accepts, with the edit in it.
    const std::expected<model::Model, model::Error> back = model::load_file(path.toStdString());
    REQUIRE(back.has_value());
    CHECK(back->nodes.at(0).x == 10.0);

    // Undoing back to the saved state is not a modification.
    REQUIRE(probe->ask(std::make_unique<ui::MoveNode>("n1", 1.0, 1.0)) == ui::EditError::Ok);
    CHECK(window.windowTitle() == "*net.nlm - NetLab");
    window.action(MainWindow::Action::Undo)->trigger();
    CHECK(window.windowTitle() == "net.nlm - NetLab");
}

TEST_CASE("closing a modified document asks, and takes the answer seriously", "[ui][frame]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());

    SECTION("an unmodified document closes without a question") {
        FrameHost host{ui::Document{net()}};
        MainWindow window(host);
        Answers answers;
        answers.install(window);
        CHECK(window.close());
        CHECK(answers.prompts == 0);
    }

    SECTION("Cancel keeps the window and the work") {
        FrameHost host{ui::Document{net()}};
        MainWindow window(host);
        Answers answers;
        answers.answer = SaveAnswer::Cancel;
        answers.install(window);
        auto* probe = new ProbeEditor(host, QStringLiteral("P"));
        window.add_editor(probe);
        REQUIRE(probe->ask(std::make_unique<ui::MoveNode>("n1", 5.0, 5.0)) == ui::EditError::Ok);

        CHECK_FALSE(window.close());
        CHECK(answers.prompts == 1);
        CHECK(host.document().modified());
        CHECK(host.model().nodes.at(0).x == 5.0);
    }

    SECTION("Discard closes and loses the edit, which is what it says") {
        FrameHost host{ui::Document{net()}};
        MainWindow window(host);
        Answers answers;
        answers.answer = SaveAnswer::Discard;
        answers.install(window);
        auto* probe = new ProbeEditor(host, QStringLiteral("P"));
        window.add_editor(probe);
        REQUIRE(probe->ask(std::make_unique<ui::MoveNode>("n1", 5.0, 5.0)) == ui::EditError::Ok);

        CHECK(window.close());
        CHECK(answers.prompts == 1);
    }

    SECTION("Save writes the file first, and a failed save stops the close") {
        FrameHost host{ui::Document{net()}};
        MainWindow window(host);
        Answers answers;
        answers.answer = SaveAnswer::Save;
        answers.install(window);
        auto* probe = new ProbeEditor(host, QStringLiteral("P"));
        window.add_editor(probe);
        REQUIRE(probe->ask(std::make_unique<ui::MoveNode>("n1", 5.0, 5.0)) == ui::EditError::Ok);

        // The user cancels the file dialog: there is nowhere to save, so the close is abandoned
        // rather than quietly throwing the work away.
        answers.save_path = std::nullopt;
        CHECK_FALSE(window.close());
        CHECK(host.document().modified());

        answers.save_path = dir.filePath(QStringLiteral("saved.nlm"));
        CHECK(window.close());
        CHECK_FALSE(host.document().modified());
        CHECK(model::load_file(answers.save_path->toStdString()).has_value());
    }

    SECTION("a document that cannot be written is reported, not swallowed") {
        FrameHost host{ui::Document{net()}};
        MainWindow window(host);
        Answers answers;
        answers.install(window);
        answers.save_path = dir.filePath(QStringLiteral("no/such/dir/x.nlm"));
        window.action(MainWindow::Action::SaveAs)->trigger();
        CHECK(answers.errors == 1);
        CHECK(window.windowTitle() == "net - NetLab");
    }
}

TEST_CASE("File Open replaces the document, and every editor is told to start again", "[ui][frame]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("other.nlm"));
    model::Model other = net();
    other.name = "other";
    other.nodes.resize(1);
    other.links.clear();
    REQUIRE(model::write_file(other, path.toStdString()).has_value());

    FrameHost host{ui::Document{net()}};
    MainWindow window(host);
    Answers answers;
    answers.install(window);
    // The outline goes first, so it is the current tab and its selection is the one the shared
    // inspector follows.
    auto* outline = new OutlineEditor(host);
    auto* probe = new ProbeEditor(host, QStringLiteral("P"));
    window.add_editor(outline);
    window.add_editor(probe);
    REQUIRE(outline->select(node_sel("n2")));
    REQUIRE(window.inspector()->target() == node_sel("n2"));
    probe->scopes.clear();

    answers.open_path = path;
    window.action(MainWindow::Action::Open)->trigger();

    CHECK(host.model().name == "other");
    CHECK(host.model().nodes.size() == 1);
    REQUIRE_FALSE(probe->scopes.empty());
    CHECK(probe->scopes.back() == ChangeScope::Reloaded);
    // A selection is a name in the document that is gone, so it is dropped rather than carried
    // into a document where it might even resolve to something else.
    CHECK(window.inspector()->target().empty());
    CHECK(outline->selection().empty());
    // The history belongs to the document, so it went with it.
    CHECK_FALSE(window.action(MainWindow::Action::Undo)->isEnabled());

    SECTION("a file that is not a model is reported and the open document is kept") {
        const QString junk = dir.filePath(QStringLiteral("junk.nlm"));
        {
            QFile f(junk);
            REQUIRE(f.open(QIODevice::WriteOnly));
            f.write("not a model at all");
        }
        answers.open_path = junk;
        answers.errors = 0;
        window.action(MainWindow::Action::Open)->trigger();
        CHECK(answers.errors == 1);
        CHECK(host.model().name == "other");
    }
}

TEST_CASE("File New starts an empty document that the validator is happy with", "[ui][frame]") {
    FrameHost host{ui::Document{net()}};
    MainWindow window(host);
    Answers answers;
    answers.install(window);

    window.action(MainWindow::Action::New)->trigger();
    CHECK(host.model().nodes.empty());
    CHECK(host.validity().valid);
    CHECK(window.validity_text() == "Model valid");
    CHECK(window.windowTitle() == "untitled - NetLab");
    CHECK(answers.prompts == 0);  // nothing was modified
}

TEST_CASE("the status area carries the validator's verdict and never a dialog", "[ui][frame]") {
    FrameHost host{ui::Document{net()}};
    MainWindow window(host);
    Answers answers;
    answers.install(window);
    auto* probe = new ProbeEditor(host, QStringLiteral("P"));
    window.add_editor(probe);
    CHECK(window.validity_text() == "Model valid");

    // An edit that makes the model invalid is APPLIED: a model is allowed to be invalid while it
    // is being built, and refusing the edit instead would make a tool impossible to use.
    REQUIRE(probe->ask(std::make_unique<ui::MoveNode>(
                "n1", std::numeric_limits<double>::quiet_NaN(), 0.0)) == ui::EditError::Ok);
    CHECK_FALSE(host.validity().valid);
    CHECK(window.validity_text().startsWith("Invalid: "));
    // The user named that node; "nodes[0]" is what the validator calls it, and belongs in the
    // tooltip rather than in the line a person reads.
    CHECK(window.validity_text().endsWith("at node 'n1'"));
    // Not one dialog about it.
    CHECK(answers.errors == 0);
    CHECK(answers.prompts == 0);

    window.action(MainWindow::Action::Undo)->trigger();
    CHECK(window.validity_text() == "Model valid");
}

TEST_CASE("an editor's own actions are in the menu bar only while its tab is current", "[ui][frame]") {
    FrameHost host{ui::Document{net()}};
    MainWindow window(host);
    auto* a = new ProbeEditor(host, QStringLiteral("A"));
    auto* b = new ProbeEditor(host, QStringLiteral("B"));
    window.add_editor(a);
    window.add_editor(b);

    auto menu_of = [&window](const QString& title) -> QMenu* {
        for (QMenu* m : window.menuBar()->findChildren<QMenu*>()) {
            if (m->title() == title) return m;
        }
        return nullptr;
    };
    QMenu* ma = menu_of(QStringLiteral("A"));
    QMenu* mb = menu_of(QStringLiteral("B"));
    REQUIRE(ma != nullptr);
    REQUIRE(mb != nullptr);
    CHECK(ma->actions().size() == 1);

    window.show_editor(0);
    CHECK(ma->menuAction()->isVisible());
    CHECK_FALSE(mb->menuAction()->isVisible());
    window.show_editor(1);
    CHECK_FALSE(ma->menuAction()->isVisible());
    CHECK(mb->menuAction()->isVisible());
}

TEST_CASE("the inspector follows the current editor, and ignores the others", "[ui][frame]") {
    FrameHost host{ui::Document{net()}};
    MainWindow window(host);
    auto* a = new ProbeEditor(host, QStringLiteral("A"));
    auto* b = new ProbeEditor(host, QStringLiteral("B"));
    window.add_editor(a);
    window.add_editor(b);
    window.show_editor(0);

    a->pick(node_sel("n1"));
    CHECK(window.inspector()->target() == node_sel("n1"));
    CHECK(window.inspector()->rows() == QStringList{QStringLiteral("mtu")});

    // A selection in the tab the user is not looking at does not move the shared sheet.
    b->pick(node_sel("n3"));
    CHECK(window.inspector()->target() == node_sel("n1"));

    // Changing tabs adopts that editor's selection, which is why an editor keeps one.
    window.show_editor(1);
    CHECK(window.inspector()->target() == node_sel("n3"));

    // And an edit made in the sheet goes through the same command stack as everything else.
    window.show_editor(0);
    auto* line = qobject_cast<QLineEdit*>(window.inspector()->editor_for("mtu"));
    REQUIRE(line != nullptr);
    line->setText("9000");
    line->editingFinished();
    CHECK(window.action(MainWindow::Action::Undo)->text() == "Undo set mtu on n1");
    CHECK(host.model().nodes.at(0).attrs.size() == 1);
    CHECK(host.model().nodes.at(0).attrs.at(0).value.i == 9000);
}

TEST_CASE("the outline shows the document's containment and keeps its selection", "[ui][frame]") {
    model::Model m = net();
    model::Subnet s;
    s.name = "campus";
    m.subnets.push_back(s);
    m.nodes.at(2).subnet = "campus";

    FrameHost host{ui::Document{std::move(m)}};
    MainWindow window(host);
    auto* outline = new OutlineEditor(host);
    window.add_editor(outline);

    auto* tree = outline->findChild<QTreeWidget*>(QStringLiteral("outline.tree"));
    REQUIRE(tree != nullptr);
    // campus (with n3 inside), n1, n2, l1
    CHECK(tree->topLevelItemCount() == 4);
    QTreeWidgetItem* campus = tree->topLevelItem(0);
    REQUIRE(campus->text(0) == "campus");
    REQUIRE(campus->childCount() == 1);
    CHECK(campus->child(0)->text(0) == "n3");

    REQUIRE(outline->select(node_sel("n1")));
    CHECK(window.inspector()->target() == node_sel("n1"));
    // An edit elsewhere rebuilds the view and leaves the selection where the user put it.
    REQUIRE(host.submit(std::make_unique<ui::AddNode>("n9", "station", 0.0, 0.0)) ==
            ui::EditError::Ok);
    CHECK(outline->selection() == node_sel("n1"));
    CHECK(window.inspector()->target() == node_sel("n1"));
    CHECK(tree->topLevelItemCount() == 5);

    // Deleting the selected object drops the selection, and the inspector with it.
    REQUIRE(outline->select(node_sel("n9")));
    outline->delete_action()->trigger();
    CHECK(outline->selection().empty());
    CHECK(window.inspector()->target().empty());
}

TEST_CASE("a validator path resolves to the object it is about, or to nothing", "[ui][frame]") {
    model::Model m = net();
    model::Subnet s;
    s.name = "campus";
    m.subnets.push_back(s);

    using netlab::ui::frame::object_at_path;
    CHECK(object_at_path(m, "nodes[0].x") == node_sel("n1"));
    CHECK(object_at_path(m, "nodes[2]") == node_sel("n3"));
    CHECK(object_at_path(m, "links[0].attrs[1].value").kind == Selection::Kind::Link);
    CHECK(object_at_path(m, "links[0].attrs[1].value").object == "l1");
    CHECK(object_at_path(m, "subnets[0]").kind == Selection::Kind::Subnet);
    CHECK(object_at_path(m, "subnets[0]").object == "campus");

    // Nothing on a canvas: the complaint is about a model's interface, not an object.
    CHECK(object_at_path(m, "node_models[0].modules[1].kind").empty());
    CHECK(object_at_path(m, "scenarios[0].seed").empty());
    CHECK(object_at_path(m, "name").empty());

    // An index the model no longer has - the path is positional and the document has moved on -
    // resolves to nothing rather than to whatever is at that position now.
    CHECK(object_at_path(m, "nodes[3]").empty());
    CHECK(object_at_path(m, "nodes[99999]").empty());

    // Malformed, including the two that an unchecked parse would get wrong: a negative index
    // and one too large for the type.
    CHECK(object_at_path(m, "").empty());
    CHECK(object_at_path(m, "nodes").empty());
    CHECK(object_at_path(m, "nodes[").empty());
    CHECK(object_at_path(m, "nodes[]").empty());
    CHECK(object_at_path(m, "nodes[0").empty());
    CHECK(object_at_path(m, "nodes[x]").empty());
    CHECK(object_at_path(m, "nodes[-1]").empty());
    CHECK(object_at_path(m, "nodes[99999999999999999999999999]").empty());
    CHECK(object_at_path(m, "[0]").empty());
    CHECK(object_at_path(m, "nodes[1x]").empty());
}
