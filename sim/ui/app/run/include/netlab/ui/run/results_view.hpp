// The results viewer: what a run wrote, listed, and one statistic of it shown.
//
// The file format is the project's own binary run directory (meta.bin, scalars.bin,
// vectors/<owner>@<name>.bin) and it is read through `results::RunReader`, which MAPS the vector
// files instead of parsing them. Nothing here opens a file by hand: a reader exists, the
// validation harness uses it, and a second parser of the same bytes is a second thing to get
// wrong (sim/docs/results.md owns the format).
//
// What has to be RIGHT here is the table and the summary, in that order. Both come from the same
// loaded series, and the summary's five numbers are `netlab::validate::reduce` calls - the same
// function `netlab-validate` reduces a captured series with (see series.hpp). The plot is a
// picture of the same series and reduces nothing.
#pragma once

#include <QAbstractTableModel>
#include <QModelIndex>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QWidget>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "netlab/results/reader.hpp"
#include "netlab/ui/run/series.hpp"
#include "netlab/ui/run/series_plot.hpp"
#include "netlab/validate/reduction.hpp"

class QLabel;
class QTableView;
class QTreeWidget;
class QTreeWidgetItem;

namespace netlab::ui::run {

// The sample table, backed by the loaded series and copying nothing.
//
// `QTableView` asks a model for the rows it is about to paint and no others, so a series of two
// million samples costs the table nothing beyond its scrollbar: that is why the row limit in
// series.hpp is a limit on what is READ rather than a second, smaller limit on what is listed.
//
// Same lifetime rule as `SeriesPlot`: `set_series(nullptr)` before the vector moves or goes.
class SeriesTableModel final : public QAbstractTableModel {
    Q_OBJECT

public:
    explicit SeriesTableModel(QObject* parent = nullptr);

    void set_series(const std::vector<validate::Sample>* samples);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    int columnCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation,
                        int role = Qt::DisplayRole) const override;

private:
    const std::vector<validate::Sample>* samples_ = nullptr;
};

class ResultsView final : public QWidget {
    Q_OBJECT

public:
    explicit ResultsView(QWidget* parent = nullptr);
    ~ResultsView() override;

    // Opens a run directory. False means nothing is shown and `message()` says why; the previous
    // run stays closed either way, because a viewer still showing the last run's numbers under a
    // new run's name is the worst thing this window could do.
    bool open(const QString& dir);
    void close_run();

    const QString& run_dir() const { return dir_; }
    // What the view is saying out loud: an error, or what it has open.
    QString message() const;

    // Every statistic the run collected, as the list shows them: "<owner> / <name>" for a sample
    // series, "<owner> / <name> (scalar)" for a scalar record.
    QStringList statistic_names() const;

    // Shows one sample series. False when the run does not have it, or it could not be read.
    bool show_statistic(const QString& owner, const QString& name);
    // Shows the first sample series the run collected, if it has one.
    bool show_first_series();

    const Series& series() const { return series_; }
    const SeriesSummary& summary() const { return summary_; }
    // The window the summary was reduced over, as the label shows it.
    const validate::Window& window() const { return window_; }
    // Empty unless the loaded series was cut short by the row limit.
    QString limit_text() const;

    // The widgets a headless test drives and reads. Every one of them also carries a stable
    // objectName, so `findChild` works as well (ui-frame.md 5.1).
    QTreeWidget* statistic_list() const { return list_; }
    QTableView* table() const { return table_; }
    SeriesPlot* plot() const { return plot_; }

Q_SIGNALS:
    // A statistic was loaded and is on screen.
    void statistic_shown(const QString& owner, const QString& name);

private:
    void on_selection_changed();
    void refresh_summary();
    void clear_series();
    bool show_scalar(const QString& owner, const QString& name);

    QTreeWidget* list_ = nullptr;
    QTableView* table_ = nullptr;
    SeriesPlot* plot_ = nullptr;
    QLabel* message_ = nullptr;
    QLabel* meta_ = nullptr;
    QLabel* limit_ = nullptr;
    QLabel* window_label_ = nullptr;
    QLabel* count_ = nullptr;
    QLabel* mean_ = nullptr;
    QLabel* min_ = nullptr;
    QLabel* max_ = nullptr;
    QLabel* sum_ = nullptr;
    SeriesTableModel* model_ = nullptr;

    QString dir_;
    QString error_;
    // The reader owns the memory mapping, so it lives exactly as long as the open run. It is a
    // `unique_ptr` because `RunReader` has no default constructor: a view with no run open holds
    // no reader at all rather than an empty one that might be mistaken for one.
    std::unique_ptr<results::RunReader> reader_;
    Series series_;
    SeriesSummary summary_;
    validate::Window window_;
    // What the labels are currently describing. Three states rather than two, because "no
    // statistic shown" and "a statistic with no samples in it" are different answers and a
    // dash for both would hide an empty series.
    bool series_shown_ = false;
    bool scalar_shown_ = false;
};

}  // namespace netlab::ui::run
