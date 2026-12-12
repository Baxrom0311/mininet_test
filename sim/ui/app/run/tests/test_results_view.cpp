// The results viewer, driven by clicking its rows.
//
// Everything here goes through the widgets: the statistic is chosen by posting a mouse click at
// the row's own rectangle, and what is then asserted is what the labels and the table SAY -
// because a viewer whose numbers are right in a member variable and wrong in the label it shows
// is a viewer that is wrong.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QLabel>
#include <QTableView>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <cmath>
#include <filesystem>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include "netlab/ui/run/results_view.hpp"
#include "qt_events.hpp"
#include "run_fixture.hpp"

using namespace netlab;
using netlab::ui::run::ResultsView;
using netlab::ui::run::test::click_at;
using netlab::ui::run::test::pump;
using netlab::ui::run::test::TempDir;
using netlab::ui::run::test::write_series_run;

namespace {

// A visible view, which is what makes a posted click land on a row: an unshown widget has no
// laid-out geometry to click at.
struct Shown {
    ResultsView view;
    Shown() {
        view.resize(1000, 700);
        view.show();
        pump();
    }
};

QString label_text(const ResultsView& view, const char* name) {
    const QLabel* label = view.findChild<QLabel*>(QString::fromLatin1(name));
    REQUIRE(label != nullptr);
    return label->text();
}

// Clicks the row whose first column says `text`, the way a user picks a statistic.
void click_row(ResultsView& view, const QString& text) {
    QTreeWidget* list = view.statistic_list();
    REQUIRE(list != nullptr);
    for (int i = 0; i < list->topLevelItemCount(); ++i) {
        QTreeWidgetItem* item = list->topLevelItem(i);
        if (item->text(0) != text) continue;
        const QRect rect = list->visualItemRect(item);
        REQUIRE(rect.isValid());
        click_at(list->viewport(), rect.center());
        return;
    }
    FAIL("no row named " + text.toStdString());
}

}  // namespace

TEST_CASE("a run directory is listed, and one series of it is shown") {
    const TempDir dir("view");
    write_series_run(dir.path() / "run", "n1.proc", "throughput",
                     {{0, 2.0}, {1'000'000, -1.5}, {2'000'000, 0.25}, {3'000'000, 4.0}, {4'000'000, 7.25}});
    Shown shown;
    ResultsView& view = shown.view;

    REQUIRE(view.open(QString::fromStdString((dir.path() / "run").string())));
    pump();
    CHECK(view.message().contains(QStringLiteral("1 sample series")));
    // The series and the two scalar records the fixture wrote (a summary and a plain double).
    // Sample series first, then the scalar records in the order the run wrote them - the
    // fixture writes a summary record for the same statistic and then a plain double.
    CHECK(view.statistic_names() == QStringList{QStringLiteral("n1.proc / throughput"),
                                                QStringLiteral("n1.proc / throughput (scalar)"),
                                                QStringLiteral("n1.proc / events (scalar)")});
    // Nothing is shown until something is chosen, and the labels say so rather than showing a
    // zero that could be mistaken for a measurement.
    CHECK(label_text(view, "results.count") == QStringLiteral("—"));
    CHECK(label_text(view, "results.window") == QStringLiteral("no statistic shown"));

    click_row(view, QStringLiteral("throughput"));

    CHECK(view.series().samples.size() == 5);
    CHECK(view.table()->model()->rowCount() == 5);
    CHECK(view.table()->model()->columnCount() == 4);
    // The five numbers, as the labels print them. `format_exact` is the shortest form that reads
    // back as the same double, so these are exact strings and not a rounding.
    CHECK(label_text(view, "results.count") == QStringLiteral("5"));
    CHECK(label_text(view, "results.sum") == QStringLiteral("12"));
    CHECK(label_text(view, "results.mean") == QStringLiteral("2.4"));
    CHECK(label_text(view, "results.min") == QStringLiteral("-1.5"));
    CHECK(label_text(view, "results.max") == QStringLiteral("7.25"));
    // And the window is on screen, because without it the count cannot be reproduced.
    CHECK(label_text(view, "results.window").contains(QStringLiteral("4000001) ps")));
    CHECK(label_text(view, "results.limit").isEmpty());

    SECTION("the table's cells are the samples, with the instant in picoseconds") {
        const QAbstractItemModel* m = view.table()->model();
        CHECK(m->data(m->index(0, 1)).toLongLong() == 0);
        CHECK(m->data(m->index(0, 3)).toString() == QStringLiteral("2"));
        CHECK(m->data(m->index(4, 1)).toLongLong() == 4'000'000);
        CHECK(m->data(m->index(4, 3)).toString() == QStringLiteral("7.25"));
        // One past the end is not a cell, and asking for it is not a crash.
        CHECK_FALSE(m->index(5, 0).isValid());
    }

    SECTION("the plot says what it drew, and reduces nothing") {
        CHECK(view.plot()->description().contains(QStringLiteral("value -1.5 .. 7.25")));
        CHECK(view.plot()->non_finite() == 0);
    }

    SECTION("a scalar row shows the run's own accumulator and says that is what it is") {
        click_row(view, QStringLiteral("events"));
        CHECK(label_text(view, "results.count") == QStringLiteral("1"));
        CHECK(label_text(view, "results.mean") == QStringLiteral("42.5"));
        CHECK(label_text(view, "results.window").contains(QStringLiteral("written by the run")));
        // The sample table belongs to the series that is no longer shown, and it is emptied
        // rather than left behind under a different statistic's name.
        CHECK(view.table()->model()->rowCount() == 0);
    }

    SECTION("closing the run leaves nothing of it on screen") {
        view.close_run();
        CHECK(view.statistic_names().isEmpty());
        CHECK(view.table()->model()->rowCount() == 0);
        CHECK(view.message() == QStringLiteral("No results open."));
        CHECK(label_text(view, "results.count") == QStringLiteral("—"));
    }
}

TEST_CASE("a directory that is not a run directory is refused with a sentence") {
    const TempDir dir("bad");
    Shown shown;
    ResultsView& view = shown.view;
    SECTION("nothing there at all") {
        CHECK_FALSE(view.open(QString::fromStdString(dir.file("nowhere"))));
        CHECK(view.message().contains(QStringLiteral("could not open the results")));
        CHECK(view.statistic_names().isEmpty());
    }
    SECTION("a directory with the wrong things in it") {
        std::filesystem::create_directories(dir.path() / "junk");
        CHECK_FALSE(view.open(QString::fromStdString((dir.path() / "junk").string())));
        CHECK(view.message().contains(QStringLiteral("could not open the results")));
    }
    SECTION("and a run that WAS open is closed rather than left showing its numbers") {
        write_series_run(dir.path() / "run", "n1.proc", "throughput", {{0, 1.0}});
        REQUIRE(view.open(QString::fromStdString((dir.path() / "run").string())));
        REQUIRE(view.statistic_names().size() == 3);
        CHECK_FALSE(view.open(QString::fromStdString(dir.file("nowhere"))));
        CHECK(view.statistic_names().isEmpty());
        CHECK(view.run_dir().isEmpty());
    }
}

TEST_CASE("the row limit is visible in the list and above the table") {
    const TempDir dir("limit_view");
    const std::uint64_t total = netlab::ui::run::kMaxSeriesSamples + 1000;
    std::vector<std::pair<std::int64_t, double>> samples;
    samples.reserve(total);
    for (std::uint64_t i = 0; i < total; ++i) {
        samples.emplace_back(static_cast<std::int64_t>(i) * 1000, 1.0);
    }
    write_series_run(dir.path() / "run", "n1.proc", "throughput", samples);

    Shown shown;
    ResultsView& view = shown.view;
    REQUIRE(view.open(QString::fromStdString((dir.path() / "run").string())));
    // Said in the ROW, before anything is opened: a user choosing what to look at can see which
    // series the limit will cut.
    QTreeWidget* list = view.statistic_list();
    REQUIRE(list->topLevelItemCount() > 0);
    CHECK(list->topLevelItem(0)->text(2).contains(QStringLiteral("first 2000000 shown")));

    click_row(view, QStringLiteral("throughput"));
    CHECK(view.series().truncated);
    CHECK(view.series().total == total);
    CHECK(view.series().samples.size() == netlab::ui::run::kMaxSeriesSamples);
    CHECK(view.table()->model()->rowCount() == static_cast<int>(netlab::ui::run::kMaxSeriesSamples));
    // And said again where the numbers are, because THESE numbers are the prefix's.
    CHECK(view.limit_text().contains(QStringLiteral("reads the first 2000000")));
    CHECK(view.message().contains(QStringLiteral("2000000 of 2001000 samples shown")));
    CHECK(view.summary().count == netlab::ui::run::kMaxSeriesSamples);
}

TEST_CASE("one sample, a flat series, a series of no-value rows and one carrying an infinity all paint and summarise") {
    const TempDir dir("edges");
    Shown shown;
    ResultsView& view = shown.view;

    SECTION("one sample: the window is one picosecond wide and the mean is that sample") {
        write_series_run(dir.path() / "one", "o", "s", {{5000, 2.5}});
        REQUIRE(view.open(QString::fromStdString((dir.path() / "one").string())));
        click_row(view, QStringLiteral("s"));
        CHECK(view.window().start.ps() == 5000);
        CHECK(view.window().end.ps() == 5001);
        CHECK(view.summary().count == 1);
        CHECK(view.summary().mean == Catch::Approx(2.5));
        CHECK(view.plot()->description().contains(QStringLiteral("value 2.5 .. 2.5")));
    }
    SECTION("a flat series is drawn and not divided by a zero range") {
        write_series_run(dir.path() / "flat", "o", "s", {{0, 4.0}, {1000, 4.0}, {2000, 4.0}});
        REQUIRE(view.open(QString::fromStdString((dir.path() / "flat").string())));
        click_row(view, QStringLiteral("s"));
        CHECK(view.summary().min == view.summary().max);
        view.plot()->repaint();  // the paint path itself, with v_hi == v_lo
        CHECK(view.plot()->non_finite() == 0);
    }
    SECTION("every row NaN: nothing is drawn, and none of them is counted as a sample") {
        // A NaN is "the statistic has no value at this instant" - the reference's `Undefined`, and
        // what an object-attached series opens with (netlab/results/series_bounds.hpp). It is not a
        // sample, so `count` is 0 rather than 3 and `sum` is the 0 of an empty window rather than a
        // NaN; the plot says the rows are there and says why none of them is drawn.
        const double nan = std::numeric_limits<double>::quiet_NaN();
        write_series_run(dir.path() / "nan", "o", "s", {{0, nan}, {1000, nan}, {2000, nan}});
        REQUIRE(view.open(QString::fromStdString((dir.path() / "nan").string())));
        click_row(view, QStringLiteral("s"));
        CHECK(view.summary().count == 0);
        CHECK(view.summary().sum == 0.0);
        CHECK_FALSE(view.summary().known);  // mean, min and max are undefined over no sample
        view.plot()->repaint();
        CHECK(view.plot()->non_finite() == 3);
        CHECK(view.plot()->no_value() == 3);
        CHECK(view.plot()->description() == QStringLiteral("no sample: every row carries no value"));
    }
    SECTION("an infinity is a value, wrong but present, and is still reported as a sample") {
        const double inf = std::numeric_limits<double>::infinity();
        write_series_run(dir.path() / "inf", "o", "s", {{0, 1.0}, {1000, inf}, {2000, 3.0}});
        REQUIRE(view.open(QString::fromStdString((dir.path() / "inf").string())));
        click_row(view, QStringLiteral("s"));
        CHECK(view.summary().count == 3);
        CHECK(std::isinf(view.summary().sum));
        view.plot()->repaint();
        CHECK(view.plot()->non_finite() == 1);   // not drawable
        CHECK(view.plot()->no_value() == 0);     // but not "no value" either
        CHECK(view.plot()->description().contains(QStringLiteral("1 sample(s) not finite")));
    }
}
