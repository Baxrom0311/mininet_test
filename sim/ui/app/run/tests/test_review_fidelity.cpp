// The adversarial review of this directory: does what the user SEES match what the document
// HOLDS, and does what the dialog SUBMITS mean what the user actually did?
//
// Every case here failed before the change that sits beside it, and each one is driven the way
// the rest of this directory is - by posting real Qt events, never by calling a slot. The three
// families they cover:
//
//   * a key press that means one thing to the user and another to the dialog;
//   * a widget left showing a value the document does not hold, after an edit that was refused,
//     after an edit that was not made because it would have changed nothing, and after a
//     duration that rounds away to nothing;
//   * a path on screen that names a scenario, or a document, that is no longer the one the run
//     would use.
#include <catch2/catch_test_macros.hpp>

#include <QAbstractItemModel>
#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTableView>
#include <QTableWidget>
#include <climits>
#include <filesystem>
#include <memory>
#include <string>

#include "netlab/model/io.hpp"
#include "netlab/ui/frame/host.hpp"
#include "netlab/ui/run/results_view.hpp"
#include "netlab/ui/run/run_editor.hpp"
#include "qt_events.hpp"
#include "run_fixture.hpp"

using namespace netlab;
using netlab::ui::run::RunDialog;
using netlab::ui::run::RunEditor;
using netlab::ui::run::test::click;
using netlab::ui::run::test::pump;
using netlab::ui::run::test::TempDir;
using netlab::ui::run::test::type_into;

namespace {

// The same shape as test_run_dialog.cpp's harness - host first, editor second, the frame's
// notification stood in for by one line - with the model left open to a test that wants to make
// it hostile before the document is built.
class Harness {
public:
    explicit Harness(model::Model m) : dir_("review"), host_(ui::Document(std::move(m))) {
        model_path_ = dir_.file("m.nlm");
        netlab::ui::run::DocumentFile file;
        file.path = [this] { return host_.document().path(); };
        file.modified = [this] { return host_.document().modified(); };
        file.save = [this] {
            ++saves_;
            const auto saved =
                host_.document().path().empty() ? host_.save_as(model_path_) : host_.save();
            return saved.has_value();
        };
        editor_ = std::make_unique<RunEditor>(host_, file);
        host_.set_observer([this](ui::frame::ChangeScope scope) { editor_->document_changed(scope); });
        editor_->resize(1000, 700);
        editor_->show();
        editor_->dialog()->resize(900, 900);
        editor_->dialog()->show();
        pump();
    }
    Harness() : Harness(netlab::ui::run::test::runnable_model()) {}

    ui::frame::FrameHost& host() { return host_; }
    RunEditor& editor() { return *editor_; }
    RunDialog& dialog() { return *editor_->dialog(); }
    const std::string& model_path() const { return model_path_; }
    int saves() const { return saves_; }

    const model::Scenario* scenario(const std::string& name) const {
        for (const model::Scenario& s : host_.model().scenarios) {
            if (s.name == name) return &s;
        }
        return nullptr;
    }

private:
    TempDir dir_;
    ui::frame::FrameHost host_;
    int saves_ = 0;
    std::string model_path_;
    std::unique_ptr<RunEditor> editor_;
};

}  // namespace

// --- 1. the key press -------------------------------------------------------------------------

// Return in a QLineEdit is IGNORED by the line edit (it has emitted `editingFinished` by then)
// and Qt propagates it to the window, where QDialog clicks the default button. With Run as the
// default button that made Return in the seed field mean "save the document to disk and start a
// simulation", which is not what the user did: they finished typing a number.
TEST_CASE("Return in a field commits the field and starts nothing") {
    Harness h;
    h.dialog().simulator_field()->setText(QString::fromLatin1(netlab::ui::run::test::simulator()));
    pump();
    REQUIRE(h.host().document().path().empty());

    type_into(h.dialog().seed_field(), QStringLiteral("99"));
    pump();

    // The edit the user made did happen...
    REQUIRE(h.scenario("base") != nullptr);
    CHECK(h.scenario("base")->seed == 99u);
    // ...and nothing else did. No save, no child process, and the document is still only in
    // memory, which is where the user left it.
    CHECK(h.saves() == 0);
    CHECK(h.host().document().path().empty());
    CHECK_FALSE(h.editor().controller().busy());
    CHECK(h.editor().controller().state() == ui::RunState::Idle);
}

// The Run button is still a default-ish button for the keyboard: it is reachable and a click
// runs. What it must not be is the dialog's Return key.
TEST_CASE("the Run button still runs when it is clicked") {
    Harness h;
    h.dialog().simulator_field()->setText(QStringLiteral("/nonexistent/netlab"));
    pump();
    click(h.dialog().run_button());
    CHECK(h.saves() == 1);
    CHECK(h.dialog().status().contains(QStringLiteral("could not be started")));
}

// --- 2. the simulator field -------------------------------------------------------------------

// `refresh_run_state` decides the Run button from the simulator field among other things, and
// nothing called it when that field changed. So a dialog that opened with no simulator found -
// the case section 4 of the document describes, with "the field is editable" as the remedy - had
// a Run button that stayed disabled however correct a path was typed into it, and the remedy did
// not work.
TEST_CASE("the Run button follows the simulator field, both ways") {
    Harness h;
    REQUIRE(h.dialog().run_button()->isEnabled());  // a scenario, and a simulator that was found

    type_into(h.dialog().simulator_field(), QString());  // the user empties it
    CHECK_FALSE(h.dialog().run_button()->isEnabled());

    type_into(h.dialog().simulator_field(),
              QString::fromLatin1(netlab::ui::run::test::simulator()));
    CHECK(h.dialog().run_button()->isEnabled());
}

// --- 3. a widget showing what the document does not hold --------------------------------------

// `SimTime::from_seconds` rounds to the nearest picosecond, so 1e-13 s IS zero simulated time,
// and `SetScenarioDuration` refuses zero. The dialog's own rule (ui-run.md 1.1) is that a value
// which is not a value is not an edit: no command, a sentence, and the field put back.
TEST_CASE("a duration below one picosecond is not an edit, and the field goes back") {
    Harness h;
    const SimTime before = h.scenario("base")->duration;
    REQUIRE_FALSE(h.host().document().can_undo());

    type_into(h.dialog().duration_field(), QStringLiteral("1e-13"));
    pump();

    CHECK(h.scenario("base")->duration == before);
    CHECK_FALSE(h.host().document().can_undo());
    CHECK(h.dialog().status().contains(QStringLiteral("picosecond")));
    // The field is what the document holds, not what was typed at it.
    CHECK(h.dialog().duration_field()->text() != QStringLiteral("1e-13"));
    CHECK(SimTime::from_seconds(h.dialog().duration_field()->text().toDouble()) == before);
}

// ui-frame.md 4: "the widget always shows what the document holds". Text that parses to the
// value already there submits nothing - and the widget has to be put back as well, or the dialog
// reads 007 for a document that holds 7.
TEST_CASE("a value that is already there submits nothing and is still put back") {
    Harness h;
    REQUIRE_FALSE(h.host().document().can_undo());
    REQUIRE(h.scenario("base")->seed == 7u);

    type_into(h.dialog().seed_field(), QStringLiteral("007"));
    pump();
    CHECK_FALSE(h.host().document().can_undo());   // no edit, as the document promises
    CHECK(h.dialog().seed_field()->text() == QStringLiteral("7"));

    const SimTime duration = h.scenario("base")->duration;
    type_into(h.dialog().duration_field(), QStringLiteral("0.2000"));
    pump();
    CHECK_FALSE(h.host().document().can_undo());
    CHECK(h.scenario("base")->duration == duration);
    CHECK(h.dialog().duration_field()->text() == QStringLiteral("0.2"));
}

// "An edit that changes nothing is not submitted" (ui-run.md 1.1) held for the seed and the
// duration and not for the statistic table: `SetStatSelection` inserts OR overwrites, so
// recording a row the scenario already holds exactly was an accepted command - a modified
// document and an undo entry that undoes nothing.
TEST_CASE("recording a statistic the scenario already holds exactly is not an edit") {
    Harness h;
    REQUIRE(h.scenario("base")->statistics.size() == 1);
    const model::StatSelection existing = h.scenario("base")->statistics.front();
    REQUIRE_FALSE(h.host().document().can_undo());

    type_into(h.dialog().findChild<QLineEdit*>(QStringLiteral("run.stat_scope")),
              QString::fromStdString(existing.scope));
    type_into(h.dialog().findChild<QLineEdit*>(QStringLiteral("run.stat_name")),
              QString::fromStdString(existing.name));
    click(h.dialog().findChild<QPushButton*>(QStringLiteral("run.add_statistic")));

    CHECK_FALSE(h.host().document().can_undo());
    CHECK_FALSE(h.host().document().modified());
    CHECK(h.scenario("base")->statistics.size() == 1);
    CHECK(h.dialog().status().contains(QStringLiteral("already recorded")));

    // ...and a row that differs by one field is still an edit.
    type_into(h.dialog().findChild<QLineEdit*>(QStringLiteral("run.stat_scope")),
              QStringLiteral("n0"));
    type_into(h.dialog().findChild<QLineEdit*>(QStringLiteral("run.stat_name")),
              QString::fromStdString(existing.name));
    click(h.dialog().findChild<QPushButton*>(QStringLiteral("run.add_statistic")));
    CHECK(h.scenario("base")->statistics.size() == 2);
    CHECK(h.host().document().can_undo());
}

// A refused command sends NO notification (ui-frame.md 2), so a view that changed itself before
// submitting - and a check box in a table changes itself as the user clicks it - is left showing
// an edit the document refused. The document a `.nlm` from another tool can hold is where that
// bites: a statistic selection whose name is empty is one `model::validate` reports and every
// command that takes a name refuses.
TEST_CASE("a refused edit puts the dialog back from the model") {
    model::Model m = netlab::ui::run::test::runnable_model();
    REQUIRE(m.scenarios.size() == 1);
    model::StatSelection broken;
    broken.scope = "n1";
    broken.name = "";  // what no command will accept, and what a file can carry
    broken.enabled = true;
    m.scenarios[0].statistics.push_back(broken);
    Harness h(std::move(m));

    // The document says so itself, which is the frame's job and not this dialog's.
    CHECK_FALSE(h.host().validity().valid);

    QTableWidget* table = h.dialog().statistics_table();
    REQUIRE(table->rowCount() == 2);
    QTableWidgetItem* on = table->item(1, 0);
    REQUIRE(on != nullptr);
    REQUIRE(on->checkState() == Qt::Checked);

    // The user unticks it. Clicking a check box sets the item's state and then tells us, so by
    // the time the command is refused the box is already showing the edit.
    on->setCheckState(Qt::Unchecked);
    pump();

    CHECK(h.scenario("base")->statistics.back().enabled);  // the document refused it
    CHECK(h.dialog().status().contains(QStringLiteral("refused")));
    // ...and the dialog is not left claiming otherwise.
    QTableWidgetItem* after = h.dialog().statistics_table()->item(1, 0);
    REQUIRE(after != nullptr);
    CHECK(after->checkState() == Qt::Checked);

    // The same through the row's MODE combo, which is the harder half: putting the dialog back
    // replaces that combo while it is still emitting the signal that got us here. (The combo is
    // destroyed by `QTableWidget::setCellWidget` from inside its own `currentIndexChanged`;
    // under ASan and UBSan this section is the assertion that Qt defers that destruction. The
    // accepted path does the same thing and is covered by test_run_dialog.cpp.)
    auto* mode = qobject_cast<QComboBox*>(h.dialog().statistics_table()->cellWidget(1, 3));
    REQUIRE(mode != nullptr);
    REQUIRE(mode->currentIndex() == static_cast<int>(model::StatMode::Normal));
    mode->setCurrentIndex(static_cast<int>(model::StatMode::Bucketed));
    pump();
    CHECK(h.scenario("base")->statistics.back().mode == model::StatMode::Normal);
    CHECK(h.dialog().status().contains(QStringLiteral("refused")));
    auto* mode_after = qobject_cast<QComboBox*>(h.dialog().statistics_table()->cellWidget(1, 3));
    REQUIRE(mode_after != nullptr);
    CHECK(mode_after->currentIndex() == static_cast<int>(model::StatMode::Normal));
}

// A results file is not always one this build wrote: a chunk's instant is an int64 on disk, and
// a damaged one can put the two ends of a series further apart than a picosecond count can
// measure. Both the reduction's window length and the plot's own span are int64 subtractions,
// and both were signed overflow on that file - undefined behaviour, which UBSan reported here
// before the clamp and the guard beside it (series.hpp, series_plot.cpp). The viewer promises to
// show a damaged run, so it has to show this one too.
TEST_CASE("a series whose instants span more than a picosecond count is shown, not undefined") {
    const TempDir dir("extreme_instants");
    netlab::ui::run::test::write_series_run(dir.path() / "run", "o", "s",
                                            {{INT64_MIN + 1, 1.0}, {0, 2.0}, {INT64_MAX, 3.0}});
    netlab::ui::run::ResultsView view;
    view.resize(800, 600);
    view.show();
    pump();
    REQUIRE(view.open(QString::fromStdString((dir.path() / "run").string())));

    // It opens, and the three rows the file holds are the three rows the table has.
    CHECK(view.show_first_series());
    CHECK(view.series().samples.size() == 3);
    CHECK(view.table()->model()->rowCount() == 3);

    // Not reduced, and SAID rather than answered with a zero: no window covers the series.
    CHECK_FALSE(view.summary().counted);
    CHECK_FALSE(view.summary().known);
    CHECK(view.findChild<QLabel*>(QStringLiteral("results.count"))
              ->text()
              .contains(QStringLiteral("damaged")));
    CHECK(view.findChild<QLabel*>(QStringLiteral("results.mean"))
              ->text()
              .contains(QStringLiteral("damaged")));

    // And it paints. (Under UBSan this line is the assertion: the overflow was inside
    // `SeriesPlot::rebuild`, which a repaint runs.)
    view.plot()->repaint();
    pump();
    CHECK(view.plot()->description().contains(QStringLiteral("value 1 .. 3")));
}

// --- 4. the results directory -----------------------------------------------------------------

// The suggested results directory carries the SCENARIO's name, and it was only ever filled in
// when the field was empty. So choosing another scenario left a path naming the first one on
// screen and in the command line - and a run would have written scenario B's results into
// scenario A's directory.
TEST_CASE("the results directory follows the scenario the dialog is on") {
    Harness h;
    REQUIRE(h.host().save_as(h.model_path()).has_value());
    pump();
    REQUIRE(h.dialog().out_dir_field()->text().contains(QStringLiteral("/base/")));

    type_into(h.dialog().findChild<QLineEdit*>(QStringLiteral("run.new_scenario_name")),
              QStringLiteral("loaded"));
    click(h.dialog().findChild<QPushButton*>(QStringLiteral("run.new_scenario")));
    REQUIRE(h.scenario("loaded") != nullptr);
    REQUIRE(h.dialog().scenario() == QStringLiteral("loaded"));

    CHECK(h.dialog().out_dir_field()->text().contains(QStringLiteral("/loaded/")));
    CHECK_FALSE(h.dialog().out_dir_field()->text().contains(QStringLiteral("/base/")));
    // And what the user is shown as the command line says the same thing.
    CHECK(h.dialog().findChild<QPlainTextEdit*>(QStringLiteral("run.command"))
              ->toPlainText()
              .contains(QStringLiteral("/loaded/")));
}

// A directory the user typed is theirs, and a rebuild must not take it away.
TEST_CASE("a results directory the user typed is left alone") {
    Harness h;
    REQUIRE(h.host().save_as(h.model_path()).has_value());
    pump();
    type_into(h.dialog().out_dir_field(), QStringLiteral("/tmp/mine"));
    type_into(h.dialog().seed_field(), QStringLiteral("1234"));  // any edit at all rebuilds
    pump();
    CHECK(h.dialog().out_dir_field()->text() == QStringLiteral("/tmp/mine"));
}

// `File > Open` replaces the document, and the run editor closes the results for exactly the
// reason the document gives: the numbers belong to the file that was closed. The dialog's
// results DIRECTORY is the same kind of fact - it is built from the model's own path - and it
// was left naming the directory of the document that is gone.
TEST_CASE("the results directory follows the document when it is replaced") {
    Harness h;
    REQUIRE(h.host().save_as(h.model_path()).has_value());
    pump();
    const QString first = h.dialog().out_dir_field()->text();
    REQUIRE(first.contains(QStringLiteral("m.results")));

    const TempDir other("review_other");
    const std::string second_path = other.file("second.nlm");
    REQUIRE(model::write_file(netlab::ui::run::test::runnable_model(), second_path).has_value());
    auto opened = ui::Document::open(second_path);
    REQUIRE(opened.has_value());
    h.host().reset(std::move(*opened));
    pump();

    const QString now = h.dialog().out_dir_field()->text();
    CHECK(now.contains(QStringLiteral("second.results")));
    CHECK_FALSE(now.contains(QStringLiteral("m.results")));
    CHECK(h.dialog().findChild<QPlainTextEdit*>(QStringLiteral("run.command"))
              ->toPlainText()
              .contains(QStringLiteral("second.results")));
}
