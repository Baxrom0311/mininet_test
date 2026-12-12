#include "netlab/ui/run/results_view.hpp"

#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QSplitter>
#include <QTableView>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>
#include <algorithm>
#include <climits>
#include <filesystem>
#include <utility>

#include "netlab/validate/report.hpp"

namespace netlab::ui::run {
namespace {

constexpr int kKindRole = Qt::UserRole + 1;   // 0 = sample series, 1 = scalar record
constexpr int kOwnerRole = Qt::UserRole + 2;
constexpr int kNameRole = Qt::UserRole + 3;

enum : int { kSeriesItem = 0, kScalarItem = 1 };

// Six significant digits for anything a user reads at a glance (the same rendering
// `netlab-validate`'s text report uses), and the SHORTEST ROUND-TRIP form for the five summary
// numbers. The second one is the one that matters: `format_exact` prints the fewest digits that
// read back as the identical double, so the number in this window and the number in a validation
// report are not merely close - they are the same bits, and a reviewer comparing them is not
// comparing two roundings.
QString glance(double v) { return QString::fromStdString(validate::format_number(v, 6)); }
QString exact(double v) { return QString::fromStdString(validate::format_exact(v)); }

QString kind_text(results::fmt::ScalarKind k) {
    switch (k) {
        case results::fmt::ScalarKind::f64: return QStringLiteral("double");
        case results::fmt::ScalarKind::i64: return QStringLiteral("integer");
        case results::fmt::ScalarKind::summary: return QStringLiteral("summary");
        case results::fmt::ScalarKind::histogram: return QStringLiteral("histogram");
    }
    return QStringLiteral("unknown");
}

}  // namespace

// --- the sample table -------------------------------------------------------------------------

SeriesTableModel::SeriesTableModel(QObject* parent) : QAbstractTableModel(parent) {}

void SeriesTableModel::set_series(const std::vector<validate::Sample>* samples) {
    beginResetModel();
    samples_ = samples;
    endResetModel();
}

int SeriesTableModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid() || samples_ == nullptr) return 0;
    // The loaded series is capped at `kMaxSeriesSamples`, which is far below INT_MAX; the clamp
    // is here so that the cap and this cast cannot drift apart if the cap is ever raised.
    return static_cast<int>(std::min<std::size_t>(samples_->size(), static_cast<std::size_t>(INT_MAX)));
}

int SeriesTableModel::columnCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : 4;
}

QVariant SeriesTableModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || samples_ == nullptr) return {};
    if (role != Qt::DisplayRole) return {};
    const std::size_t row = static_cast<std::size_t>(index.row());
    if (row >= samples_->size()) return {};
    const validate::Sample& s = (*samples_)[row];
    switch (index.column()) {
        case 0: return QVariant(static_cast<qulonglong>(row));
        // The instant in picoseconds is the authoritative one: a sample time is an int64
        // picosecond count, and the column of seconds beside it is that integer through a
        // double, which above a few days of simulated time no longer carries every picosecond.
        case 1: return QVariant(static_cast<qlonglong>(s.time.ps()));
        case 2: return exact(s.time.seconds());
        case 3: return exact(s.value);
        default: return {};
    }
}

QVariant SeriesTableModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (role != Qt::DisplayRole || orientation != Qt::Horizontal) return {};
    switch (section) {
        case 0: return QStringLiteral("#");
        case 1: return QStringLiteral("time (ps)");
        case 2: return QStringLiteral("time (s)");
        case 3: return QStringLiteral("value");
        default: return {};
    }
}

// --- the view ---------------------------------------------------------------------------------

ResultsView::ResultsView(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("results.view"));
    auto* column = new QVBoxLayout(this);

    message_ = new QLabel(this);
    message_->setObjectName(QStringLiteral("results.message"));
    message_->setWordWrap(true);
    meta_ = new QLabel(this);
    meta_->setObjectName(QStringLiteral("results.meta"));
    meta_->setWordWrap(true);
    column->addWidget(message_);
    column->addWidget(meta_);

    auto* split = new QSplitter(Qt::Horizontal, this);
    list_ = new QTreeWidget(split);
    list_->setObjectName(QStringLiteral("results.statistics"));
    list_->setColumnCount(3);
    // "Rows", not "Samples": a series carries its opening row as well as its samples, and a
    // registered-but-never-written statistic is exactly one row and no samples
    // (netlab/results/series_bounds.hpp). The five numbers shown for the selected statistic are
    // over its samples; this column is over its file.
    list_->setHeaderLabels({QStringLiteral("Statistic"), QStringLiteral("Owner"), QStringLiteral("Rows")});
    list_->setRootIsDecorated(false);
    // Every column sized to what is in it: a statistic's name is long, its owner is not, and a
    // list whose first column swallows the other two leaves a user unable to tell a sample
    // series from a scalar record - which was exactly what the first render of this showed.
    for (int c = 0; c < 3; ++c) list_->header()->setSectionResizeMode(c, QHeaderView::ResizeToContents);
    split->addWidget(list_);

    auto* right = new QWidget(split);
    auto* right_column = new QVBoxLayout(right);
    right_column->setContentsMargins(0, 0, 0, 0);

    auto* summary_box = new QGroupBox(QStringLiteral("Summary"), right);
    auto* form = new QFormLayout(summary_box);
    const auto add_row = [&](const char* label, const char* name, QLabel** out) {
        *out = new QLabel(summary_box);
        (*out)->setObjectName(QString::fromLatin1(name));
        (*out)->setTextInteractionFlags(Qt::TextSelectableByMouse);
        form->addRow(QString::fromLatin1(label), *out);
    };
    add_row("count", "results.count", &count_);
    add_row("mean", "results.mean", &mean_);
    add_row("min", "results.min", &min_);
    add_row("max", "results.max", &max_);
    add_row("sum", "results.sum", &sum_);
    add_row("window", "results.window", &window_label_);
    limit_ = new QLabel(summary_box);
    limit_->setObjectName(QStringLiteral("results.limit"));
    limit_->setWordWrap(true);
    form->addRow(QString(), limit_);
    right_column->addWidget(summary_box);

    plot_ = new SeriesPlot(right);
    right_column->addWidget(plot_);

    table_ = new QTableView(right);
    table_->setObjectName(QStringLiteral("results.table"));
    model_ = new SeriesTableModel(this);
    table_->setModel(model_);
    // A fixed width rather than `resizeColumnsToContents()`: that walks every row, and this
    // table can have two million of them.
    table_->horizontalHeader()->setDefaultSectionSize(150);
    table_->horizontalHeader()->resizeSection(0, 60);
    table_->horizontalHeader()->setStretchLastSection(true);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    right_column->addWidget(table_, 1);

    split->addWidget(right);
    split->setStretchFactor(1, 1);
    // The list needs about a third: a statistic's name is the longest string in this window.
    split->setSizes({480, 720});
    column->addWidget(split, 1);

    connect(list_, &QTreeWidget::itemSelectionChanged, this, &ResultsView::on_selection_changed);
    close_run();
}

ResultsView::~ResultsView() {
    // The plot and the table point into `series_`, which is about to go. They are children and
    // would be destroyed with this widget anyway; detaching first means the order of destruction
    // is not what makes that safe.
    plot_->set_series(nullptr);
    model_->set_series(nullptr);
}

void ResultsView::close_run() {
    clear_series();
    reader_.reset();
    dir_.clear();
    error_.clear();
    list_->clear();
    meta_->clear();
    message_->setText(QStringLiteral("No results open."));
}

void ResultsView::clear_series() {
    // Order matters and is the whole reason this is a function: both views point INTO the vector,
    // so they are detached before it is replaced. ui-core.md 9.4, applied to a series instead of
    // to a model.
    plot_->set_series(nullptr);
    model_->set_series(nullptr);
    series_ = Series{};
    summary_ = SeriesSummary{};
    window_ = validate::Window{};
    series_shown_ = false;
    scalar_shown_ = false;
    limit_->clear();
    refresh_summary();
}

bool ResultsView::open(const QString& dir) {
    close_run();
    const std::filesystem::path path(dir.toStdString());
    auto reader = results::RunReader::open(path);
    if (!reader) {
        error_ = QStringLiteral("could not open the results in %1: %2")
                     .arg(dir, QString::fromStdString(reader.error().message));
        message_->setText(error_);
        return false;
    }
    reader_ = std::make_unique<results::RunReader>(std::move(*reader));
    dir_ = dir;

    const results::RunMeta& m = reader_->meta();
    QString meta = QStringLiteral("run %1, seed %2, configuration hash %3, schema %4")
                       .arg(m.run_id)
                       .arg(m.seed)
                       .arg(m.config_hash)
                       .arg(m.schema_version);
    if (!reader_->scalars().complete()) {
        meta += QStringLiteral("  —  the scalars have a damaged tail: %1")
                    .arg(QString::fromStdString(reader_->scalars().problem()));
    }
    meta_->setText(meta);

    // Built into a list and added in ONE call rather than one at a time. A run of a campus model
    // records a series per statistic per module, so this list is tens of thousands of rows, and
    // every `new QTreeWidgetItem(list_)` is a model insertion the view answers on its own.
    QList<QTreeWidgetItem*> rows;
    rows.reserve(static_cast<qsizetype>(reader_->vectors().size() +
                                        reader_->scalars().records().size()));
    for (const results::VectorInfo& v : reader_->vectors()) {
        auto* item = new QTreeWidgetItem;
        item->setText(0, QString::fromStdString(v.name));
        item->setText(1, QString::fromStdString(v.owner));
        QString samples = QString::number(v.count);
        // Said in the row rather than only when the statistic is opened: a user choosing what to
        // look at should be able to see which series the limit will cut.
        if (v.count > kMaxSeriesSamples) {
            samples += QStringLiteral(" (first %1 shown)").arg(kMaxSeriesSamples);
        }
        if (!v.complete) samples += QStringLiteral(" (damaged tail)");
        item->setText(2, samples);
        item->setData(0, kKindRole, kSeriesItem);
        item->setData(0, kOwnerRole, QString::fromStdString(v.owner));
        item->setData(0, kNameRole, QString::fromStdString(v.name));
        rows.push_back(item);
    }
    for (const results::ScalarRecord& r : reader_->scalars().records()) {
        auto* item = new QTreeWidgetItem;
        item->setText(0, QString::fromStdString(r.name));
        item->setText(1, QString::fromStdString(r.owner));
        item->setText(2, kind_text(r.kind));
        item->setData(0, kKindRole, kScalarItem);
        item->setData(0, kOwnerRole, QString::fromStdString(r.owner));
        item->setData(0, kNameRole, QString::fromStdString(r.name));
        rows.push_back(item);
    }
    list_->addTopLevelItems(rows);
    list_->resizeColumnToContents(0);

    message_->setText(QStringLiteral("%1: %2 sample series, %3 scalar(s).")
                          .arg(dir)
                          .arg(static_cast<qulonglong>(reader_->vectors().size()))
                          .arg(static_cast<qulonglong>(reader_->scalars().records().size())));
    return true;
}

QString ResultsView::message() const { return message_->text(); }

QStringList ResultsView::statistic_names() const {
    QStringList out;
    if (reader_ == nullptr) return out;
    for (const results::VectorInfo& v : reader_->vectors()) {
        out << QStringLiteral("%1 / %2").arg(QString::fromStdString(v.owner), QString::fromStdString(v.name));
    }
    for (const results::ScalarRecord& r : reader_->scalars().records()) {
        out << QStringLiteral("%1 / %2 (scalar)")
                   .arg(QString::fromStdString(r.owner), QString::fromStdString(r.name));
    }
    return out;
}

QString ResultsView::limit_text() const { return limit_->text(); }

bool ResultsView::show_statistic(const QString& owner, const QString& name) {
    if (reader_ == nullptr) return false;
    clear_series();
    auto loaded = load_series(*reader_, owner.toStdString(), name.toStdString());
    if (!loaded) {
        message_->setText(QString::fromStdString(loaded.error()));
        return false;
    }
    series_ = std::move(*loaded);
    series_shown_ = true;
    window_ = whole_of(series_.samples);
    summary_ = summarize(series_.samples, window_);
    model_->set_series(&series_.samples);
    plot_->set_series(&series_.samples, QStringLiteral("%1 / %2").arg(owner, name));
    if (series_.truncated) {
        limit_->setText(QStringLiteral("This series has %1 samples and the viewer reads the first %2: "
                                       "the table, the plot and every number above are that prefix and "
                                       "nothing beyond it.")
                            .arg(series_.total)
                            .arg(static_cast<qulonglong>(series_.samples.size())));
    }
    if (!series_.complete) {
        limit_->setText(limit_->text() + QStringLiteral("  The file's tail is damaged and was dropped: %1")
                                             .arg(QString::fromStdString(series_.problem)));
    }
    refresh_summary();
    message_->setText(QStringLiteral("%1 / %2: %3 of %4 samples shown.")
                          .arg(owner, name)
                          .arg(static_cast<qulonglong>(series_.samples.size()))
                          .arg(series_.total));
    Q_EMIT statistic_shown(owner, name);
    return true;
}

bool ResultsView::show_first_series() {
    if (reader_ == nullptr || reader_->vectors().empty()) return false;
    const results::VectorInfo& v = reader_->vectors().front();
    const QString owner = QString::fromStdString(v.owner);
    const QString name = QString::fromStdString(v.name);
    // Through the list, so that what is shown and what is highlighted cannot come apart.
    for (int i = 0; i < list_->topLevelItemCount(); ++i) {
        QTreeWidgetItem* item = list_->topLevelItem(i);
        if (item->data(0, kKindRole).toInt() == kSeriesItem &&
            item->data(0, kOwnerRole).toString() == owner && item->data(0, kNameRole).toString() == name) {
            list_->setCurrentItem(item);  // which loads it through on_selection_changed
            return series_shown_;
        }
    }
    return show_statistic(owner, name);
}

bool ResultsView::show_scalar(const QString& owner, const QString& name) {
    if (reader_ == nullptr) return false;
    clear_series();
    const results::ScalarRecord* r = reader_->scalars().find(owner.toStdString(), name.toStdString());
    if (r == nullptr) {
        message_->setText(QStringLiteral("the run has no scalar '%1' / '%2'").arg(owner, name));
        return false;
    }
    scalar_shown_ = true;
    // A scalar is not a series, so there is nothing to reduce: these are the numbers the RUN
    // wrote, out of `results::SampleStat`, and the viewer says which they are rather than
    // dressing them up as a reduction of samples it does not have.
    if (r->stat) {
        count_->setText(QString::number(r->stat->count()));
        mean_->setText(exact(r->stat->mean()));
        min_->setText(exact(r->stat->min()));
        max_->setText(exact(r->stat->max()));
        sum_->setText(exact(r->stat->sum()));
        window_label_->setText(QStringLiteral("the run's own accumulator, not a reduction of samples"));
    } else if (r->histogram) {
        count_->setText(QString::number(r->histogram->total()));
        mean_->setText(QStringLiteral("—"));
        min_->setText(QStringLiteral("—"));
        max_->setText(QStringLiteral("—"));
        sum_->setText(QStringLiteral("—"));
        window_label_->setText(QStringLiteral("a histogram of %1 bins, %2 under, %3 over")
                                   .arg(static_cast<qulonglong>(r->histogram->bins()))
                                   .arg(r->histogram->underflow())
                                   .arg(r->histogram->overflow()));
    } else {
        count_->setText(QStringLiteral("1"));
        const QString v = r->kind == results::fmt::ScalarKind::i64 ? QString::number(r->int_value)
                                                                   : exact(r->value);
        mean_->setText(v);
        min_->setText(v);
        max_->setText(v);
        sum_->setText(v);
        window_label_->setText(QStringLiteral("one %1 value written by the run").arg(kind_text(r->kind)));
    }
    message_->setText(QStringLiteral("%1 / %2: a %3 scalar record.").arg(owner, name, kind_text(r->kind)));
    return true;
}

void ResultsView::refresh_summary() {
    if (scalar_shown_) return;  // show_scalar fills the same labels itself
    const QString dash = QStringLiteral("—");
    if (!series_shown_) {
        count_->setText(dash);
        mean_->setText(dash);
        min_->setText(dash);
        max_->setText(dash);
        sum_->setText(dash);
        window_label_->setText(QStringLiteral("no statistic shown"));
        return;
    }
    const QString why = summary_.problem.empty() ? QStringLiteral("undefined")
                                                 : QString::fromStdString(summary_.problem);
    // `counted` rather than nothing: `Count` and `Sum` answer for every series a run wrote, but
    // a window `reduce` will not accept leaves even those two unknown, and printing `count 0`
    // over a table with rows in it would be this window's own invention rather than the file's.
    if (summary_.counted) {
        count_->setText(QString::number(summary_.count));
        sum_->setText(exact(summary_.sum));
    } else {
        count_->setText(why);
        sum_->setText(why);
    }
    if (summary_.known) {
        mean_->setText(exact(summary_.mean));
        min_->setText(exact(summary_.min));
        max_->setText(exact(summary_.max));
    } else {
        mean_->setText(why);
        min_->setText(why);
        max_->setText(why);
    }
    // The window is on screen because the reduction is over a HALF-OPEN window: a reader who
    // wants to reproduce these five numbers with `netlab-validate` needs to know which window
    // they came from, and "the whole series" is one picosecond past its last sample.
    if (series_.samples.empty()) {
        window_label_->setText(QStringLiteral("the series is empty: this run collected no sample of it"));
        return;
    }
    window_label_->setText(QStringLiteral("[%1, %2) s  =  [%3, %4) ps, half-open")
                               .arg(glance(window_.start.seconds()), glance(window_.end.seconds()))
                               .arg(window_.start.ps())
                               .arg(window_.end.ps()));
}

void ResultsView::on_selection_changed() {
    QTreeWidgetItem* item = list_->currentItem();
    if (item == nullptr) {
        clear_series();
        return;
    }
    const QString owner = item->data(0, kOwnerRole).toString();
    const QString name = item->data(0, kNameRole).toString();
    if (item->data(0, kKindRole).toInt() == kScalarItem) {
        show_scalar(owner, name);
    } else {
        show_statistic(owner, name);
    }
}

}  // namespace netlab::ui::run
