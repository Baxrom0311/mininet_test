#include "netlab/ui/run/run_dialog.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSpinBox>
#include <QStandardPaths>
#include <QStringList>
#include <QTableWidget>
#include <QTextCursor>
#include <QVBoxLayout>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "netlab/ui/scenario_commands.hpp"
#include "netlab/validate/report.hpp"

namespace netlab::ui::run {
namespace {

constexpr int kScopeRole = Qt::UserRole + 1;
constexpr int kStatNameRole = Qt::UserRole + 2;
constexpr int kTargetKindRole = Qt::UserRole + 3;
constexpr int kTargetRole = Qt::UserRole + 4;
constexpr int kAttrRole = Qt::UserRole + 5;

// The pair a statistic row's mode combo edits, carried on the combo itself. A property rather
// than a lambda capture so that a reused combo needs no reconnection; see fill_statistic_row.
constexpr const char* kScopeProperty = "netlab.stat_scope";
constexpr const char* kStatNameProperty = "netlab.stat_name";

QString exact(double v) { return QString::fromStdString(validate::format_exact(v)); }

const char* mode_name(model::StatMode m) {
    switch (m) {
        case model::StatMode::Normal: return "normal";
        case model::StatMode::Sampled: return "sampled";
        case model::StatMode::Bucketed: return "bucketed";
        case model::StatMode::Disabled: return "disabled";
    }
    return "normal";
}

// The four modes in the format's own order, so the combo's index IS the enumerator and nothing
// has to map between them.
constexpr std::array<model::StatMode, 4> kModes{model::StatMode::Normal, model::StatMode::Sampled,
                                                model::StatMode::Bucketed,
                                                model::StatMode::Disabled};

QString kind_word(model::TargetKind k) {
    switch (k) {
        case model::TargetKind::Node: return QStringLiteral("node");
        case model::TargetKind::Link: return QStringLiteral("link");
        case model::TargetKind::Global: return QStringLiteral("global");
    }
    return QStringLiteral("?");
}

QString value_text(const model::Value& v) {
    switch (v.kind) {
        case model::ValueKind::Bool: return v.b ? QStringLiteral("true") : QStringLiteral("false");
        case model::ValueKind::Int: return QString::number(static_cast<qlonglong>(v.i));
        case model::ValueKind::Double: return exact(v.d);
        case model::ValueKind::String:
        case model::ValueKind::Enum: return QString::fromStdString(v.s);
        case model::ValueKind::List: return QStringLiteral("a list of %1").arg(static_cast<qulonglong>(v.items.size()));
        case model::ValueKind::Compound:
            return QStringLiteral("a compound of %1").arg(static_cast<qulonglong>(v.fields.size()));
    }
    return QString();
}

const model::NodeModel* node_model_of(const model::Model& m, const std::string& node) {
    for (const model::Node& n : m.nodes) {
        if (n.name != node) continue;
        for (const model::NodeModel& nm : m.node_models) {
            if (nm.name == n.node_model) return &nm;
        }
        return nullptr;
    }
    return nullptr;
}

const model::LinkModel* link_model_of(const model::Model& m, const std::string& link) {
    for (const model::Link& l : m.links) {
        if (l.name != link) continue;
        for (const model::LinkModel& lm : m.link_models) {
            if (lm.name == l.link_model) return &lm;
        }
        return nullptr;
    }
    return nullptr;
}

// The attributes of the model behind an object, or nullptr when the object or its model is not
// there - which a document is allowed to be in the middle of (ui-core.md 2.1).
const std::vector<model::AttrDef>* attrs_of(const model::Model& m, model::TargetKind kind,
                                            const std::string& target) {
    if (kind == model::TargetKind::Node) {
        const model::NodeModel* nm = node_model_of(m, target);
        return nm == nullptr ? nullptr : &nm->attributes;
    }
    if (kind == model::TargetKind::Link) {
        const model::LinkModel* lm = link_model_of(m, target);
        return lm == nullptr ? nullptr : &lm->attributes;
    }
    return nullptr;
}

// Can a scenario override this attribute, and can it be TYPED?
//
// The first half is `model::validate`'s own rule, copied from nowhere: `check_assignment`
// refuses an override of an attribute that is derived or not promoted, so offering one would be
// offering an edit that makes the document unsaveable. The second half is this dialog's limit: a
// compound or a list has no one-line text form, and inventing one here would be inventing a
// value syntax the rest of the interface does not have. Section 6 of sim/docs/ui-run.md says so.
bool overridable(const model::AttrDef& d) {
    if (!d.promoted || !d.derived.empty()) return false;
    switch (d.kind) {
        case model::ValueKind::Bool:
        case model::ValueKind::Int:
        case model::ValueKind::Double:
        case model::ValueKind::String:
        case model::ValueKind::Enum: return true;
        case model::ValueKind::List:
        case model::ValueKind::Compound: return false;
    }
    return false;
}

// Text to a value of the attribute's declared kind, or the reason it is not one.
//
// A value out of the declared range is REFUSED here rather than clamped, which is the opposite
// of what the attribute inspector does (ui-frame.md 4) and deliberately so: a property-sheet
// cell has nowhere to put a complaint, while this dialog has a status line, and a scenario
// override quietly moved to the nearest legal value is a run that measures something the user
// did not ask for.
std::optional<model::Value> parse_value(const model::AttrDef& d, const QString& text, QString* why) {
    const QString t = text.trimmed();
    const auto no = [why](const QString& message) -> std::optional<model::Value> {
        if (why != nullptr) *why = message;
        return std::nullopt;
    };
    const auto in_range = [&d, &no](double v) {
        return !d.has_range || (v >= d.min && v <= d.max)
                   ? std::optional<bool>(true)
                   : (no(QStringLiteral("'%1' is outside the attribute's range %2 .. %3")
                             .arg(exact(v), exact(d.min), exact(d.max))),
                      std::optional<bool>());
    };
    switch (d.kind) {
        case model::ValueKind::Bool: {
            const QString low = t.toLower();
            if (low == QStringLiteral("true") || low == QStringLiteral("1")) return model::Value::boolean(true);
            if (low == QStringLiteral("false") || low == QStringLiteral("0")) return model::Value::boolean(false);
            return no(QStringLiteral("'%1' is not true or false").arg(t));
        }
        case model::ValueKind::Int: {
            bool ok = false;
            const qlonglong v = t.toLongLong(&ok);
            if (!ok) return no(QStringLiteral("'%1' is not a whole number").arg(t));
            if (!in_range(static_cast<double>(v))) return std::nullopt;
            return model::Value::integer(static_cast<std::int64_t>(v));
        }
        case model::ValueKind::Double: {
            bool ok = false;
            const double v = t.toDouble(&ok);
            // "nan", "inf" and "-inf" parse here and `model::check_value` requires a finite
            // double, so they would enter the document and leave it unsaveable. Same rule as the
            // inspector's, same reason.
            if (!ok || !std::isfinite(v)) return no(QStringLiteral("'%1' is not a finite number").arg(t));
            if (!in_range(v)) return std::nullopt;
            return model::Value::real(v);
        }
        case model::ValueKind::String: return model::Value::string(t.toStdString());
        case model::ValueKind::Enum: {
            for (const std::string& s : d.enum_values) {
                if (t.toStdString() == s) return model::Value::enumerated(s);
            }
            QStringList allowed;
            for (const std::string& s : d.enum_values) allowed << QString::fromStdString(s);
            return no(QStringLiteral("'%1' is not one of %2").arg(t, allowed.join(QStringLiteral(", "))));
        }
        case model::ValueKind::List:
        case model::ValueKind::Compound:
            return no(QStringLiteral("a list or compound attribute cannot be overridden from here"));
    }
    return no(QStringLiteral("unknown attribute kind"));
}

QTableWidgetItem* read_only(const QString& text) {
    auto* item = new QTableWidgetItem(text);
    item->setFlags(item->flags() & ~Qt::ItemIsEditable);
    return item;
}

}  // namespace

QString default_simulator_path() {
    const QByteArray named = qgetenv("NETLAB_SIM_EXE");
    if (!named.isEmpty()) return QString::fromLocal8Bit(named);
    const QString dir = QCoreApplication::applicationDirPath();
    const QStringList candidates{
        dir + QStringLiteral("/netlab"),
        // Where a development build tree puts it, from `sim/ui/app/<editor>/`.
        dir + QStringLiteral("/../../../modules/cli/netlab"),
    };
    for (const QString& candidate : candidates) {
        const QFileInfo info(candidate);
        if (info.isFile() && info.isExecutable()) return info.canonicalFilePath();
    }
    // `RunProcess` spawns with `posix_spawn`, which does NOT search PATH, so the search happens
    // here and what goes into the request is an absolute path.
    return QStandardPaths::findExecutable(QStringLiteral("netlab"));
}

RunDialog::RunDialog(frame::DocumentHost& host, RunController& controller, DocumentFile file,
                     QWidget* parent)
    : QDialog(parent), host_(host), controller_(controller), file_(std::move(file)) {
    setObjectName(QStringLiteral("run.dialog"));
    setWindowTitle(QStringLiteral("Run a scenario"));
    // NOT modal. A simulation runs for minutes; a window that stopped the rest of the interface
    // for that long would make the editor a thing you wait on.
    setModal(false);

    auto* column = new QVBoxLayout(this);

    auto* scenario_box = new QGroupBox(QStringLiteral("Scenario"), this);
    auto* form = new QFormLayout(scenario_box);
    scenarios_ = new QComboBox(scenario_box);
    scenarios_->setObjectName(QStringLiteral("run.scenario"));
    form->addRow(QStringLiteral("scenario"), scenarios_);
    auto* scenario_row = new QHBoxLayout;
    new_scenario_ = new QLineEdit(scenario_box);
    new_scenario_->setObjectName(QStringLiteral("run.new_scenario_name"));
    new_scenario_->setPlaceholderText(QStringLiteral("name for a new scenario"));
    auto* add_scenario = new QPushButton(QStringLiteral("Add scenario"), scenario_box);
    add_scenario->setObjectName(QStringLiteral("run.new_scenario"));
    auto* delete_scenario = new QPushButton(QStringLiteral("Delete scenario"), scenario_box);
    delete_scenario->setObjectName(QStringLiteral("run.delete_scenario"));
    scenario_row->addWidget(new_scenario_);
    scenario_row->addWidget(add_scenario);
    scenario_row->addWidget(delete_scenario);
    form->addRow(QString(), scenario_row);
    description_ = new QLabel(scenario_box);
    description_->setObjectName(QStringLiteral("run.description"));
    description_->setWordWrap(true);
    form->addRow(QString(), description_);
    seed_ = new QLineEdit(scenario_box);
    seed_->setObjectName(QStringLiteral("run.seed"));
    form->addRow(QStringLiteral("seed"), seed_);
    duration_ = new QLineEdit(scenario_box);
    duration_->setObjectName(QStringLiteral("run.duration"));
    form->addRow(QStringLiteral("duration (s)"), duration_);
    threads_ = new QSpinBox(scenario_box);
    threads_->setObjectName(QStringLiteral("run.threads"));
    threads_->setRange(1, 1024);
    // Not a scenario field and not saved: the thread count never changes what a run produces
    // (sim/CONTRACT.md), so it belongs to this machine and not to the experiment.
    form->addRow(QStringLiteral("threads (does not change results)"), threads_);
    column->addWidget(scenario_box);

    auto* stats_box = new QGroupBox(QStringLiteral("Statistics this run records"), this);
    auto* stats_column = new QVBoxLayout(stats_box);
    statistics_ = new QTableWidget(stats_box);
    statistics_->setObjectName(QStringLiteral("run.statistics"));
    statistics_->setColumnCount(4);
    statistics_->setHorizontalHeaderLabels({QStringLiteral("On"), QStringLiteral("Scope"),
                                            QStringLiteral("Statistic"), QStringLiteral("Mode")});
    statistics_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    statistics_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    // The statistic's NAME is the long one ("Traffic Sink.Traffic Received (packets/sec)"), so
    // it is the column that gets the room rather than the mode combo at the end.
    statistics_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    statistics_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    statistics_->setSelectionBehavior(QAbstractItemView::SelectRows);
    stats_column->addWidget(statistics_);
    auto* stat_row = new QHBoxLayout;
    stat_scope_ = new QLineEdit(stats_box);
    stat_scope_->setObjectName(QStringLiteral("run.stat_scope"));
    stat_scope_->setPlaceholderText(QStringLiteral("scope (a node name, or *)"));
    stat_name_ = new QLineEdit(stats_box);
    stat_name_->setObjectName(QStringLiteral("run.stat_name"));
    stat_name_->setPlaceholderText(QStringLiteral("statistic name"));
    auto* add_stat = new QPushButton(QStringLiteral("Record this"), stats_box);
    add_stat->setObjectName(QStringLiteral("run.add_statistic"));
    auto* remove_stat = new QPushButton(QStringLiteral("Remove row"), stats_box);
    remove_stat->setObjectName(QStringLiteral("run.remove_statistic"));
    stat_row->addWidget(stat_scope_);
    stat_row->addWidget(stat_name_);
    stat_row->addWidget(add_stat);
    stat_row->addWidget(remove_stat);
    stats_column->addLayout(stat_row);
    column->addWidget(stats_box);

    auto* over_box = new QGroupBox(QStringLiteral("Attribute overrides"), this);
    auto* over_column = new QVBoxLayout(over_box);
    overrides_ = new QTableWidget(over_box);
    overrides_->setObjectName(QStringLiteral("run.overrides"));
    overrides_->setColumnCount(3);
    overrides_->setHorizontalHeaderLabels(
        {QStringLiteral("Target"), QStringLiteral("Attribute"), QStringLiteral("Value")});
    overrides_->horizontalHeader()->setStretchLastSection(true);
    overrides_->setSelectionBehavior(QAbstractItemView::SelectRows);
    over_column->addWidget(overrides_);
    auto* over_row = new QHBoxLayout;
    override_target_ = new QComboBox(over_box);
    override_target_->setObjectName(QStringLiteral("run.override_target"));
    override_attr_ = new QComboBox(over_box);
    override_attr_->setObjectName(QStringLiteral("run.override_attr"));
    override_value_ = new QLineEdit(over_box);
    override_value_->setObjectName(QStringLiteral("run.override_value"));
    override_value_->setPlaceholderText(QStringLiteral("value"));
    auto* add_over = new QPushButton(QStringLiteral("Override it"), over_box);
    add_over->setObjectName(QStringLiteral("run.add_override"));
    auto* remove_over = new QPushButton(QStringLiteral("Remove row"), over_box);
    remove_over->setObjectName(QStringLiteral("run.remove_override"));
    over_row->addWidget(override_target_);
    over_row->addWidget(override_attr_);
    over_row->addWidget(override_value_);
    over_row->addWidget(add_over);
    over_row->addWidget(remove_over);
    over_column->addLayout(over_row);
    column->addWidget(over_box);

    auto* where_box = new QGroupBox(QStringLiteral("Where it runs"), this);
    auto* where_form = new QFormLayout(where_box);
    simulator_ = new QLineEdit(where_box);
    simulator_->setObjectName(QStringLiteral("run.simulator"));
    simulator_->setText(default_simulator_path());
    where_form->addRow(QStringLiteral("simulator"), simulator_);
    out_dir_ = new QLineEdit(where_box);
    out_dir_->setObjectName(QStringLiteral("run.out_dir"));
    where_form->addRow(QStringLiteral("results directory"), out_dir_);
    force_ = new QCheckBox(QStringLiteral("replace what is already there"), where_box);
    force_->setObjectName(QStringLiteral("run.force"));
    where_form->addRow(QString(), force_);
    command_ = new QPlainTextEdit(where_box);
    command_->setObjectName(QStringLiteral("run.command"));
    command_->setReadOnly(true);
    command_->setMaximumHeight(70);
    where_form->addRow(QStringLiteral("command"), command_);
    column->addWidget(where_box);

    auto* progress_box = new QGroupBox(QStringLiteral("Progress"), this);
    auto* progress_column = new QVBoxLayout(progress_box);
    progress_ = new QProgressBar(progress_box);
    progress_->setObjectName(QStringLiteral("run.progress"));
    progress_->setRange(0, 100);
    progress_column->addWidget(progress_);
    run_state_ = new QLabel(progress_box);
    run_state_->setObjectName(QStringLiteral("run.state"));
    progress_column->addWidget(run_state_);
    status_ = new QLabel(progress_box);
    status_->setObjectName(QStringLiteral("run.status"));
    status_->setWordWrap(true);
    progress_column->addWidget(status_);
    transcript_ = new QPlainTextEdit(progress_box);
    transcript_->setObjectName(QStringLiteral("run.transcript"));
    transcript_->setReadOnly(true);
    progress_column->addWidget(transcript_);
    column->addWidget(progress_box, 1);

    auto* buttons = new QHBoxLayout;
    run_ = new QPushButton(QStringLiteral("Run"), this);
    run_->setObjectName(QStringLiteral("run.start"));
    cancel_ = new QPushButton(QStringLiteral("Cancel run"), this);
    cancel_->setObjectName(QStringLiteral("run.cancel"));
    close_ = new QPushButton(QStringLiteral("Close"), this);
    close_->setObjectName(QStringLiteral("run.close"));
    buttons->addWidget(run_);
    buttons->addWidget(cancel_);
    buttons->addStretch(1);
    buttons->addWidget(close_);
    column->addLayout(buttons);

    connect(scenarios_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (loading_) return;
        scenario_name_ = scenarios_->currentData().toString().toStdString();
        rebuild_fields();
        rebuild_statistics();
        rebuild_overrides();
        refresh_command();
    });
    connect(add_scenario, &QPushButton::clicked, this, &RunDialog::on_add_scenario);
    connect(delete_scenario, &QPushButton::clicked, this, &RunDialog::on_delete_scenario);
    connect(seed_, &QLineEdit::editingFinished, this, &RunDialog::commit_seed);
    connect(duration_, &QLineEdit::editingFinished, this, &RunDialog::commit_duration);
    connect(threads_, &QSpinBox::valueChanged, this, [this](int) { refresh_command(); });
    // The simulator's path decides the Run button as well as the command line: with no simulator
    // found the dialog opens with the field empty and Run disabled, and "type the path to the
    // `netlab` binary" is the remedy it offers. It has to work, so the button follows the field.
    connect(simulator_, &QLineEdit::textChanged, this, [this](const QString&) {
        refresh_command();
        refresh_run_state();
    });
    connect(out_dir_, &QLineEdit::textChanged, this, [this](const QString&) { refresh_command(); });
    connect(force_, &QCheckBox::toggled, this, [this](bool) { refresh_command(); });
    connect(statistics_, &QTableWidget::itemChanged, this, &RunDialog::on_statistic_item_changed);
    connect(add_stat, &QPushButton::clicked, this, &RunDialog::on_add_statistic);
    connect(remove_stat, &QPushButton::clicked, this, &RunDialog::on_remove_statistic);
    connect(add_over, &QPushButton::clicked, this, &RunDialog::on_add_override);
    connect(remove_over, &QPushButton::clicked, this, &RunDialog::on_remove_override);
    connect(override_target_, &QComboBox::currentIndexChanged, this,
            [this](int) { refresh_attributes(); });
    connect(run_, &QPushButton::clicked, this, [this] { start_run(); });
    connect(cancel_, &QPushButton::clicked, this, &RunDialog::on_cancel_clicked);
    connect(close_, &QPushButton::clicked, this, &QDialog::close);
    connect(&controller_, &RunController::progressed, this, &RunDialog::on_progressed);
    connect(&controller_, &RunController::finished, this, &RunDialog::on_finished);

    // RETURN MUST NOT ACTIVATE A BUTTON IN THIS DIALOG, and this loop is the whole of saying so.
    //
    // A `QLineEdit` does not consume Return: it emits `editingFinished` and then IGNORES the key
    // event, which Qt propagates up to the window, where `QDialog::keyPressEvent` clicks the
    // dialog's DEFAULT button. Every `QPushButton` under a `QDialog` is `autoDefault`, and the
    // first one built becomes that default on its own, so there is always one unless it is
    // taken away: finishing a number in the seed field clicked `Run` - saving the document to
    // disk and starting a simulation - and with `Run` alone no longer the default it reached
    // `Add scenario` instead, submitting a command with a name out of a field the user was not
    // typing in. Neither is what the user did.
    //
    // Return now commits the field it was typed in, which is all it ever meant here. A button is
    // activated by clicking it, or by Space while it has the keyboard focus, exactly as every
    // other button in this application is. (`setDefault(false)` as well as
    // `setAutoDefault(false)`: the first clears the flag `QDialog` looks at, the second stops a
    // button restoring it when the focus leaves it.)
    for (QPushButton* button : findChildren<QPushButton*>()) {
        button->setDefault(false);
        button->setAutoDefault(false);
    }

    rebuild();
    refresh_run_state();
}

// A destructor with a body, because Qt's own teardown order reaches back into this class.
//
// `~QDialog` hides the window. Hiding the active window moves the keyboard focus off the widget
// that had it, and a `QLineEdit` losing focus emits `editingFinished` - which this dialog
// connects to `commit_seed`. By then `~RunDialog`'s body has run and the object is a `QDialog`,
// so that call is a member call on a type the object no longer is: UBSan reports it as a
// dynamic-type cache miss, and what it would do in a build without UBSan is not defined. Qt does
// not drop a child's connections until it deletes the children, which is later still, so the
// only place to say this is here.
//
// Found by the sanitizers on the first run of this directory's tests, not reasoned about.
RunDialog::~RunDialog() {
    for (QObject* child : findChildren<QObject*>()) child->disconnect(this);
    controller_.disconnect(this);
}

// --- reading the document ---------------------------------------------------------------------

const model::Scenario* RunDialog::current_scenario() const {
    // By NAME, looked up again every time (ui-frame.md 2.1): an index into `Model::scenarios`
    // stops meaning what it meant the moment a command removes an earlier one.
    for (const model::Scenario& s : host_.model().scenarios) {
        if (s.name == scenario_name_) return &s;
    }
    return nullptr;
}

QString RunDialog::scenario() const { return QString::fromStdString(scenario_name_); }

bool RunDialog::select_scenario(const QString& name) {
    const int index = scenarios_->findData(name);
    if (index < 0) return false;
    scenarios_->setCurrentIndex(index);
    return true;
}

void RunDialog::document_changed(frame::ChangeScope scope) {
    if (scope == frame::ChangeScope::Metadata) {
        // The file moved or was saved. Nothing in the model changed, but where the run reads
        // from and where it writes to both did.
        rebuild_fields();
        refresh_command();
        return;
    }
    if (scope == frame::ChangeScope::Reloaded) {
        scenario_name_.clear();
        // A different document, so everything cached is rubbish - the two caches that decide
        // whether a widget needs rebuilding included. A new document whose objects answer to the
        // SAME names is still a new document (ui-frame.md 3.1), and a cache that could not tell
        // the two apart would leave the old one's rows on screen.
        shown_statistics_.clear();
        shown_statistics_scenario_.clear();
        shown_targets_.clear();
        shown_attrs_target_.clear();
        shown_attrs_.clear();
    }
    rebuild();
}

void RunDialog::rebuild() {
    loading_ = true;
    scenarios_->clear();
    const model::Model& m = host_.model();
    for (const model::Scenario& s : m.scenarios) {
        scenarios_->addItem(QString::fromStdString(s.name), QString::fromStdString(s.name));
    }
    // The name the dialog was on, if the document still has it; otherwise the first scenario,
    // and otherwise nothing at all - which is a document that cannot be run, and the Run button
    // says so rather than being hidden.
    if (current_scenario() == nullptr) {
        scenario_name_ = m.scenarios.empty() ? std::string() : m.scenarios.front().name;
    }
    const int index = scenarios_->findData(QString::fromStdString(scenario_name_));
    if (index >= 0) scenarios_->setCurrentIndex(index);
    loading_ = false;

    rebuild_fields();
    rebuild_statistics();
    rebuild_overrides();
    refresh_command();
    refresh_run_state();
}

void RunDialog::rebuild_fields() {
    loading_ = true;
    const model::Scenario* s = current_scenario();
    if (s == nullptr) {
        seed_->clear();
        duration_->clear();
        description_->setText(QStringLiteral(
            "This document has no scenario. A run takes its duration and its seed from one, so "
            "there is nothing to run until the document has one."));
        seed_->setEnabled(false);
        duration_->setEnabled(false);
    } else {
        seed_->setEnabled(true);
        duration_->setEnabled(true);
        seed_->setText(QString::number(s->seed));
        // Seconds at fifteen significant digits, not the shortest round-trip form: a duration of
        // 200000000000 ps is 0.19999999999999998 s as a double, and a field that answered "0.2"
        // with that would be a field nobody types into twice. Fifteen digits print it as 0.2,
        // `SimTime::from_seconds` rounds that back to the same picosecond, and the exact
        // picosecond count is on the line underneath, where it cannot be rounded at all.
        duration_->setText(QString::fromStdString(validate::format_number(s->duration.seconds(), 15)));
        description_->setText(
            QStringLiteral("%1 ps of simulated time%2")
                .arg(static_cast<qlonglong>(s->duration.ps()))
                .arg(s->description.empty() ? QString()
                                            : QStringLiteral(" - %1").arg(QString::fromStdString(s->description))));
    }
    // The suggested results directory carries the SCENARIO's name and the model's own file, so
    // it stops being the right suggestion the moment either of those moves: choosing another
    // scenario, or opening another document, otherwise left a path on screen - and in the
    // command line - that named a scenario the run would not be of, and the run would have
    // written its results into another scenario's directory. So it has to FOLLOW them.
    //
    // What is replaced is only a path THIS DIALOG put there. One the user typed is theirs:
    // `suggested_shown_` is the only thing that makes those two cases distinguishable, because
    // the field itself cannot say where its text came from.
    //
    // And the test comes FIRST, before `suggested_out_dir()` is called at all, which is the
    // cost review's half of this: that function asks the filesystem whether each `run-NNN` is
    // there, up to 999 of them, and this function is reached after every accepted edit -
    // computing a suggestion only to throw it away put a stat(2), and after a few hundred runs
    // of one scenario hundreds of them, on the path of every keystroke. A field holding the
    // user's own path now costs nothing, and one holding ours costs the probe exactly when the
    // answer can change what is on screen.
    if (out_dir_->text().isEmpty() || out_dir_->text() == suggested_shown_) {
        const QString suggested = suggested_out_dir();
        if (!suggested.isEmpty()) {
            out_dir_->setText(suggested);
            suggested_shown_ = suggested;
        }
    }
    loading_ = false;
}

// One row of the statistic table, REUSING whatever is already in it.
//
// Nothing here is `new`ed if the row already has it, which is what lets `rebuild_statistics`
// update the one row an edit touched instead of two thousand. The (scope, name) pair the mode
// combo edits is a Qt PROPERTY of the combo rather than a lambda capture, for the same reason: a
// row whose identity changes then needs its property set, not its connection remade.
void RunDialog::fill_statistic_row(int row, const model::StatSelection& sel) {
    const QString scope = QString::fromStdString(sel.scope);
    const QString name = QString::fromStdString(sel.name);
    QTableWidgetItem* on = statistics_->item(row, 0);
    if (on == nullptr) {
        on = new QTableWidgetItem;
        on->setFlags((on->flags() | Qt::ItemIsUserCheckable) & ~Qt::ItemIsEditable);
        statistics_->setItem(row, 0, on);
    }
    on->setCheckState(sel.enabled ? Qt::Checked : Qt::Unchecked);
    // The row carries the (scope, name) pair the command addresses, because the row NUMBER
    // is not an identity: a later edit can move it.
    on->setData(kScopeRole, scope);
    on->setData(kStatNameRole, name);
    if (QTableWidgetItem* cell = statistics_->item(row, 1); cell != nullptr) {
        cell->setText(scope);
    } else {
        statistics_->setItem(row, 1, read_only(scope));
    }
    if (QTableWidgetItem* cell = statistics_->item(row, 2); cell != nullptr) {
        cell->setText(name);
    } else {
        statistics_->setItem(row, 2, read_only(name));
    }
    auto* mode = qobject_cast<QComboBox*>(statistics_->cellWidget(row, 3));
    if (mode == nullptr) {
        mode = new QComboBox(statistics_);
        for (const model::StatMode m : kModes) mode->addItem(QString::fromLatin1(mode_name(m)));
        connect(mode, &QComboBox::currentIndexChanged, this, [this, mode](int chosen) {
            if (loading_) return;
            on_statistic_mode_changed(mode->property(kScopeProperty).toString(),
                                      mode->property(kStatNameProperty).toString(), chosen);
        });
        statistics_->setCellWidget(row, 3, mode);
    }
    mode->setProperty(kScopeProperty, scope);
    mode->setProperty(kStatNameProperty, name);
    mode->setCurrentIndex(static_cast<int>(sel.mode));
}

void RunDialog::rebuild_statistics() {
    const model::Scenario* s = current_scenario();
    const std::vector<model::StatSelection> want =
        s == nullptr ? std::vector<model::StatSelection>() : s->statistics;
    // NOT REBUILT WHEN IT WOULD COME OUT THE SAME. See the comment on `shown_statistics_`: this
    // function is reached after every accepted edit to anything in the document, and a campus
    // scenario's selection list is thousands of rows long.
    if (shown_statistics_scenario_ == scenario_name_ && want == shown_statistics_ &&
        statistics_->rowCount() == static_cast<int>(want.size())) {
        return;
    }
    loading_ = true;
    const int rows = static_cast<int>(want.size());
    // A CELL WIDGET DOES NOT GO WITH ITS ROW. `QTableWidget::clearContents` and `setRowCount`
    // take the ITEMS away and leave the cell widgets behind, so the old shape of this function -
    // clear, then set a fresh combo box into every row - leaked one combo per row per rebuild.
    // Measured: a hundred edit/undo/redo/reload cycles of a 200-selection document left 80000
    // QComboBoxes and three gigabytes behind (tests/test_cost.cpp).
    for (int i = rows; i < statistics_->rowCount(); ++i) statistics_->removeCellWidget(i, 3);
    statistics_->setRowCount(rows);
    const bool same_scenario = shown_statistics_scenario_ == scenario_name_;
    for (int i = 0; i < rows; ++i) {
        const std::size_t at = static_cast<std::size_t>(i);
        const bool unchanged = same_scenario && at < shown_statistics_.size() &&
                               shown_statistics_[at] == want[at] && statistics_->item(i, 0) != nullptr;
        if (!unchanged) fill_statistic_row(i, want[at]);
    }
    shown_statistics_ = want;
    shown_statistics_scenario_ = scenario_name_;
    loading_ = false;
}

void RunDialog::rebuild_overrides() {
    loading_ = true;
    overrides_->clearContents();
    const model::Scenario* s = current_scenario();
    const int rows = s == nullptr ? 0 : static_cast<int>(s->overrides.size());
    overrides_->setRowCount(rows);
    for (int i = 0; i < rows; ++i) {
        const model::Override& o = s->overrides[static_cast<std::size_t>(i)];
        auto* target = read_only(QStringLiteral("%1 %2").arg(kind_word(o.target_kind),
                                                             QString::fromStdString(o.target)));
        target->setData(kTargetKindRole, static_cast<int>(o.target_kind));
        target->setData(kTargetRole, QString::fromStdString(o.target));
        target->setData(kAttrRole, QString::fromStdString(o.attr));
        overrides_->setItem(i, 0, target);
        overrides_->setItem(i, 1, read_only(QString::fromStdString(o.attr)));
        overrides_->setItem(i, 2, read_only(value_text(o.value)));
    }

    loading_ = false;
    rebuild_override_targets();
    refresh_attributes();
}

// The targets a new override can name: every node and every link of the document, by name.
//
// On a campus model that is six thousand combo-box rows, and this function is reached after
// every accepted edit, so it REFILLS NOTHING unless the document's objects have actually moved.
// The comparison is against `shown_targets_`, which holds exactly the item data, and it does not
// build a single string to make it: a per-edit scan of six thousand string compares is tens of
// microseconds where six thousand `addItem` calls are tens of milliseconds.
void RunDialog::rebuild_override_targets() {
    const model::Model& m = host_.model();
    const auto matches = [](const std::string& key, char tag, const std::string& name) {
        return key.size() == name.size() + 2 && key[0] == tag && key[1] == ':' &&
               key.compare(2, name.size(), name) == 0;
    };
    bool same = shown_targets_.size() == m.nodes.size() + m.links.size();
    std::size_t at = 0;
    for (const model::Node& n : m.nodes) {
        if (!same) break;
        same = matches(shown_targets_[at++], 'n', n.name);
    }
    for (const model::Link& l : m.links) {
        if (!same) break;
        same = matches(shown_targets_[at++], 'l', l.name);
    }
    if (same) return;

    loading_ = true;
    const QString kept = override_target_->currentData().toString();
    override_target_->clear();
    shown_targets_.clear();
    shown_targets_.reserve(m.nodes.size() + m.links.size());
    for (const model::Node& n : m.nodes) {
        shown_targets_.push_back("n:" + n.name);
        override_target_->addItem(QStringLiteral("node %1").arg(QString::fromStdString(n.name)),
                                  QString::fromStdString(shown_targets_.back()));
    }
    for (const model::Link& l : m.links) {
        shown_targets_.push_back("l:" + l.name);
        override_target_->addItem(QStringLiteral("link %1").arg(QString::fromStdString(l.name)),
                                  QString::fromStdString(shown_targets_.back()));
    }
    const int index = override_target_->findData(kept);
    if (index >= 0) override_target_->setCurrentIndex(index);
    loading_ = false;
}

void RunDialog::refresh_attributes() {
    const QString target = override_target_->currentData().toString();
    const std::vector<model::AttrDef>* defs = nullptr;
    if (target.size() >= 2) {
        const model::TargetKind kind =
            target.at(0) == QLatin1Char('n') ? model::TargetKind::Node : model::TargetKind::Link;
        defs = attrs_of(host_.model(), kind, target.mid(2).toStdString());
    }
    // THE SAME RULE AS THE TARGET LIST, for the dimension nobody expects: the number of
    // ATTRIBUTES a node model declares. A schema with a couple of thousand promoted tunables -
    // which is an ordinary size for a node model of a real device - is a couple of thousand
    // combo rows, and this is reached after every accepted edit to anything in the document.
    // Measured at 1600 attributes: 5.2 ms per edit refilled, a scan of the names when not.
    const std::string key = target.toStdString();
    bool same = key == shown_attrs_target_;
    if (same) {
        std::size_t at = 0;
        const std::size_t have = shown_attrs_.size();
        if (defs != nullptr) {
            for (const model::AttrDef& d : *defs) {
                if (!overridable(d)) continue;
                if (at >= have || shown_attrs_[at] != d.name) {
                    same = false;
                    break;
                }
                ++at;
            }
        }
        if (same && at != have) same = false;
    }
    if (same) return;

    const QString kept = override_attr_->currentData().toString();
    override_attr_->clear();
    shown_attrs_.clear();
    shown_attrs_target_ = key;
    if (defs == nullptr) return;
    for (const model::AttrDef& d : *defs) {
        if (!overridable(d)) continue;
        QString label = QString::fromStdString(d.name);
        if (!d.units.empty()) label += QStringLiteral(" (%1)").arg(QString::fromStdString(d.units));
        override_attr_->addItem(label, QString::fromStdString(d.name));
        shown_attrs_.push_back(d.name);
    }
    const int index = override_attr_->findData(kept);
    if (index >= 0) override_attr_->setCurrentIndex(index);
}

QString RunDialog::suggested_out_dir() const {
    const std::string path = file_.path();
    if (path.empty()) return QString();
    const std::filesystem::path model_path(path);
    const model::Scenario* s = current_scenario();
    const std::string scenario = s == nullptr ? std::string("run") : s->name;
    const std::filesystem::path base =
        model_path.parent_path() / (model_path.stem().string() + ".results") / scenario;
    // The first `run-NNN` that is not there, so a second run of the same scenario never destroys
    // the first one's results and "replace what is already there" stays a thing the user asks
    // for rather than the default.
    std::error_code ec;
    for (int i = 1; i <= 999; ++i) {
        const std::filesystem::path candidate =
            base / ("run-" + std::string(3 - std::min<std::size_t>(3, std::to_string(i).size()), '0') +
                    std::to_string(i));
        if (!std::filesystem::exists(candidate, ec)) {
            return QString::fromStdString(candidate.string());
        }
    }
    return QString::fromStdString((base / "run-999").string());
}

// --- what the user is shown --------------------------------------------------------------------

void RunDialog::refresh_command() {
    const ui::RunRequest r = request();
    QStringList argv;
    for (const std::string& a : r.command_line()) argv << QString::fromStdString(a);
    command_->setPlainText(argv.join(QLatin1Char(' ')));
}

void RunDialog::refresh_run_state() {
    const bool busy = controller_.busy();
    const bool runnable = current_scenario() != nullptr && !simulator_->text().trimmed().isEmpty();
    run_->setEnabled(!busy && runnable);
    cancel_->setEnabled(busy);
    run_state_->setText(controller_.status_line());
    if (busy) {
        const ui::RunProgress& p = controller_.process().progress();
        if (p.known) {
            progress_->setRange(0, 100);
            progress_->setValue(static_cast<int>(p.fraction * 100.0));
        } else {
            // A busy indicator rather than 0 %: see RunController::status_line.
            progress_->setRange(0, 0);
        }
        return;
    }
    progress_->setRange(0, 100);
    progress_->setValue(controller_.state() == ui::RunState::Finished ? 100 : 0);
}

void RunDialog::say(const QString& message) { status_->setText(message); }

QString RunDialog::status() const { return status_->text(); }

bool RunDialog::submit_and_report(ui::CommandPtr command, const QString& what) {
    const std::string described = command->describe();
    const EditError e = host_.submit(std::move(command));
    if (e == EditError::Ok) {
        say(QStringLiteral("%1.").arg(QString::fromStdString(described)));
        return true;
    }
    report_refusal(e, what);
    return false;
}

// A refused command changes nothing and notifies NOBODY (ui-frame.md 2), so the dialog has to do
// both halves itself: say what was refused, and put its widgets back from the model.
//
// The second half is the one that is easy to leave out, because most widgets here are rebuilt
// from the document anyway. The ones that are not are the ones the user has already changed
// before the command is submitted: a check box in the statistic table carries its own state the
// moment it is clicked, and a line edit holds what was typed into it. Left alone, they show an
// edit the document refused - which is the same lie as a stale modified flag.
void RunDialog::report_refusal(EditError e, const QString& what) {
    // FORGET WHAT THE WIDGETS ARE SHOWING FIRST. The three caches that decide whether a widget
    // needs rebuilding (`shown_statistics_`, `shown_targets_`, `shown_attrs_`) are each a claim
    // about the WIDGETS: "the rows currently show this". A refused edit is the one moment that
    // claim is false while the document has not moved - the user's click already changed the
    // check box, and the command that would have made it true was refused - so a rebuild that
    // trusted the cache would compare the document against itself, find nothing to do, and leave
    // the refused edit on screen.
    //
    // That is exactly the defect the correctness review of this dialog fixed, and leaving these
    // lines out is how merging the two reviews reintroduced it: both branches' suites passed, and
    // the case that caught it is `test_review_fidelity.cpp`, "a refused edit puts the dialog back
    // from the model". The cost of being right here is one rebuild per refusal, which is a
    // keystroke the user got wrong and not a path that runs at speed.
    shown_statistics_.clear();
    shown_statistics_scenario_.clear();
    shown_targets_.clear();
    shown_attrs_target_.clear();
    shown_attrs_.clear();
    // The rebuild second: it does not touch the status line, so the sentence survives it.
    rebuild();
    say(QStringLiteral("%1 was refused: %2").arg(what, QString::fromLatin1(ui::describe(e))));
}

// --- the edits ---------------------------------------------------------------------------------

void RunDialog::commit_seed() {
    if (loading_) return;
    const model::Scenario* s = current_scenario();
    if (s == nullptr) return;
    bool ok = false;
    const qulonglong seed = seed_->text().trimmed().toULongLong(&ok);
    if (!ok) {
        say(QStringLiteral("'%1' is not a seed: it has to be a whole number, and nothing was changed")
                .arg(seed_->text()));
        rebuild_fields();
        return;
    }
    // Nothing in `ui::core` refuses a command that changes nothing (ui-core.md 8.13): it would
    // join the undo stack and mark the document modified, and a dialog that is rebuilt on every
    // notification would then produce one of those per visit. So the comparison is here.
    if (static_cast<std::uint64_t>(seed) == s->seed) {
        // No command - and the FIELD still goes back, because "007" is not what the document
        // holds even though it parses to it. ui-frame.md 4, the same rule the inspector follows
        // and for the same reason: a widget showing a value the document does not hold is a lie
        // whether the difference is in the value or only in how it is spelled.
        rebuild_fields();
        return;
    }
    submit_and_report(std::make_unique<ui::SetScenarioSeed>(s->name, static_cast<std::uint64_t>(seed)),
                      QStringLiteral("the seed"));
}

void RunDialog::commit_duration() {
    if (loading_) return;
    const model::Scenario* s = current_scenario();
    if (s == nullptr) return;
    bool ok = false;
    const double seconds = duration_->text().trimmed().toDouble(&ok);
    if (!ok || !std::isfinite(seconds) || seconds <= 0) {
        say(QStringLiteral("'%1' is not a duration: it has to be a positive number of seconds, and "
                           "nothing was changed")
                .arg(duration_->text()));
        rebuild_fields();
        return;
    }
    const SimTime duration = SimTime::from_seconds(seconds);
    // A positive number of seconds can still be no simulated time at all: time is int64
    // PICOSECONDS (sim/CONTRACT.md) and `from_seconds` rounds to the nearest one, so 1e-13 s is
    // zero picoseconds and `SetScenarioDuration` refuses it. Reporting it here rather than
    // letting the command refuse it is the dialog's own rule - a value that is not a value is
    // not an edit - and it is also the only way the user is told what is actually wrong with a
    // number they can see is positive.
    if (duration.ps() <= 0) {
        say(QStringLiteral("'%1' is less than one picosecond, which is the shortest a run can "
                           "be, and nothing was changed")
                .arg(duration_->text()));
        rebuild_fields();
        return;
    }
    if (duration == s->duration) {
        rebuild_fields();  // as in commit_seed: "0.2000" is not what the document holds
        return;
    }
    submit_and_report(std::make_unique<ui::SetScenarioDuration>(s->name, duration),
                      QStringLiteral("the duration"));
}

void RunDialog::on_statistic_item_changed(QTableWidgetItem* item) {
    if (loading_ || item == nullptr || item->column() != 0) return;
    const model::Scenario* s = current_scenario();
    if (s == nullptr) return;
    const std::string scope = item->data(kScopeRole).toString().toStdString();
    const std::string name = item->data(kStatNameRole).toString().toStdString();
    for (const model::StatSelection& sel : s->statistics) {
        if (sel.scope != scope || sel.name != name) continue;
        model::StatSelection next = sel;
        next.enabled = item->checkState() == Qt::Checked;
        if (next.enabled == sel.enabled) return;
        submit_and_report(std::make_unique<ui::SetStatSelection>(s->name, next),
                          QStringLiteral("the statistic selection"));
        return;
    }
    // The row names a pair the scenario no longer has. A name is the right handle and it is
    // still allowed to resolve to nothing (ui-frame.md 3.1).
    say(QStringLiteral("that statistic selection is no longer in the scenario"));
}

void RunDialog::on_statistic_mode_changed(const QString& scope, const QString& name, int chosen) {
    const model::Scenario* s = current_scenario();
    if (s == nullptr || chosen < 0 || chosen >= static_cast<int>(kModes.size())) return;
    for (const model::StatSelection& sel : s->statistics) {
        if (sel.scope != scope.toStdString() || sel.name != name.toStdString()) continue;
        model::StatSelection next = sel;
        next.mode = kModes[static_cast<std::size_t>(chosen)];
        if (next.mode == sel.mode) return;
        submit_and_report(std::make_unique<ui::SetStatSelection>(s->name, next),
                          QStringLiteral("the statistic mode"));
        return;
    }
    say(QStringLiteral("that statistic selection is no longer in the scenario"));
}

void RunDialog::on_add_scenario() {
    const std::string name = new_scenario_->text().trimmed().toStdString();
    // Seed 1 and a one-second run, both editable in the fields above the moment it exists. A
    // duration has to be positive (the validator refuses zero), so there is no "unset" to start
    // from, and inventing a long one would be inventing an experiment.
    const std::string previous = scenario_name_;
    // Set BEFORE submitting: an accepted command announces itself, and the rebuild that follows
    // selects the scenario this dialog is on by NAME.
    scenario_name_ = name;
    auto command = std::make_unique<ui::AddScenario>(name, 1, SimTime::from_seconds(1.0));
    const std::string described = command->describe();
    const EditError e = host_.submit(std::move(command));
    if (e != EditError::Ok) {
        // The name goes back BEFORE the dialog is put back, because the one it was set to is a
        // name the document does not hold: a rebuild that read it would drop to the first
        // scenario and leave the combo saying one thing and this field another. That is why the
        // refusal is reported here rather than through `submit_and_report`.
        scenario_name_ = previous;
        report_refusal(e, QStringLiteral("adding that scenario"));
        return;
    }
    say(QStringLiteral("%1.").arg(QString::fromStdString(described)));
    new_scenario_->clear();
}

void RunDialog::on_delete_scenario() {
    const model::Scenario* s = current_scenario();
    if (s == nullptr) {
        say(QStringLiteral("there is no scenario to delete"));
        return;
    }
    submit_and_report(std::make_unique<ui::DeleteScenario>(s->name),
                      QStringLiteral("deleting that scenario"));
}

void RunDialog::on_add_statistic() {
    const model::Scenario* s = current_scenario();
    if (s == nullptr) {
        say(QStringLiteral("there is no scenario to record a statistic in"));
        return;
    }
    model::StatSelection sel;
    sel.scope = stat_scope_->text().trimmed().toStdString();
    sel.name = stat_name_->text().trimmed().toStdString();
    sel.mode = model::StatMode::Normal;
    sel.enabled = true;
    // The same rule as the seed and the duration: an edit that changes nothing is not submitted.
    // `SetStatSelection` inserts OR overwrites, so re-adding a row the scenario already holds
    // exactly is accepted by `ui::core` (ui-core.md 8.13) and would mark the document modified
    // and put an undo entry on the stack that undoes nothing.
    for (const model::StatSelection& existing : s->statistics) {
        if (existing == sel) {
            say(QStringLiteral("'%1' on '%2' is already recorded exactly like that, so nothing "
                               "was changed")
                    .arg(QString::fromStdString(sel.name), QString::fromStdString(sel.scope)));
            stat_name_->clear();
            return;
        }
    }
    if (submit_and_report(std::make_unique<ui::SetStatSelection>(s->name, sel),
                          QStringLiteral("recording that statistic"))) {
        stat_name_->clear();
    }
}

void RunDialog::on_remove_statistic() {
    const model::Scenario* s = current_scenario();
    const int row = statistics_->currentRow();
    const QTableWidgetItem* item = row < 0 ? nullptr : statistics_->item(row, 0);
    if (s == nullptr || item == nullptr) {
        say(QStringLiteral("pick a statistic row to remove first"));
        return;
    }
    submit_and_report(std::make_unique<ui::DeleteStatSelection>(
                          s->name, item->data(kScopeRole).toString().toStdString(),
                          item->data(kStatNameRole).toString().toStdString()),
                      QStringLiteral("removing that statistic selection"));
}

void RunDialog::on_add_override() {
    const model::Scenario* s = current_scenario();
    if (s == nullptr) {
        say(QStringLiteral("there is no scenario to override anything in"));
        return;
    }
    const QString target = override_target_->currentData().toString();
    const QString attr = override_attr_->currentData().toString();
    if (target.size() < 2 || attr.isEmpty()) {
        say(QStringLiteral("pick an object and one of its promoted attributes first"));
        return;
    }
    const model::TargetKind kind =
        target.at(0) == QLatin1Char('n') ? model::TargetKind::Node : model::TargetKind::Link;
    const std::string object = target.mid(2).toStdString();
    const std::vector<model::AttrDef>* defs = attrs_of(host_.model(), kind, object);
    const model::AttrDef* def = nullptr;
    if (defs != nullptr) {
        for (const model::AttrDef& d : *defs) {
            if (d.name == attr.toStdString()) def = &d;
        }
    }
    if (def == nullptr) {
        say(QStringLiteral("'%1' is not an attribute of that object's model any more").arg(attr));
        rebuild_overrides();
        return;
    }
    QString why;
    const std::optional<model::Value> value = parse_value(*def, override_value_->text(), &why);
    if (!value) {
        say(why);
        return;
    }
    auto command = kind == model::TargetKind::Node
                       ? ui::AddOverride::node(s->name, object, def->name, *value)
                       : ui::AddOverride::link(s->name, object, def->name, *value);
    submit_and_report(std::make_unique<ui::AddOverride>(std::move(command)),
                      QStringLiteral("that override"));
}

void RunDialog::on_remove_override() {
    const model::Scenario* s = current_scenario();
    const int row = overrides_->currentRow();
    const QTableWidgetItem* item = row < 0 ? nullptr : overrides_->item(row, 0);
    if (s == nullptr || item == nullptr) {
        say(QStringLiteral("pick an override row to remove first"));
        return;
    }
    submit_and_report(
        std::make_unique<ui::DeleteOverride>(
            s->name, static_cast<model::TargetKind>(item->data(kTargetKindRole).toInt()),
            item->data(kTargetRole).toString().toStdString(),
            item->data(kAttrRole).toString().toStdString()),
        QStringLiteral("removing that override"));
}

// --- the run -----------------------------------------------------------------------------------

ui::RunRequest RunDialog::request() const {
    ui::RunRequest r;
    r.exe = simulator_->text().trimmed().toStdString();
    r.model_path = file_.path();
    if (const model::Scenario* s = current_scenario(); s != nullptr) {
        r.scenario = s->name;
        // Explicitly, even though the file carries them: the command line the user is shown then
        // says exactly what will run, in picoseconds, with nothing rounded between the two.
        r.seed = s->seed;
        r.duration = s->duration;
    }
    r.out_dir = out_dir_->text().trimmed().toStdString();
    r.threads = static_cast<unsigned>(threads_->value());
    r.progress = true;
    r.force = force_->isChecked();
    // `stats` is deliberately EMPTY. The statistic selections travel in the saved document and
    // `netmodel::instantiate` applies them (instantiate.cpp requests a vector for every enabled
    // selection), so adding `--stats` here would record series the document does not ask for and
    // two runs of the same saved model would differ by which window started them.
    return r;
}

bool RunDialog::start_run() {
    if (controller_.busy()) {
        say(QStringLiteral("a run is already going; cancel it first"));
        return false;
    }
    if (current_scenario() == nullptr) {
        say(QStringLiteral("this document has no scenario, so there is nothing to run"));
        return false;
    }
    if (simulator_->text().trimmed().isEmpty()) {
        say(QStringLiteral("the simulator was not found: type the path to the `netlab` binary"));
        return false;
    }
    // THE DOCUMENT MUST BE ON DISK, AND IT MUST BE THIS DOCUMENT. `netlab run` reads a file; a
    // run of a file that is one edit behind reports numbers for a network the user is not
    // looking at, and nothing on screen would say so. So saving is not optional and not a
    // warning: it is part of starting a run, and a save that does not happen stops the run.
    if (file_.path().empty() || file_.modified()) {
        if (!file_.save() || file_.path().empty() || file_.modified()) {
            QString why = QStringLiteral(
                "the document has to be saved before it can be run, and it was not");
            if (!file_.cannot_save_reason.empty()) {
                why += QStringLiteral(": %1").arg(QString::fromStdString(file_.cannot_save_reason));
            }
            say(why);
            return false;
        }
        // The save moved the path, so the suggested results directory moves with it. (The
        // `Metadata` notification the save sends has usually done this already; this is the case
        // where the field was empty because the document had no path at all.)
        if (out_dir_->text().isEmpty()) {
            suggested_shown_ = suggested_out_dir();
            out_dir_->setText(suggested_shown_);
        }
    }
    const ui::RunRequest r = request();
    QString error;
    transcript_->clear();
    shown_ = 0;
    elided_seen_ = 0;
    if (!controller_.start(r, &error)) {
        say(QStringLiteral("the run could not be started: %1").arg(error));
        refresh_run_state();
        return false;
    }
    QStringList argv;
    for (const std::string& a : r.command_line()) argv << QString::fromStdString(a);
    say(QStringLiteral("started: %1").arg(argv.join(QLatin1Char(' '))));
    refresh_run_state();
    return true;
}

void RunDialog::on_cancel_clicked() {
    controller_.cancel();
    say(QStringLiteral("stopping the run: it was asked to stop, and will be killed if it does not"));
    refresh_run_state();
}

void RunDialog::on_progressed() {
    const std::string& out = controller_.process().output();
    const std::size_t elided = controller_.process().output_elided();
    if (elided != elided_seen_ || out.size() < shown_) {
        // The transcript dropped its middle, or a new run started: what is on screen is no
        // longer a prefix of what the run has said, so it is replaced rather than appended to.
        transcript_->setPlainText(QString::fromStdString(out));
    } else if (out.size() > shown_) {
        transcript_->moveCursor(QTextCursor::End);
        transcript_->insertPlainText(QString::fromStdString(out.substr(shown_)));
    }
    shown_ = out.size();
    elided_seen_ = elided;
    refresh_run_state();
}

void RunDialog::on_finished() {
    on_progressed();  // the last thing it said, including whatever it said on its way out
    refresh_run_state();
    say(QStringLiteral("%1. Results: %2")
            .arg(controller_.status_line(),
                 controller_.out_dir().isEmpty() ? QStringLiteral("not written") : controller_.out_dir()));
    // The next run of this scenario goes somewhere else, so the one just written is not replaced
    // by accident. Recorded as the suggestion as well, so that a later change of scenario moves
    // it on rather than treating it as a path the user typed.
    suggested_shown_ = suggested_out_dir();
    out_dir_->setText(suggested_shown_);
    Q_EMIT run_finished();
}

}  // namespace netlab::ui::run
