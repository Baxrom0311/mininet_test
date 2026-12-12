// The run dialog and the run editor, driven by clicking and typing, against the real simulator.
//
// Three things are checked here that nothing else can check:
//   * every edit the dialog makes is a COMMAND on the document - so it is undoable, it is
//     validated, and it is saved with the file. The assertions are on `host.document()`.
//   * the document is SAVED before a run, and a run does not start when it is not.
//   * a real `netlab run` child process is started, watched from the timer, cancelled, and its
//     results opened in the viewer - which is the whole loop this library exists for.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QAction>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QTableWidget>
#include <QMenuBar>
#include <QTreeWidget>
#include <filesystem>
#include <optional>
#include <memory>
#include <string>
#include <vector>

#include "netlab/model/io.hpp"
#include "netlab/ui/frame/host.hpp"
#include "netlab/ui/frame/main_window.hpp"
#include "netlab/ui/run/run_editor.hpp"
#include "qt_events.hpp"
#include "run_fixture.hpp"

using namespace netlab;
using netlab::ui::run::RunDialog;
using netlab::ui::run::RunEditor;
using netlab::ui::run::test::click;
using netlab::ui::run::test::pump;
using netlab::ui::run::test::pump_until;
using netlab::ui::run::test::TempDir;
using netlab::ui::run::test::type_into;

namespace {

// The host, the document's file and the editor, in an order that cannot go wrong: the host is
// constructed before the editor and destroyed after it, which is the rule host.hpp states.
class Harness {
public:
    explicit Harness(bool with_scenario = true, bool saveable = true, double duration_s = 0.2)
        : dir_("dialog"), host_(ui::Document(netlab::ui::run::test::runnable_model(with_scenario, duration_s))),
          saveable_(saveable) {
        model_path_ = dir_.file("m.nlm");
        netlab::ui::run::DocumentFile file;
        file.path = [this] { return host_.document().path(); };
        file.modified = [this] { return host_.document().modified(); };
        file.save = [this] {
            if (!saveable_) return false;
            ++saves_;
            // What the frame's own `File > Save` does: Save As when there is no path yet, Save
            // otherwise, both through the document so that the modified flag moves with it.
            const auto saved = host_.document().path().empty() ? host_.save_as(model_path_) : host_.save();
            return saved.has_value();
        };
        file.cannot_save_reason = saveable ? std::string() : std::string("this test refuses to save");
        editor_ = std::make_unique<RunEditor>(host_, file);
        // The frame is what tells an editor the document moved; these tests stand in for it, in
        // exactly one line, which is also the line that would be missing if an editor tried to
        // rebuild itself from inside its own handler.
        host_.set_observer([this](ui::frame::ChangeScope scope) { editor_->document_changed(scope); });
        editor_->resize(1000, 700);
        editor_->show();
        editor_->dialog()->resize(900, 900);
        editor_->dialog()->show();
        pump();
    }

    ui::frame::FrameHost& host() { return host_; }
    RunEditor& editor() { return *editor_; }
    RunDialog& dialog() { return *editor_->dialog(); }
    const std::string& model_path() const { return model_path_; }
    const TempDir& dir() const { return dir_; }
    int saves() const { return saves_; }

    const model::Scenario* scenario(const std::string& name) const {
        for (const model::Scenario& s : host_.model().scenarios) {
            if (s.name == name) return &s;
        }
        return nullptr;
    }

    template <class T>
    T* find(const char* name) {
        T* w = editor_->dialog()->findChild<T*>(QString::fromLatin1(name));
        REQUIRE(w != nullptr);
        return w;
    }

private:
    TempDir dir_;
    ui::frame::FrameHost host_;
    bool saveable_ = true;
    int saves_ = 0;
    std::string model_path_;
    std::unique_ptr<RunEditor> editor_;
};

}  // namespace

TEST_CASE("a document with no scenario says so, and one can be made from the dialog") {
    Harness h(false);
    CHECK(h.host().model().scenarios.empty());
    // The Run button is not offered, because there is nothing to run: a scenario carries the
    // duration, and `netlab run` has nowhere else to get one.
    CHECK_FALSE(h.dialog().run_button()->isEnabled());
    CHECK(h.find<QLabel>("run.description")->text().contains(QStringLiteral("no scenario")));

    type_into(h.find<QLineEdit>("run.new_scenario_name"), QStringLiteral("first"));
    click(h.find<QPushButton>("run.new_scenario"));

    REQUIRE(h.host().model().scenarios.size() == 1);
    const model::Scenario* s = h.scenario("first");
    REQUIRE(s != nullptr);
    CHECK(s->seed == 1);
    CHECK(s->duration == SimTime::from_seconds(1.0));
    // It went on the undo stack like every other edit, and the document knows it is unsaved.
    CHECK(h.host().document().can_undo());
    CHECK(h.host().document().undo_text() == "add the scenario first");
    CHECK(h.host().document().modified());
    // The dialog followed the document rather than its own idea of what it just did.
    CHECK(h.dialog().scenario() == QStringLiteral("first"));
    CHECK(h.dialog().run_button()->isEnabled());

    SECTION("a second one with the same name is refused and says why") {
        type_into(h.find<QLineEdit>("run.new_scenario_name"), QStringLiteral("first"));
        click(h.find<QPushButton>("run.new_scenario"));
        CHECK(h.host().model().scenarios.size() == 1);
        CHECK(h.dialog().status().contains(QStringLiteral("refused")));
        CHECK(h.dialog().scenario() == QStringLiteral("first"));
    }
    SECTION("and it can be deleted again") {
        click(h.find<QPushButton>("run.delete_scenario"));
        CHECK(h.host().model().scenarios.empty());
        CHECK_FALSE(h.dialog().run_button()->isEnabled());
    }
}

TEST_CASE("the seed and the duration are edited through the scenario's own commands") {
    Harness h;
    REQUIRE(h.scenario("base") != nullptr);
    CHECK(h.scenario("base")->seed == 7);

    type_into(h.dialog().seed_field(), QStringLiteral("991"));
    CHECK(h.scenario("base")->seed == 991);
    CHECK(h.host().document().undo_text() == "set the seed of base to 991");

    type_into(h.dialog().duration_field(), QStringLiteral("0.5"));
    CHECK(h.scenario("base")->duration == SimTime::from_seconds(0.5));

    SECTION("undo takes both back, and the dialog follows") {
        REQUIRE(h.host().undo());
        CHECK(h.scenario("base")->duration == SimTime::from_seconds(0.2));
        REQUIRE(h.host().undo());
        CHECK(h.scenario("base")->seed == 7);
        CHECK(h.dialog().seed_field()->text() == QStringLiteral("7"));
    }
    SECTION("text that is not a seed is not an edit") {
        const model::Model before = h.host().model();
        type_into(h.dialog().seed_field(), QStringLiteral("twelve"));
        CHECK(h.host().model() == before);
        CHECK(h.dialog().status().contains(QStringLiteral("is not a seed")));
        // And the field is put back to what the document holds, rather than left lying.
        CHECK(h.dialog().seed_field()->text() == QStringLiteral("991"));
    }
    SECTION("a duration of zero is not an edit either") {
        const model::Model before = h.host().model();
        type_into(h.dialog().duration_field(), QStringLiteral("0"));
        CHECK(h.host().model() == before);
        CHECK(h.dialog().status().contains(QStringLiteral("not a duration")));
    }
    SECTION("re-typing the value that is already there submits nothing") {
        const std::size_t depth = h.host().model().scenarios.size();
        const bool could_undo = h.host().document().can_undo();
        const QString text = h.dialog().seed_field()->text();
        type_into(h.dialog().seed_field(), text);
        CHECK(h.host().document().undo_text() == "set the duration of base");  // still the last edit
        CHECK(could_undo);
        CHECK(h.host().model().scenarios.size() == depth);
    }
}

TEST_CASE("the statistic selections are edited through SetStatSelection and DeleteStatSelection") {
    Harness h;
    REQUIRE(h.scenario("base")->statistics.size() == 1);
    QTableWidget* table = h.dialog().statistics_table();
    REQUIRE(table->rowCount() == 1);
    CHECK(table->item(0, 1)->text() == QStringLiteral("n1"));

    SECTION("a new one is added by typing it") {
        type_into(h.find<QLineEdit>("run.stat_scope"), QStringLiteral("n0"));
        type_into(h.find<QLineEdit>("run.stat_name"), QStringLiteral("Traffic Source.Traffic Sent (packets/sec)"));
        click(h.find<QPushButton>("run.add_statistic"));
        REQUIRE(h.scenario("base")->statistics.size() == 2);
        CHECK(h.scenario("base")->statistics.back().scope == "n0");
        CHECK(h.scenario("base")->statistics.back().enabled);
        CHECK(h.dialog().statistics_table()->rowCount() == 2);
    }
    SECTION("the mode comes from the row's own combo") {
        auto* mode = qobject_cast<QComboBox*>(table->cellWidget(0, 3));
        REQUIRE(mode != nullptr);
        CHECK(mode->currentText() == QStringLiteral("normal"));
        mode->setCurrentIndex(static_cast<int>(model::StatMode::Bucketed));
        pump();
        CHECK(h.scenario("base")->statistics.front().mode == model::StatMode::Bucketed);
        CHECK(h.host().document().undo_text() == "record " + std::string(netlab::ui::run::test::kSinkThroughput) + " on n1");
    }
    SECTION("the check box in the first column turns the row off") {
        // Set through the item, which is what a click on the indicator does to it; the button
        // paths above are clicked for real.
        table->item(0, 0)->setCheckState(Qt::Unchecked);
        pump();
        CHECK_FALSE(h.scenario("base")->statistics.front().enabled);
        REQUIRE(h.host().undo());
        CHECK(h.scenario("base")->statistics.front().enabled);
    }
    SECTION("a row is removed outright, which disabling it does not do") {
        table->selectRow(0);
        pump();
        click(h.find<QPushButton>("run.remove_statistic"));
        CHECK(h.scenario("base")->statistics.empty());
        REQUIRE(h.host().undo());
        REQUIRE(h.scenario("base")->statistics.size() == 1);
        CHECK(h.scenario("base")->statistics.front().scope == "n1");
    }
    SECTION("with no row picked it says so instead of guessing") {
        h.dialog().statistics_table()->clearSelection();
        h.dialog().statistics_table()->setCurrentCell(-1, -1);
        click(h.find<QPushButton>("run.remove_statistic"));
        CHECK(h.dialog().status().contains(QStringLiteral("pick a statistic row")));
        CHECK(h.scenario("base")->statistics.size() == 1);
    }
}

TEST_CASE("an override is typed against the attribute's declared kind") {
    Harness h;
    auto* target = h.find<QComboBox>("run.override_target");
    auto* attr = h.find<QComboBox>("run.override_attr");
    REQUIRE(target->count() == 3);  // two nodes and one link

    SECTION("an integer attribute of a node") {
        REQUIRE(target->findData(QStringLiteral("n:n0")) >= 0);
        target->setCurrentIndex(target->findData(QStringLiteral("n:n0")));
        pump();
        REQUIRE(attr->findData(QStringLiteral("priority")) >= 0);
        attr->setCurrentIndex(attr->findData(QStringLiteral("priority")));
        type_into(h.find<QLineEdit>("run.override_value"), QStringLiteral("5"));
        click(h.find<QPushButton>("run.add_override"));

        REQUIRE(h.scenario("base")->overrides.size() == 1);
        const model::Override& o = h.scenario("base")->overrides.front();
        CHECK(o.target_kind == model::TargetKind::Node);
        CHECK(o.target == "n0");
        CHECK(o.attr == "priority");
        CHECK(o.value.kind == model::ValueKind::Int);
        CHECK(o.value.i == 5);
        // The document is still one the simulator would read, which is the point of typing the
        // value against the attribute's kind rather than storing a string.
        CHECK(model::validate(h.host().model()).has_value());
        CHECK(h.dialog().overrides_table()->rowCount() == 1);

        SECTION("and it is removed again") {
            h.dialog().overrides_table()->selectRow(0);
            pump();
            click(h.find<QPushButton>("run.remove_override"));
            CHECK(h.scenario("base")->overrides.empty());
        }
        SECTION("a second override of the same pair is refused: the format cannot carry two") {
            type_into(h.find<QLineEdit>("run.override_value"), QStringLiteral("6"));
            click(h.find<QPushButton>("run.add_override"));
            CHECK(h.scenario("base")->overrides.size() == 1);
            CHECK(h.dialog().status().contains(QStringLiteral("refused")));
        }
    }
    SECTION("text that is not a number of that kind is not an edit, and says what it wanted") {
        target->setCurrentIndex(target->findData(QStringLiteral("n:n0")));
        pump();
        attr->setCurrentIndex(attr->findData(QStringLiteral("priority")));
        type_into(h.find<QLineEdit>("run.override_value"), QStringLiteral("quite high"));
        click(h.find<QPushButton>("run.add_override"));
        CHECK(h.scenario("base")->overrides.empty());
        CHECK(h.dialog().status().contains(QStringLiteral("not a whole number")));
    }
    SECTION("a derived attribute and an unpromoted one are not offered at all") {
        target->setCurrentIndex(target->findData(QStringLiteral("l:l0")));
        pump();
        // `model::validate` refuses an override of either, so offering one would be offering an
        // edit that makes the document unsaveable.
        CHECK(attr->findData(QStringLiteral("simplex")) >= 0);
        CHECK(attr->findData(QStringLiteral("utilisation")) == -1);
        CHECK(attr->findData(QStringLiteral("internal")) == -1);
    }
    SECTION("a boolean takes true or false and nothing else") {
        target->setCurrentIndex(target->findData(QStringLiteral("l:l0")));
        pump();
        attr->setCurrentIndex(attr->findData(QStringLiteral("simplex")));
        type_into(h.find<QLineEdit>("run.override_value"), QStringLiteral("yes please"));
        click(h.find<QPushButton>("run.add_override"));
        CHECK(h.scenario("base")->overrides.empty());
        CHECK(h.dialog().status().contains(QStringLiteral("not true or false")));
        type_into(h.find<QLineEdit>("run.override_value"), QStringLiteral("false"));
        click(h.find<QPushButton>("run.add_override"));
        REQUIRE(h.scenario("base")->overrides.size() == 1);
        CHECK(h.scenario("base")->overrides.front().value.b == false);
    }
}

TEST_CASE("the command line the dialog shows is the one that will be run") {
    Harness h;
    h.dialog().simulator_field()->setText(QStringLiteral("/bin/netlab"));
    h.dialog().out_dir_field()->setText(QStringLiteral("/tmp/out"));
    pump();
    const QString shown = h.find<QPlainTextEdit>("run.command")->toPlainText();
    CHECK(shown.contains(QStringLiteral("/bin/netlab run")));
    CHECK(shown.contains(QStringLiteral("--scenario base")));
    CHECK(shown.contains(QStringLiteral("--seed 7")));
    // Picoseconds, so that nothing is rounded between what the dialog shows and what the run
    // does: 0.2 s is 200000000000 ps.
    CHECK(shown.contains(QStringLiteral("--duration 200000000000ps")));
    CHECK(shown.contains(QStringLiteral("--out /tmp/out")));
    CHECK(shown.contains(QStringLiteral("--progress")));
    // And NOT --stats: the statistic selections travel in the saved document.
    CHECK_FALSE(shown.contains(QStringLiteral("--stats")));

    const ui::RunRequest r = h.dialog().request();
    CHECK(r.scenario == "base");
    CHECK(r.seed.value_or(0) == 7);
    CHECK(r.duration.value_or(SimTime{}) == SimTime::from_seconds(0.2));
    CHECK(r.stats.empty());
}

TEST_CASE("a run does not start while the document is not on disk") {
    Harness h(true, /*saveable=*/false);
    h.dialog().simulator_field()->setText(QString::fromLatin1(netlab::ui::run::test::simulator()));
    pump();
    REQUIRE(h.host().document().path().empty());

    click(h.dialog().run_button());
    CHECK_FALSE(h.editor().controller().busy());
    CHECK(h.editor().controller().state() == ui::RunState::Idle);
    CHECK(h.dialog().status().contains(QStringLiteral("has to be saved")));
    CHECK(h.dialog().status().contains(QStringLiteral("this test refuses to save")));
}

TEST_CASE("a real run: saved first, watched from the timer, and its results opened") {
    Harness h;
    h.dialog().simulator_field()->setText(QString::fromLatin1(netlab::ui::run::test::simulator()));
    const QString out = QString::fromStdString(h.dir().file("results"));
    h.dialog().out_dir_field()->setText(out);
    pump();
    REQUIRE(h.host().document().path().empty());

    click(h.dialog().run_button());

    // The document was saved on the way, by the frame's own save path, and the file the run
    // reads is the file the document is now equal to.
    CHECK(h.saves() == 1);
    CHECK(h.host().document().path() == h.model_path());
    CHECK_FALSE(h.host().document().modified());
    CHECK(std::filesystem::exists(h.model_path()));
    REQUIRE(h.editor().controller().busy());

    // Driven by the dialog's own timer: nothing here polls the child.
    REQUIRE(pump_until([&h] { return !h.editor().controller().busy(); }, 180'000));
    CHECK(h.editor().controller().state() == ui::RunState::Finished);
    CHECK(h.editor().controller().process().exit_code() == 0);
    // The progress arrived and the bar got to the end.
    CHECK(h.editor().controller().process().progress().known);
    CHECK(h.dialog().progress_bar()->value() == 100);
    CHECK(h.dialog().transcript()->toPlainText().contains(QStringLiteral("events=")));

    // And the editor opened what the run wrote, with the statistic the scenario asked for.
    CHECK(h.editor().results()->run_dir() == out);
    const QStringList names = h.editor().results()->statistic_names();
    CHECK(names.contains(QStringLiteral("n1.proc / %1").arg(QString::fromLatin1(netlab::ui::run::test::kSinkThroughput))));
    // `show_first_series` loaded one, and its numbers are there.
    const auto& series = h.editor().results()->series();
    CHECK(series.total > 0);
    // One row more than samples: an object-attached statistic opens its series with a row at the
    // run's start carrying no value, which is not a sample (netlab/results/series_bounds.hpp). The
    // table shows every row; the five numbers are over the samples.
    CHECK(h.editor().results()->summary().count + 1 == series.samples.size());
    CHECK(h.editor().results()->plot()->no_value() == 1);
    CHECK(h.editor().results()->summary().known);

    SECTION("and the next run is suggested a different directory, so this one survives") {
        CHECK(h.dialog().out_dir_field()->text() != out);
    }
}

TEST_CASE("a run that is cancelled reports Cancelled, whatever the child's exit status") {
    // Long enough that it cannot finish before the cancel: the point of the test is the path
    // through SIGTERM, not the simulation.
    Harness h(true, true, 600.0);
    h.dialog().simulator_field()->setText(QString::fromLatin1(netlab::ui::run::test::simulator()));
    h.dialog().out_dir_field()->setText(QString::fromStdString(h.dir().file("cancelled")));
    pump();

    click(h.dialog().run_button());
    REQUIRE(h.editor().controller().busy());
    // Wait for the child to be really running (it has said something) before stopping it.
    REQUIRE(pump_until([&h] { return !h.editor().controller().process().output().empty(); }, 60'000));

    click(h.dialog().cancel_button());
    REQUIRE(pump_until([&h] { return !h.editor().controller().busy(); }, 60'000));
    CHECK(h.editor().controller().state() == ui::RunState::Cancelled);
    CHECK(h.dialog().status().contains(QStringLiteral("cancelled")));
    // The Run button is offered again and Cancel is not.
    CHECK(h.dialog().run_button()->isEnabled());
    CHECK_FALSE(h.dialog().cancel_button()->isEnabled());
}

TEST_CASE("closing the dialog closes a window, not the simulation") {
    Harness h(true, true, 600.0);
    h.dialog().simulator_field()->setText(QString::fromLatin1(netlab::ui::run::test::simulator()));
    h.dialog().out_dir_field()->setText(QString::fromStdString(h.dir().file("kept")));
    pump();
    click(h.dialog().run_button());
    REQUIRE(h.editor().controller().busy());

    click(h.find<QPushButton>("run.close"));
    pump();
    CHECK_FALSE(h.dialog().isVisible());
    // The run is owned by the EDITOR, so it is still going, and the dialog shows it again when
    // it is reopened.
    CHECK(h.editor().controller().busy());
    h.editor().dialog()->show();
    pump();
    CHECK(h.editor().controller().busy());
    CHECK(h.dialog().cancel_button()->isEnabled());

    // Tidy up: the destructor would kill it anyway, which is the documented behaviour.
    h.editor().controller().cancel(0);
    CHECK(pump_until([&h] { return !h.editor().controller().busy(); }, 60'000));
}

TEST_CASE("a run whose simulator is not there says so and starts nothing") {
    Harness h;
    h.dialog().simulator_field()->setText(QStringLiteral("/nonexistent/netlab"));
    pump();
    click(h.dialog().run_button());
    CHECK(h.editor().controller().state() == ui::RunState::Idle);
    CHECK(h.dialog().status().contains(QStringLiteral("could not be started")));
    CHECK(h.dialog().status().contains(QStringLiteral("No such file")));
    // It did save the document first, which is the right order: the save is part of starting a
    // run, and a failed start does not undo it.
    CHECK(h.saves() == 1);
}

TEST_CASE("the editor drops a run's results when the document is replaced") {
    const TempDir dir("reload");
    netlab::ui::run::test::write_series_run(dir.path() / "run", "n1.proc", "throughput", {{0, 1.0}});
    Harness h;
    REQUIRE(h.editor().results()->open(QString::fromStdString((dir.path() / "run").string())));
    REQUIRE_FALSE(h.editor().results()->statistic_names().isEmpty());

    // What `File > Open` does to every editor.
    h.host().reset(ui::Document(netlab::ui::run::test::runnable_model()));
    pump();
    // The numbers on screen belonged to the document that was just closed.
    CHECK(h.editor().results()->statistic_names().isEmpty());
    CHECK(h.editor().results()->run_dir().isEmpty());
    // And the dialog is on the new document's scenario.
    CHECK(h.dialog().scenario() == QStringLiteral("base"));
}

TEST_CASE("the run editor plugs into the real window, as a tab with its own menu") {
    const TempDir dir("window");
    // The host is constructed before the window and outlives it, which is the order host.hpp
    // states and the order `main()` uses.
    // Braces, not parentheses: written with parentheses this is the most vexing parse, and
    // Clang 21 reads it as a function declaration and refuses the whole test case
    // (-Wvexing-parse, which is an error here). GCC 15 accepted the same line as a variable,
    // which is why this needed the second compiler to find at all.
    ui::frame::FrameHost host{ui::Document(netlab::ui::run::test::runnable_model())};
    {
        ui::frame::MainWindow window(host);
        netlab::ui::run::DocumentFile file;
        file.path = [&host] { return host.document().path(); };
        file.modified = [&host] { return host.document().modified(); };
        file.save = [&window] { return window.do_save(); };
        auto* editor = new RunEditor(host, file);
        window.add_editor(editor);
        window.resize(1100, 740);
        window.show();
        pump();

        REQUIRE(window.editor_count() == 1);
        CHECK(window.editor_at(0) == editor);
        CHECK(editor->tab_title() == QStringLiteral("Run"));
        // The two actions this editor contributes, found the way a keyboard-shortcut editor or a
        // test finds any action in this application: by objectName.
        CHECK(editor->menu_actions().size() == 2);
        CHECK(window.findChild<QAction*>(QStringLiteral("run.show_dialog")) != nullptr);
        CHECK(window.findChild<QAction*>(QStringLiteral("run.open_results")) != nullptr);
        // Its menu is in the menu bar while its tab is current, which it is - it is the only one.
        bool has_run_menu = false;
        const QList<QAction*> menus = window.menuBar()->actions();
        for (const QAction* a : menus) {
            if (a->text() == QStringLiteral("Run")) has_run_menu = true;
        }
        CHECK(has_run_menu);

        SECTION("the window's own File > Save is what the dialog saves through") {
            const QString path = QString::fromStdString(dir.file("saved.nlm"));
            window.set_save_chooser([&path](const QString&) { return std::optional<QString>(path); });
            // Nothing of the frame is reimplemented here: the dialog asks, the window saves.
            editor->dialog()->show();
            pump();
            editor->dialog()->simulator_field()->setText(QStringLiteral("/nonexistent/netlab"));
            pump();
            click(editor->dialog()->run_button());
            // The run could not start (there is no such simulator), but the document went to
            // disk through the window's chooser first, which is the order that matters.
            CHECK(host.document().path() == path.toStdString());
            CHECK(std::filesystem::exists(path.toStdString()));
            CHECK(editor->dialog()->status().contains(QStringLiteral("could not be started")));
        }

        SECTION("File > Open drops the results of the document that was closed") {
            REQUIRE(model::write_file(netlab::ui::run::test::runnable_model(), dir.file("other.nlm")).has_value());
            netlab::ui::run::test::write_series_run(dir.path() / "run", "n1.proc", "throughput", {{0, 1.0}});
            REQUIRE(editor->results()->open(QString::fromStdString((dir.path() / "run").string())));
            REQUIRE_FALSE(editor->results()->statistic_names().isEmpty());

            window.set_open_chooser([&dir](const QString&) {
                return std::optional<QString>(QString::fromStdString(dir.file("other.nlm")));
            });
            QAction* open = window.action(ui::frame::MainWindow::Action::Open);
            REQUIRE(open != nullptr);
            open->trigger();  // the action a user picks from the File menu
            pump();
            CHECK(editor->results()->statistic_names().isEmpty());
            CHECK(editor->dialog()->scenario() == QStringLiteral("base"));
        }
    }
    // The window and the editor are gone; the host is still here, which is the whole point of
    // constructing it first.
    CHECK(host.model().name == "ui_run_case");
}
