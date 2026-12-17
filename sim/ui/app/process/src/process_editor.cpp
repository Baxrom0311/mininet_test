#include "netlab/ui/process/process_editor.hpp"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSplitter>
#include <QVBoxLayout>
#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <utility>

#include "netlab/ui/fsm_codec.hpp"
#include "netlab/ui/fsm_commands.hpp"
#include "netlab/ui/fsm_layout.hpp"
#include "netlab/ui/process/label_text.hpp"

namespace netlab::ui::proc {
namespace {

// A new transition is UNCONDITIONAL, and that is a decision rather than a default. It is the one
// condition that makes the machine runnable the moment the arrow is drawn - the engine fails a
// state with no transition it can take - and because `ui::AddTransition` appends, an appended
// transition is evaluated LAST, so it cannot change what any existing transition does. What it
// can do is sit after another unconditional one and be dead on arrival; the diagram says so
// immediately, in dashes, rather than refusing the gesture.
constexpr const char* kNewCondition = "";

// How many rows of ONE STATE'S evaluation order the panel shows before it shows a window of it
// instead. See `refresh_panels`: the same number and the same reason as the warning cap below.
constexpr std::size_t kMaxOrderRows = 200;

// How many warnings the list shows before it starts counting instead. See `refresh_warnings`.
constexpr std::size_t kMaxWarningRows = 200;

// A name from the document, quoted, for a status line or a note. `label_of` and not
// `QString::fromStdString` because a state name in a state table is a `String` and the format
// bounds no `String`'s length - only `check_name` does, and that does not apply here.
QString named(const std::string& s) { return QStringLiteral("'") + label_of(s) + QStringLiteral("'"); }

}  // namespace

ProcessEditor::ProcessEditor(DocumentHost& host, QWidget* parent) : Editor(host, parent) {
    setObjectName(QStringLiteral("process.editor"));

    // --- the actions, built once, in the constructor, as the frame's contract requires -----
    const auto add_action = [this](const QString& text, const QString& name,
                                   const QKeySequence& key, auto slot) {
        auto* a = new QAction(text, this);
        a->setObjectName(name);
        if (!key.isEmpty()) a->setShortcut(key);
        connect(a, &QAction::triggered, this, slot);
        actions_.append(a);
        return a;
    };
    add_action(QStringLiteral("New state"), QStringLiteral("process.new_state"),
               QKeySequence(Qt::Key_Insert), &ProcessEditor::on_add_state);
    add_action(QStringLiteral("Delete"), QStringLiteral("process.delete"), QKeySequence(),
               &ProcessEditor::on_delete);
    add_action(QStringLiteral("Forced / unforced"), QStringLiteral("process.forced"),
               QKeySequence(), &ProcessEditor::on_toggle_forced);
    add_action(QStringLiteral("Start here"), QStringLiteral("process.initial"), QKeySequence(),
               &ProcessEditor::on_start_here);
    add_action(QStringLiteral("Try this transition earlier"), QStringLiteral("process.earlier"),
               QKeySequence(), &ProcessEditor::on_move_earlier);
    add_action(QStringLiteral("Try this transition later"), QStringLiteral("process.later"),
               QKeySequence(), &ProcessEditor::on_move_later);
    add_action(QStringLiteral("Arrange automatically"), QStringLiteral("process.arrange"),
               QKeySequence(), &ProcessEditor::on_arrange);
    // THE CODE BLOCKS, one action each, which is what the reference's own `Code Blocks` menu
    // carries. Four of them belong to what is selected on the diagram and six to the model.
    add_action(QStringLiteral("Edit the enter block..."), QStringLiteral("process.code_enter"),
               QKeySequence(Qt::Key_F2), [this] { open_code_window(CodeBlock::StateEnter); });
    add_action(QStringLiteral("Edit the exit block..."), QStringLiteral("process.code_exit"),
               QKeySequence(), [this] { open_code_window(CodeBlock::StateExit); });
    add_action(QStringLiteral("Edit the condition block..."),
               QStringLiteral("process.code_condition"), QKeySequence(),
               [this] { open_code_window(CodeBlock::TransitionCondition); });
    add_action(QStringLiteral("Edit the executive block..."),
               QStringLiteral("process.code_executive"), QKeySequence(),
               [this] { open_code_window(CodeBlock::TransitionExecutive); });
    add_action(QStringLiteral("Header block..."), QStringLiteral("process.code_header"),
               QKeySequence(), [this] { open_code_window(CodeBlock::Header); });
    add_action(QStringLiteral("State variables..."), QStringLiteral("process.code_state_vars"),
               QKeySequence(), [this] { open_code_window(CodeBlock::StateVars); });
    add_action(QStringLiteral("Temporary variables..."), QStringLiteral("process.code_temp_vars"),
               QKeySequence(), [this] { open_code_window(CodeBlock::TempVars); });
    add_action(QStringLiteral("Function block..."), QStringLiteral("process.code_function"),
               QKeySequence(), [this] { open_code_window(CodeBlock::Function); });
    add_action(QStringLiteral("Diagnostic block..."), QStringLiteral("process.code_diagnostic"),
               QKeySequence(), [this] { open_code_window(CodeBlock::Diagnostic); });
    add_action(QStringLiteral("Termination block..."), QStringLiteral("process.code_termination"),
               QKeySequence(), [this] { open_code_window(CodeBlock::Termination); });
    // COMPILING IS A FIRST-CLASS ACTION, not a side effect of running: the reference carries a
    // `Compile` menu of its own beside `FSM` and `Code Blocks`, and the measurement in section 4b
    // of the authoring design is why - a compile is 1.2 to 1.5 s cold and under a millisecond
    // from the cache, so it is worth doing before it is needed.
    add_action(QStringLiteral("Compile"), QStringLiteral("process.compile"),
               QKeySequence(Qt::Key_F7), [this] { compile_now(); });

    add_action(QStringLiteral("Zoom in"), QStringLiteral("process.zoom_in"), QKeySequence(),
               [this] { diagram_->zoom_in(); });
    add_action(QStringLiteral("Zoom out"), QStringLiteral("process.zoom_out"), QKeySequence(),
               [this] { diagram_->zoom_out(); });
    add_action(QStringLiteral("Zoom 1:1"), QStringLiteral("process.zoom_reset"), QKeySequence(),
               [this] { diagram_->zoom_reset(); });
    add_action(QStringLiteral("Zoom to fit"), QStringLiteral("process.zoom_fit"), QKeySequence(),
               [this] { diagram_->zoom_to_fit(); });

    // --- the widgets, built once and only ever refilled -----------------------------------
    //
    // Nothing in this editor destroys and recreates a widget on an edit. The breadcrumb of the
    // project canvas had to learn that the hard way (ui-canvas.md 3.11): a widget deleted while
    // its own signal is being delivered is a use-after-free that `deleteLater` only postpones.

    chooser_ = new QComboBox(this);
    chooser_->setObjectName(QStringLiteral("process.chooser"));
    connect(chooser_, &QComboBox::currentIndexChanged, this, &ProcessEditor::on_chooser_changed);

    banner_ = new QLabel(this);
    banner_->setObjectName(QStringLiteral("process.banner"));
    banner_->setWordWrap(true);
    banner_->setTextInteractionFlags(Qt::TextSelectableByMouse);

    diagram_ = new FsmDiagram(this);
    connect(diagram_, &FsmDiagram::selection_changed, this, &ProcessEditor::on_diagram_selection);
    connect(diagram_, &FsmDiagram::connect_requested, this, &ProcessEditor::on_connect);
    connect(diagram_, &FsmDiagram::move_requested, this, &ProcessEditor::on_move);
    connect(diagram_, &FsmDiagram::add_state_requested, this, &ProcessEditor::on_add_state);
    connect(diagram_, &FsmDiagram::delete_requested, this, &ProcessEditor::on_delete);
    connect(diagram_, &FsmDiagram::state_activated, this, &ProcessEditor::on_state_activated);
    connect(diagram_, &FsmDiagram::status_message, this, &ProcessEditor::say);

    // The state panel.
    state_box_ = new QGroupBox(QStringLiteral("State"), this);
    name_ = new QLineEdit(state_box_);
    name_->setObjectName(QStringLiteral("process.state_name"));
    connect(name_, &QLineEdit::editingFinished, this, &ProcessEditor::on_name_committed);
    forced_ = new QCheckBox(QStringLiteral("Forced"), state_box_);
    forced_->setObjectName(QStringLiteral("process.forced_box"));
    connect(forced_, &QCheckBox::clicked, this, &ProcessEditor::on_toggle_forced);
    forced_note_ = new QLabel(state_box_);
    forced_note_->setWordWrap(true);
    initial_ = new QPushButton(QStringLiteral("Start here"), state_box_);
    initial_->setObjectName(QStringLiteral("process.initial_button"));
    connect(initial_, &QPushButton::clicked, this, &ProcessEditor::on_start_here);
    enter_ = new CodeEdit(state_box_);
    enter_->setObjectName(QStringLiteral("process.enter"));
    connect(enter_, &CodeEdit::committed, this, &ProcessEditor::on_enter_committed);
    exit_ = new CodeEdit(state_box_);
    exit_->setObjectName(QStringLiteral("process.exit"));
    connect(exit_, &CodeEdit::committed, this, &ProcessEditor::on_exit_committed);
    {
        auto* form = new QFormLayout(state_box_);
        form->addRow(QStringLiteral("Name"), name_);
        form->addRow(QString(), forced_);
        form->addRow(QString(), forced_note_);
        form->addRow(QString(), initial_);
        form->addRow(QStringLiteral("Enter executive"), enter_);
        form->addRow(QStringLiteral("Exit executive"), exit_);
    }

    // The transition panel.
    trans_box_ = new QGroupBox(QStringLiteral("Transition"), this);
    trans_header_ = new QLabel(trans_box_);
    trans_header_->setObjectName(QStringLiteral("process.transition_header"));
    condition_ = new CodeEdit(trans_box_);
    condition_->setObjectName(QStringLiteral("process.condition"));
    connect(condition_, &CodeEdit::committed, this, &ProcessEditor::on_condition_committed);
    condition_note_ = new QLabel(trans_box_);
    condition_note_->setWordWrap(true);
    executive_ = new CodeEdit(trans_box_);
    executive_->setObjectName(QStringLiteral("process.executive"));
    connect(executive_, &CodeEdit::committed, this, &ProcessEditor::on_executive_committed);
    order_ = new QListWidget(trans_box_);
    order_->setObjectName(QStringLiteral("process.order"));
    connect(order_, &QListWidget::itemClicked, this,
            [this](QListWidgetItem* item) { on_order_row(order_->row(item)); });
    earlier_ = new QPushButton(QStringLiteral("Try earlier"), trans_box_);
    earlier_->setObjectName(QStringLiteral("process.earlier_button"));
    connect(earlier_, &QPushButton::clicked, this, &ProcessEditor::on_move_earlier);
    later_ = new QPushButton(QStringLiteral("Try later"), trans_box_);
    later_->setObjectName(QStringLiteral("process.later_button"));
    connect(later_, &QPushButton::clicked, this, &ProcessEditor::on_move_later);
    {
        auto* box = new QVBoxLayout(trans_box_);
        box->addWidget(trans_header_);
        box->addWidget(new QLabel(QStringLiteral("Condition"), trans_box_));
        box->addWidget(condition_);
        box->addWidget(condition_note_);
        box->addWidget(new QLabel(QStringLiteral("Executive"), trans_box_));
        box->addWidget(executive_);
        box->addWidget(new QLabel(QStringLiteral("The engine tries these in this order, out of "
                                                "this state, and takes the first that holds:"),
                                  trans_box_));
        box->addWidget(order_);
        auto* row = new QHBoxLayout;
        row->addWidget(earlier_);
        row->addWidget(later_);
        box->addLayout(row);
    }

    warnings_ = new QListWidget(this);
    warnings_->setObjectName(QStringLiteral("process.warnings"));
    warnings_->setMaximumHeight(110);
    connect(warnings_, &QListWidget::itemClicked, this,
            [this](QListWidgetItem* item) { on_warning_row(warnings_->row(item)); });

    status_ = new QLabel(this);
    status_->setObjectName(QStringLiteral("process.status"));

    auto* side = new QWidget(this);
    auto* side_box = new QVBoxLayout(side);
    side_box->addWidget(state_box_);
    side_box->addWidget(trans_box_);
    side_box->addStretch(1);

    auto* split = new QSplitter(Qt::Horizontal, this);
    split->addWidget(diagram_);
    split->addWidget(side);
    split->setStretchFactor(0, 3);
    split->setStretchFactor(1, 2);

    auto* top = new QHBoxLayout;
    top->addWidget(new QLabel(QStringLiteral("Process model"), this));
    top->addWidget(chooser_, 1);

    auto* outer = new QVBoxLayout(this);
    outer->addLayout(top);
    outer->addWidget(banner_);
    outer->addWidget(split, 1);
    outer->addWidget(warnings_);
    outer->addWidget(status_);

    rebuild(true);
}

ProcessEditor::~ProcessEditor() = default;

QAction* ProcessEditor::action(const QString& object_name) const {
    for (QAction* a : actions_) {
        if (a->objectName() == object_name) return a;
    }
    return nullptr;
}

QString ProcessEditor::banner() const { return banner_->text(); }
QString ProcessEditor::status() const { return status_->text(); }

void ProcessEditor::say(const QString& text) { status_->setText(text); }

// --- the document moved --------------------------------------------------------------------

void ProcessEditor::document_changed(ChangeScope scope) {
    if (scope == ChangeScope::Metadata) return;  // the file moved, not the model
    rebuild(scope == ChangeScope::Reloaded);
}

const model::ProcessModel* ProcessEditor::current() const {
    for (const model::ProcessModel& pm : model().process_models) {
        if (pm.name == pm_) return &pm;
    }
    return nullptr;
}

void ProcessEditor::set_process_model(const std::string& name) {
    if (pm_ == name) return;
    pm_ = name;
    diagram_->clear_selection();
    rebuild(false);
}

void ProcessEditor::on_chooser_changed(int index) {
    if (loading_) return;
    const QString name = chooser_->itemText(index);
    set_process_model(name.toStdString());
}

void ProcessEditor::rebuild(bool reloaded) {
    const bool was_loading = loading_;
    loading_ = true;

    if (reloaded) {
        // The document was REPLACED, so every name this editor is holding belongs to a document
        // that is gone. The frame has already dropped the editor's own selection; the DIAGRAM's
        // has to go too, and that is not the same thing - `set_machine` keeps a selection whose
        // state name is still there, and a new document that happens to use the name `idle`
        // would otherwise open with its own `idle` selected and the panel showing its code as if
        // nothing had happened. A test that opens a different document using the same names is
        // what found this.
        pm_.clear();
        panel_state_.clear();
        panel_has_state_ = false;
        panel_fingerprint_.clear();
        panel_transition_ = 0;
        diagram_->clear_selection();
        // Every open code window belongs to a document that is gone. They are DETACHED rather
        // than closed: closing one would throw away whatever the author had typed in it, and
        // leaving one live would let that text be committed into a different document that
        // happens to use the same state name. See `CodeWindow::set_detached`.
        for (CodeWindow* window : windows_) window->set_detached(true);
        diagnostics_ = DiagnosticSet{};
        diagnostics_pm_.clear();
    }

    // The process model is held by NAME and looked up again: another view can delete one, and an
    // editor left showing a process model that is not there would be editing nothing.
    if (!pm_.empty() && current() == nullptr) {
        pm_.clear();
        diagram_->clear_selection();
    }
    if (pm_.empty() && !model().process_models.empty()) {
        pm_ = model().process_models.front().name;
    }

    // The chooser's rows, refilled only when the names have really changed - a combo box rebuilt
    // on every edit is the shape the run editor's cost review priced at 638 ms.
    bool same = chooser_->count() == static_cast<int>(model().process_models.size());
    if (same) {
        for (int i = 0; i < chooser_->count(); ++i) {
            if (chooser_->itemText(i).toStdString() != model().process_models[static_cast<std::size_t>(i)].name) {
                same = false;
                break;
            }
        }
    }
    if (!same) {
        const QSignalBlocker block(chooser_);
        chooser_->clear();
        for (const model::ProcessModel& pm : model().process_models) {
            chooser_->addItem(QString::fromStdString(pm.name));
        }
    }
    {
        const QSignalBlocker block(chooser_);
        chooser_->setCurrentIndex(chooser_->findText(QString::fromStdString(pm_)));
    }

    const model::ProcessModel* pm = current();
    if (pm == nullptr) {
        diagram_->clear_machine();
        banner_->setText(model().process_models.empty()
                             ? QStringLiteral("This document has no process models. One arrives "
                                              "with a node model placed from a library.")
                             : QString());
    } else {
        // THE DECODER NEVER THROWS AND NEVER PARTIALLY FILLS. On a problem it gives the dotted
        // path of the field it refused, and that path is what the user is shown: a state table a
        // different tool wrote badly opens as a readable complaint, not as an empty machine
        // pretending to be fine. An EMPTY compound is not a problem at all - it is what a freshly
        // created process model holds - and decodes to an empty machine, which is a blank sheet.
        const auto def = ui::decode_fsm(*pm);
        if (def.has_value()) {
            banner_->clear();
            diagram_->set_machine(*def);
        } else {
            diagram_->clear_machine();
            banner_->setText(QStringLiteral("This process model's state table cannot be read: ") +
                             QString::fromStdString(def.error().to_string()));
        }
    }

    follow_transition();
    refresh_panels();
    refresh_warnings();
    refresh_actions();
    refresh_code_windows();
    spread_diagnostics();
    loading_ = was_loading;
}

// A transition is addressed by position, so after an edit the index the panel is loaded for may
// point at a different transition - an undo of a reorder is the ordinary way that happens. The
// fingerprint is what notices: when the transition at that index is not the one the panel was
// showing, this looks for it elsewhere and follows it if there is exactly one, and otherwise lets
// the selection go. Editing a program the user is no longer looking at is the one outcome worth
// going to this trouble to avoid.
void ProcessEditor::follow_transition() {
    const DiagramSelection& sel = diagram_->selection();
    if (sel.kind != DiagramSelection::Kind::Transition) return;
    const process::FsmDef& def = diagram_->machine();
    if (panel_fingerprint_.empty()) return;
    if (sel.transition < def.transitions.size() &&
        fingerprint(def.transitions[sel.transition]) == panel_fingerprint_) {
        return;
    }
    std::size_t found = def.transitions.size();
    std::size_t count = 0;
    for (std::size_t i = 0; i < def.transitions.size(); ++i) {
        if (fingerprint(def.transitions[i]) != panel_fingerprint_) continue;
        found = i;
        ++count;
    }
    if (count == 1) {
        diagram_->select_transition(found);
        return;
    }
    diagram_->clear_selection();
}

std::string ProcessEditor::fingerprint(const process::TransitionDef& t) {
    // Every field of the transition, length-prefixed so that no two different transitions can
    // produce the same string.
    std::string out;
    for (const std::string* part : {&t.from, &t.to, &t.condition, &t.executive, &t.name}) {
        out += std::to_string(part->size());
        out += ':';
        out += *part;
    }
    return out;
}

void ProcessEditor::on_diagram_selection() {
    const DiagramSelection& sel = diagram_->selection();
    if (sel.kind == DiagramSelection::Kind::Transition &&
        sel.transition < diagram_->machine().transitions.size()) {
        panel_fingerprint_ = fingerprint(diagram_->machine().transitions[sel.transition]);
    } else if (sel.kind != DiagramSelection::Kind::Transition) {
        panel_fingerprint_.clear();
    }
    refresh_panels();
    refresh_actions();

    // The shared attribute inspector follows this. A STATE is something the frame's selection can
    // name (`Selection::Kind::State`, with the process model as its container); a transition is
    // not, so selecting one reports nothing rather than reporting something it is not.
    Selection s;
    if (sel.kind == DiagramSelection::Kind::State) {
        s.kind = Selection::Kind::State;
        s.object = sel.state;
        s.container = pm_;
    }
    report_selection(s);
}

void ProcessEditor::refresh_panels() {
    const bool was_loading = loading_;
    loading_ = true;
    const DiagramSelection& sel = diagram_->selection();
    const process::FsmDef& def = diagram_->machine();
    const ui::FsmLayout& l = diagram_->layout();

    const bool is_state = sel.kind == DiagramSelection::Kind::State;
    const bool is_transition = sel.kind == DiagramSelection::Kind::Transition &&
                               sel.transition < def.transitions.size();
    state_box_->setVisible(is_state);
    trans_box_->setVisible(is_transition);

    if (!is_state) panel_has_state_ = false;
    if (is_state) {
        const ui::FsmStateItem* item = l.state(sel.state);
        const process::StateDef* s =
            item == nullptr ? nullptr : &def.states[item->index];
        panel_has_state_ = s != nullptr;
        if (s != nullptr) {
            panel_state_ = s->name;
            name_->setText(QString::fromStdString(s->name));
            forced_->setChecked(s->forced);
            forced_note_->setText(
                s->forced ? QStringLiteral("Runs and leaves in one invocation: nothing waits here.")
                          : QStringLiteral("Blocks in the middle of its code: the next interrupt "
                                           "resumes here."));
            initial_->setEnabled(l.initial != s->name);
            initial_->setText(l.initial == s->name
                                  ? QStringLiteral("The machine starts here")
                                  : QStringLiteral("Start here"));
            enter_->show_text(QString::fromStdString(s->enter_exec));
            exit_->show_text(QString::fromStdString(s->exit_exec));
        }
    }
    if (is_transition) {
        const process::TransitionDef& t = def.transitions[sel.transition];
        const ui::FsmTransitionItem& item = l.transitions[sel.transition];
        panel_transition_ = sel.transition;
        trans_header_->setText(label_of(t.from) + QStringLiteral(" \xE2\x86\x92 ") +
                               label_of(t.to));
        condition_->show_text(QString::fromStdString(t.condition));
        executive_->show_text(QString::fromStdString(t.executive));
        QString note;
        switch (item.role) {
            case ui::FsmRole::Always:
                note = QStringLiteral("No condition: this one always holds, so everything after "
                                      "it out of this state is never evaluated.");
                break;
            case ui::FsmRole::Default:
                note = QStringLiteral("'default' is the fallback: taken only when no other "
                                      "condition out of this state held, whatever its position.");
                break;
            case ui::FsmRole::Ordered:
                note = QStringLiteral("Tried ") + QString::number(static_cast<qulonglong>(item.order)) +
                       QStringLiteral(" of ") +
                       QString::number(static_cast<qulonglong>(item.order_count)) +
                       QStringLiteral(" out of ") + named(t.from) + QStringLiteral(".");
                break;
        }
        if (item.unreachable) {
            note += QStringLiteral("  The engine can never take it: it is dead code.");
        }
        condition_note_->setText(note);

        // The order list: the state's transitions, numbered the way the engine tries them.
        //
        // A WINDOW OF THE ORDER, not the whole of it, when a state has more transitions out of it
        // than anyone could read. `QListWidget` builds and lays out one widget row per item, and
        // eight thousand of them - which a state table another tool wrote can hold, and which the
        // robustness suite already exercises a thousand of - cost 1.6 s of layout in the
        // development build for a list whose purpose is to show where ONE transition sits. The cap
        // is the warning list's, for the warning list's reason, and the window is placed so that
        // the selected transition is always inside it. Every row carries its TRUE position in the
        // engine's order, so a window narrows the view without ever lying about the program.
        order_->clear();
        const std::vector<std::size_t> order = diagram_->order_of(t.from);
        std::size_t first = 0;
        std::size_t rows = order.size();
        if (order.size() > kMaxOrderRows) {
            rows = kMaxOrderRows;
            const auto at = std::find(order.begin(), order.end(), sel.transition);
            if (at != order.end()) {
                const auto position = static_cast<std::size_t>(at - order.begin());
                const std::size_t half = kMaxOrderRows / 2;
                first = position < half ? 0 : std::min(position - half, order.size() - rows);
            }
        }
        const auto say_rest = [this](std::size_t count, const QString& where) {
            // No `Qt::UserRole` on this one: it stands for transitions rather than being one, and
            // `on_order_row` lets go of a row that names none. An unset role reads as zero, which
            // would have selected transition 0.
            auto* row = new QListWidgetItem(
                QStringLiteral("... ") + QString::number(static_cast<qulonglong>(count)) +
                    QStringLiteral(" more tried ") + where + QStringLiteral(", not shown"),
                order_);
            row->setFlags(row->flags() & ~Qt::ItemIsSelectable);
        };
        if (first > 0) say_rest(first, QStringLiteral("earlier"));
        for (std::size_t position = first; position < first + rows; ++position) {
            const std::size_t index = order[position];
            const process::TransitionDef& other = def.transitions[index];
            // `label_of` on both: a row of a list shows one line, and the condition and the
            // target state are document strings of unbounded length. One 2 MB condition in this
            // list cost five seconds to select the transition it belongs to.
            QString text = QString::number(static_cast<qulonglong>(position + 1)) +
                           QStringLiteral(".  ") +
                           (other.condition.empty() ? QStringLiteral("(always)")
                                                    : label_of(other.condition)) +
                           QStringLiteral("  \xE2\x86\x92  ") + label_of(other.to);
            if (l.transitions[index].unreachable) text += QStringLiteral("   [dead]");
            auto* row = new QListWidgetItem(text, order_);
            row->setData(Qt::UserRole, static_cast<qulonglong>(index));
            if (index == sel.transition) order_->setCurrentItem(row);
        }
        if (first + rows < order.size()) {
            say_rest(order.size() - first - rows, QStringLiteral("later"));
        }
        // A `default` transition is listed apart, because it has no position in that order. The
        // engine allows one per state and `ui::AddTransition` refuses a second; a table another
        // tool wrote can hold any number of them, so these are capped as well.
        std::size_t fallbacks = 0;
        for (std::size_t i = 0; i < def.transitions.size(); ++i) {
            if (def.transitions[i].from != t.from) continue;
            if (l.transitions[i].role != ui::FsmRole::Default) continue;
            if (fallbacks++ >= kMaxOrderRows && i != sel.transition) continue;
            auto* row = new QListWidgetItem(
                QStringLiteral("D.  default  \xE2\x86\x92  ") +
                    label_of(def.transitions[i].to) +
                    QStringLiteral("   (the fallback: no position)"),
                order_);
            row->setData(Qt::UserRole, static_cast<qulonglong>(i));
            if (i == sel.transition) order_->setCurrentItem(row);
        }
        const bool ordered = l.transitions[sel.transition].role != ui::FsmRole::Default;
        earlier_->setEnabled(ordered &&
                             ui::reorder_within_state(def, sel.transition, -1).has_value());
        later_->setEnabled(ordered &&
                           ui::reorder_within_state(def, sel.transition, +1).has_value());
    }
    loading_ = was_loading;
}

void ProcessEditor::refresh_warnings() {
    warnings_->clear();
    const std::vector<ui::FsmWarning>& all = diagram_->warnings();
    const std::size_t shown = std::min<std::size_t>(all.size(), kMaxWarningRows);
    for (std::size_t i = 0; i < shown; ++i) {
        const ui::FsmWarning& w = all[i];
        // A warning's text has a state name and a condition built into it, so it is as long as
        // they are.
        auto* row = new QListWidgetItem(label_of(w.text), warnings_);
        row->setData(Qt::UserRole, QString::fromStdString(w.state));
        row->setData(Qt::UserRole + 1, static_cast<qulonglong>(w.transition));
    }
    // A machine written by another tool can be wrong in thousands of places at once - every
    // transition out of one unconditional one is dead, and there can be ten thousand of them.
    // The list says how many it is not showing rather than building a row for each.
    if (all.size() > shown) {
        auto* row = new QListWidgetItem(
            QStringLiteral("... and ") +
                QString::number(static_cast<qulonglong>(all.size() - shown)) +
                QStringLiteral(" more"),
            warnings_);
        row->setData(Qt::UserRole, QString());
        row->setData(Qt::UserRole + 1, static_cast<qulonglong>(ui::FsmWarning::kNone));
    }
    warnings_->setVisible(warnings_->count() > 0);
}

void ProcessEditor::refresh_actions() {
    const DiagramSelection& sel = diagram_->selection();
    const bool have = current() != nullptr && banner_->text().isEmpty();
    const bool state = have && sel.kind == DiagramSelection::Kind::State;
    const bool transition = have && sel.kind == DiagramSelection::Kind::Transition;
    action(QStringLiteral("process.new_state"))->setEnabled(have);
    action(QStringLiteral("process.delete"))->setEnabled(state || transition);
    action(QStringLiteral("process.forced"))->setEnabled(state);
    action(QStringLiteral("process.initial"))->setEnabled(state && initial_->isEnabled());
    action(QStringLiteral("process.earlier"))->setEnabled(transition && earlier_->isEnabled());
    action(QStringLiteral("process.later"))->setEnabled(transition && later_->isEnabled());
    action(QStringLiteral("process.code_enter"))->setEnabled(state);
    action(QStringLiteral("process.code_exit"))->setEnabled(state);
    action(QStringLiteral("process.code_condition"))->setEnabled(transition);
    action(QStringLiteral("process.code_executive"))->setEnabled(transition);
    for (const QString& name :
         {QStringLiteral("process.code_header"), QStringLiteral("process.code_state_vars"),
          QStringLiteral("process.code_temp_vars"), QStringLiteral("process.code_function"),
          QStringLiteral("process.code_diagnostic"), QStringLiteral("process.code_termination"),
          QStringLiteral("process.compile")}) {
        action(name)->setEnabled(have);
    }
}


// --- the author's code, in windows of its own (section 3.6 of model-authoring.md) -----------

std::optional<CodeBlockRef> ProcessEditor::ref_for(CodeBlock block) const {
    if (current() == nullptr || !banner_->text().isEmpty()) return std::nullopt;
    CodeBlockRef ref;
    ref.process_model = pm_;
    ref.block = block;
    if (ui::is_state_block(block)) {
        const DiagramSelection sel = diagram_->selection();
        if (sel.kind != DiagramSelection::Kind::State) return std::nullopt;
        ref.state = sel.state;
        return ref;
    }
    if (ui::is_transition_block(block)) {
        const DiagramSelection sel = diagram_->selection();
        if (sel.kind != DiagramSelection::Kind::Transition) return std::nullopt;
        const process::FsmDef& def = diagram_->machine();
        if (sel.transition >= def.transitions.size()) return std::nullopt;
        ref.transition = sel.transition;
        ref.fingerprint = ui::transition_fingerprint(def.transitions[sel.transition]);
        return ref;
    }
    return ref;
}

CodeWindow* ProcessEditor::code_window(const CodeBlockRef& ref) const {
    for (CodeWindow* w : windows_) {
        if (w->ref().same_block(ref)) return w;
    }
    return nullptr;
}

void ProcessEditor::open_code_window(CodeBlock block) {
    commit_focused_field();  // and THEN read the selection: a commit can move it
    const std::optional<CodeBlockRef> ref = ref_for(block);
    if (!ref.has_value()) {
        say(QStringLiteral("select a state or a transition first, or this model's state table "
                           "cannot be read"));
        return;
    }
    const auto text = ui::read_code_block(model(), *ref);
    if (!text.has_value()) {
        say(QStringLiteral("not opened: ") + label_of(text.error().message));
        return;
    }

    // ALREADY OPEN: the same window, raised, not a second one. Several blocks can be open at
    // once - that is the point of a window per block - but two windows on ONE block would be two
    // undo stacks over one piece of text, and whichever committed last would silently win.
    if (CodeWindow* existing = code_window(*ref); existing != nullptr) {
        existing->set_fingerprint(ref->fingerprint);
        if (!existing->dirty()) existing->show_text(QString::fromStdString(*text));
        existing->show();
        existing->raise();
        existing->activateWindow();
        say(QStringLiteral("already open: ") + label_of(ui::code_block_title(*ref)));
        return;
    }

    auto* window = new CodeWindow(*ref, this);
    connect(window, &CodeWindow::commit_requested, this, &ProcessEditor::on_commit_requested);
    connect(window, &CodeWindow::closed, this, &ProcessEditor::on_code_window_closed);
    window->show_text(QString::fromStdString(*text));
    windows_.append(window);
    window->show();
    window->raise();
    window->activateWindow();
    spread_diagnostics();
    say(QStringLiteral("editing ") + label_of(ui::code_block_title(*ref)));
}

void ProcessEditor::on_commit_requested(netlab::ui::CommitTrigger trigger) {
    auto* window = qobject_cast<CodeWindow*>(sender());
    if (window == nullptr) return;
    // A commit that arrives while the panels are being refilled is a commit nobody asked for:
    // the same rule every field in this editor obeys, and the reason nothing is ever submitted
    // from `document_changed`.
    if (loading_) {
        window->set_commit_accepted(false);
        return;
    }

    if (window->detached()) return;  // the window has already said why
    const std::string text = window->text().toStdString();
    auto command = ui::commit_code_block(model(), window->ref(), text);
    if (!command.has_value()) {
        // COMMITTING INTO A HOLE. The state this window is open on was deleted in the diagram
        // behind it. The text is kept, the window stays open, and the reason names what went.
        window->set_commit_accepted(false);
        window->set_orphaned(true, label_of(command.error().message) +
                                       QStringLiteral(" - this text has not been saved. Put the "
                                                      "state back, or copy the text elsewhere."));
        window->say(QStringLiteral("not applied: ") + label_of(command.error().message));
        say(QStringLiteral("not applied: ") + label_of(command.error().message));
        return;
    }

    const EditError e = submit(std::move(*command));
    last_error_ = e;
    if (e != EditError::Ok && e != EditError::NothingToDo) {
        window->set_commit_accepted(false);
        window->say(QStringLiteral("not applied: ") + QString::fromLatin1(ui::describe(e)));
        say(QStringLiteral("not applied: ") + QString::fromLatin1(ui::describe(e)));
        return;
    }

    window->set_commit_accepted(true);
    window->set_orphaned(false, QString());
    window->mark_committed();
    // The two DECLARATION LIST blocks are stored as one entry per line, so what the document
    // holds is the text with its blank lines dropped (`SetModelBlock`). The window then shows
    // what the document holds, which is this interface's rule for every field - at the cost of
    // the window's undo history for those two blocks, because `show_text` is a load and not an
    // edit. Recorded in sim/docs/ui-process.md rather than hidden.
    if (const auto stored = ui::read_code_block(model(), window->ref());
        stored.has_value() && *stored != window->text().toStdString()) {
        window->show_text(QString::fromStdString(*stored));
    }
    const QString what = label_of(ui::code_block_title(window->ref()));
    if (e == EditError::Ok) {
        window->say(QStringLiteral("applied to the model"));
        say(QStringLiteral("edited ") + what + QStringLiteral(" (") +
            QString::fromLatin1(to_string(trigger).data(),
                                static_cast<int>(to_string(trigger).size())) +
            QStringLiteral(")"));
    } else {
        window->say(QStringLiteral("nothing to apply: the model already holds this"));
    }
}

void ProcessEditor::on_code_window_closed() {
    auto* window = qobject_cast<CodeWindow*>(sender());
    if (window == nullptr) return;
    // Out of the list FIRST, so that nothing - including the `document_changed` the commit this
    // close has just made is about to produce - can reach a window that is on its way out.
    windows_.removeAll(window);
    window->deleteLater();
}

void ProcessEditor::refresh_code_windows() {
    for (CodeWindow* window : windows_) {
        if (window->detached()) continue;  // its document is gone; it is read-only from here on
        CodeBlockRef ref = window->ref();
        // A TRANSITION WINDOW WHOSE ARROW IS STILL THERE IS REBOUND, NOT ORPHANED. Renaming the
        // condition in the panel changes the fingerprint and leaves the arrow exactly where it
        // was; orphaning the window over that would be the editor losing an author's work over a
        // rename. Only for the model being shown, which is where this editor's own edits land.
        if (ui::is_transition_block(ref.block) && ref.process_model == pm_) {
            const process::FsmDef& def = diagram_->machine();
            if (ref.transition < def.transitions.size()) {
                const process::TransitionDef& t = def.transitions[ref.transition];
                const std::string now = ui::transition_fingerprint(t);
                if (now != ref.fingerprint &&
                    ui::transition_arrow(t) == ui::arrow_of_fingerprint(ref.fingerprint)) {
                    window->set_fingerprint(now);
                    ref.fingerprint = now;
                }
            }
        }

        const auto text = ui::read_code_block(model(), ref);
        if (!text.has_value()) {
            window->set_orphaned(true,
                                 label_of(text.error().message) +
                                     QStringLiteral(" - this window still holds its text. Put it "
                                                    "back, or copy the text elsewhere."));
            continue;
        }
        window->set_orphaned(false, QString());
        // A window holding something the document does not is NOT overwritten: the author is
        // typing in it. That is the one place this editor departs from "the widget always shows
        // what the document holds", and it is why the window has its own buffer at all.
        if (window->dirty()) continue;
        if (window->text().toStdString() != *text) {
            window->show_text(QString::fromStdString(*text));
        }
    }
}

// --- compiling, and where a diagnostic lands (section 3.4) ----------------------------------

void ProcessEditor::compile_now() {
    commit_focused_field();
    if (current() == nullptr || !banner_->text().isEmpty()) return;
    // Everything typed and not yet applied goes in FIRST: compiling the document while a window
    // holds the line the author is asking about would answer a question they did not ask.
    for (CodeWindow* window : windows_) {
        if (window->dirty()) window->request_commit(CommitTrigger::Apply);
    }
    if (current() == nullptr) return;  // a commit can change what is there

    say(QStringLiteral("compiling ") + label_of(pm_) + QStringLiteral("..."));
    ui::ModelCompileOptions options;
    const ui::CompileReport report = ui::compile_model_code(model(), pm_, options);
    diagnostics_ = report.diagnostics;
    diagnostics_pm_ = pm_;
    spread_diagnostics();

    QString line = QString::fromStdString(report.headline);
    if (!report.lint.empty()) {
        line += QStringLiteral("; %1 determinism warning(s)").arg(report.lint.size());
    }
    say(line);
}

void ProcessEditor::spread_diagnostics() {
    // A diagnostic belongs to the code that was compiled. Showing one against another process
    // model's diagram, or against a machine that has been edited since, would be worse than
    // showing none: it would mark a state whose code a compiler has never seen.
    if (diagnostics_pm_ != pm_ || diagnostics_.empty()) {
        diagram_->clear_diagnostics();
    } else {
        // Walked from the DIAGNOSTICS and not from the machine, which matters on a large one:
        // asking `worst_for_state` per state is states times diagnostics, and both grow - 2000
        // states against the 500 a compile may report is a million string comparisons on every
        // edit after a compile. This way it is one pass over the transitions to index them by
        // name and one lookup per diagnostic. A mark naming a state the machine no longer has
        // costs nothing: the painter only ever asks about a state it is drawing.
        std::map<std::string, bool, std::less<>> states;
        std::map<std::size_t, bool> transitions;
        const process::FsmDef& def = diagram_->machine();
        std::map<std::string, std::size_t, std::less<>> by_name;
        for (std::size_t i = 0; i < def.transitions.size(); ++i) {
            if (!def.transitions[i].name.empty()) by_name.try_emplace(def.transitions[i].name, i);
        }
        for (const ui::CodeDiagnostic& d : diagnostics_.items()) {
            if (!d.in_author_code) continue;
            const bool error = d.severity >= ui::DiagSeverity::Error;
            if (ui::is_state_block(d.block)) {
                const auto [at, added] = states.try_emplace(d.owner, error);
                if (!added) at->second = at->second || error;
            } else if (ui::is_transition_block(d.block)) {
                const auto found = by_name.find(d.owner);
                if (found == by_name.end()) continue;
                const auto [at, added] = transitions.try_emplace(found->second, error);
                if (!added) at->second = at->second || error;
            }
        }
        diagram_->set_diagnostics(std::move(states), std::move(transitions));
    }

    for (CodeWindow* window : windows_) {
        const CodeBlockRef& ref = window->ref();
        if (ref.process_model != diagnostics_pm_) {
            window->set_diagnostics({});
            continue;
        }
        std::string owner;
        if (ui::is_state_block(ref.block)) {
            owner = ref.state;
        } else if (ui::is_transition_block(ref.block)) {
            const process::FsmDef& def = diagram_->machine();
            if (ref.process_model == pm_ && ref.transition < def.transitions.size()) {
                owner = def.transitions[ref.transition].name;
            }
        }
        window->set_diagnostics(diagnostics_.for_block(ref.block, owner));
    }
}

// --- edits ---------------------------------------------------------------------------------

bool ProcessEditor::send(CommandPtr command, const QString& done) {
    const EditError e = submit(std::move(command));
    last_error_ = e;
    if (e == EditError::Ok) {
        say(done);
        return true;
    }
    if (e == EditError::NothingToDo) return true;  // nothing is wrong and nothing to say
    say(QStringLiteral("not done: ") + QString::fromLatin1(ui::describe(e)));
    return false;
}

bool ProcessEditor::send_transition_edit(CommandPtr command, const process::TransitionDef& after,
                                         const QString& done) {
    // The fingerprint is the editor's answer to "which transition is the panel loaded for", and
    // an edit to the transition's own fields changes it. It has to be the POST-edit one by the
    // time the notification arrives, which is inside `submit`.
    const std::string was = panel_fingerprint_;
    panel_fingerprint_ = fingerprint(after);
    if (send(std::move(command), done)) return true;
    // Refused: the document is exactly as it was, so the panel is loaded for what it was loaded
    // for, and the widget goes back to the document's value.
    panel_fingerprint_ = was;
    refresh_panels();
    return false;
}

void ProcessEditor::commit_focused_field() {
    if (loading_) return;
    QWidget* w = QApplication::focusWidget();
    if (w == nullptr) return;
    if (w != name_ && w != enter_ && w != exit_ && w != condition_ && w != executive_) return;
    // The same route a click on a button takes: losing the focus is what a field's commit means,
    // and the commit slots are the ones that decide whether the text is an edit at all.
    w->clearFocus();
}

std::string ProcessEditor::free_state_name() const {
    std::set<std::string> taken;
    for (const process::StateDef& s : diagram_->machine().states) taken.insert(s.name);
    for (std::size_t i = 1;; ++i) {
        std::string candidate = "st_" + std::to_string(i);
        if (taken.find(candidate) == taken.end()) return candidate;
    }
}

void ProcessEditor::on_add_state() {
    commit_focused_field();
    if (current() == nullptr || !banner_->text().isEmpty()) return;
    const std::string name = free_state_name();
    // A new state is UNFORCED: it blocks, which is the state a user can reason about and the one
    // that cannot turn the machine into a forced loop on its own.
    if (send(std::make_unique<ui::AddState>(pm_, name, false),
             QStringLiteral("added state ") + named(name))) {
        diagram_->select_state(name);
        name_->setFocus();
        name_->selectAll();
    }
}

void ProcessEditor::on_delete() {
    commit_focused_field();  // and THEN read the selection: a commit can move it
    const DiagramSelection sel = diagram_->selection();
    if (sel.kind == DiagramSelection::Kind::State) {
        const bool was_initial = diagram_->layout().initial == sel.state;
        if (!send(std::make_unique<ui::DeleteState>(pm_, sel.state),
                  QStringLiteral("deleted state ") + named(sel.state)) &&
            last_error_ == EditError::InUse && was_initial) {
            // `EditError::InUse` has exactly one cause for a state, and its generic words -
            // "something else still refers to it" - are not it and give the user nothing to act
            // on. Nothing refers to it: it is where the machine STARTS, and `ui::DeleteState`
            // will not choose a new starting state on the user's behalf. So say what it is and
            // what to do. The rule itself stays in the command, where it is tested; this is only
            // the one refusal the view can explain better than a table of error names can.
            // The "not done: " prefix is every refusal's prefix in this editor, so it stays;
            // what follows it is the reason rather than the error's name.
            say(QStringLiteral("not done: ") + named(sel.state) +
                QStringLiteral(" is where the machine starts, so it cannot be deleted while "
                               "other states remain: select another state and press 'Start "
                               "here' first"));
        }
        return;
    }
    if (sel.kind == DiagramSelection::Kind::Transition) {
        panel_fingerprint_.clear();
        send(std::make_unique<ui::DeleteTransition>(pm_, sel.transition),
             QStringLiteral("deleted transition ") +
                 QString::number(static_cast<qulonglong>(sel.transition + 1)));
        diagram_->clear_selection();
    }
}

void ProcessEditor::on_toggle_forced() {
    commit_focused_field();
    const DiagramSelection sel = diagram_->selection();
    if (sel.kind != DiagramSelection::Kind::State) return;
    const ui::FsmStateItem* item = diagram_->layout().state(sel.state);
    if (item == nullptr) return;
    const bool want = !diagram_->machine().states[item->index].forced;
    if (!send(std::make_unique<ui::SetStateForced>(pm_, sel.state, want),
              named(sel.state) + (want ? QStringLiteral(" is now forced: it runs and leaves in "
                                                         "one invocation")
                                        : QStringLiteral(" is now unforced: it blocks")))) {
        // The checkbox is a view of the document and nothing else.
        refresh_panels();
    }
}

void ProcessEditor::on_start_here() {
    commit_focused_field();
    const DiagramSelection sel = diagram_->selection();
    if (sel.kind != DiagramSelection::Kind::State) return;
    send(std::make_unique<ui::SetInitialState>(pm_, sel.state),
         QStringLiteral("the machine now starts in ") + named(sel.state));
}

void ProcessEditor::on_move_earlier() {
    commit_focused_field();
    const DiagramSelection sel = diagram_->selection();
    if (sel.kind != DiagramSelection::Kind::Transition) return;
    const auto to = ui::reorder_within_state(diagram_->machine(), sel.transition, -1);
    if (!to.has_value()) {
        say(QStringLiteral("this transition is already tried first out of its state"));
        return;
    }
    if (send(std::make_unique<ui::ReorderTransition>(pm_, sel.transition, *to),
             QStringLiteral("this transition is tried earlier now"))) {
        diagram_->select_transition(*to);
    }
}

void ProcessEditor::on_move_later() {
    commit_focused_field();
    const DiagramSelection sel = diagram_->selection();
    if (sel.kind != DiagramSelection::Kind::Transition) return;
    const auto to = ui::reorder_within_state(diagram_->machine(), sel.transition, +1);
    if (!to.has_value()) {
        say(QStringLiteral("this transition is already tried last out of its state"));
        return;
    }
    if (send(std::make_unique<ui::ReorderTransition>(pm_, sel.transition, *to),
             QStringLiteral("this transition is tried later now"))) {
        diagram_->select_transition(*to);
    }
}

void ProcessEditor::on_connect(const QString& from, const QString& to) {
    const std::string a = from.toStdString();
    const std::string b = to.toStdString();
    const std::size_t was = diagram_->machine().transitions.size();
    if (send(std::make_unique<ui::AddTransition>(pm_, a, b, kNewCondition),
             QStringLiteral("connected ") + named(a) + QStringLiteral(" to ") + named(b) +
                 QStringLiteral(", with no condition - it is tried last and always holds"))) {
        if (was < diagram_->machine().transitions.size()) diagram_->select_transition(was);
    }
}

void ProcessEditor::on_move(const QString& state, double x, double y, bool continuing) {
    if (pm_.empty()) return;
    auto command = std::make_unique<ui::MoveState>(pm_, state.toStdString(), x, y);
    // THE FIRST command of the gesture goes through `submit` and every later one through
    // `submit_coalescing`, which is what makes a whole drag ONE undo entry - and, here, one
    // previous state table kept rather than one per mouse event. The view is what knows which
    // this is, because only the view knows where the gesture began.
    const EditError e =
        continuing ? submit_coalescing(std::move(command)) : submit(std::move(command));
    last_error_ = e;
    if (e == EditError::Ok || e == EditError::NothingToDo) return;
    // The drag ends rather than reporting the same refusal on every mouse event after it.
    diagram_->move_refused();
    say(QStringLiteral("not moved: ") + QString::fromLatin1(ui::describe(e)));
}

void ProcessEditor::on_arrange() {
    if (pm_.empty() || diagram_->machine().states.empty()) {
        say(QStringLiteral("there is nothing to arrange"));
        return;
    }
    const std::size_t count = diagram_->machine().states.size();
    auto command = std::make_unique<ui::ArrangeFsm>(pm_);
    const EditError e = submit(std::move(command));
    last_error_ = e;
    if (e == EditError::NothingToDo) {
        say(QStringLiteral("every state is already where the layout would put it"));
        return;
    }
    if (e != EditError::Ok) {
        say(QStringLiteral("not arranged: ") + QString::fromLatin1(ui::describe(e)));
        return;
    }
    // It throws away an author's arrangement, so it says so and says what takes it back. One
    // undo restores the previous state table exactly.
    say(QStringLiteral("arranged %1 states from the state the machine starts in outwards, "
                       "replacing the positions they had. Undo brings those back.")
            .arg(count));
}

void ProcessEditor::on_state_activated(const QString& name) {
    diagram_->select_state(name.toStdString());
    name_->setFocus();
    name_->selectAll();
}

void ProcessEditor::on_name_committed() {
    if (loading_) return;
    const DiagramSelection sel = diagram_->selection();
    if (sel.kind != DiagramSelection::Kind::State || !panel_has_state_) return;
    const std::string want = name_->text().toStdString();
    if (want == panel_state_) return;  // not an edit
    if (send(std::make_unique<ui::RenameState>(pm_, panel_state_, want),
             QStringLiteral("renamed to ") + named(want))) {
        diagram_->select_state(want);
    } else {
        // The widget always shows what the document holds.
        refresh_panels();
    }
}

void ProcessEditor::on_enter_committed() {
    if (loading_) return;
    if (!panel_has_state_) return;
    const std::string want = enter_->toPlainText().toStdString();
    if (!send(std::make_unique<ui::SetStateEnterExec>(pm_, panel_state_, want),
              QStringLiteral("enter executive of ") + named(panel_state_) +
                  QStringLiteral(" set"))) {
        refresh_panels();
    }
}

void ProcessEditor::on_exit_committed() {
    if (loading_) return;
    if (!panel_has_state_) return;
    const std::string want = exit_->toPlainText().toStdString();
    if (!send(std::make_unique<ui::SetStateExitExec>(pm_, panel_state_, want),
              QStringLiteral("exit executive of ") + named(panel_state_) +
                  QStringLiteral(" set"))) {
        refresh_panels();
    }
}

void ProcessEditor::on_condition_committed() {
    if (loading_) return;
    const process::FsmDef& def = diagram_->machine();
    if (panel_transition_ >= def.transitions.size()) return;
    const std::string want = condition_->toPlainText().toStdString();
    if (want == def.transitions[panel_transition_].condition) return;  // not an edit
    process::TransitionDef after = def.transitions[panel_transition_];
    after.condition = want;
    send_transition_edit(std::make_unique<ui::SetTransitionCondition>(pm_, panel_transition_, want),
                         after, QStringLiteral("condition set"));
}

void ProcessEditor::on_executive_committed() {
    if (loading_) return;
    const process::FsmDef& def = diagram_->machine();
    if (panel_transition_ >= def.transitions.size()) return;
    const std::string want = executive_->toPlainText().toStdString();
    if (want == def.transitions[panel_transition_].executive) return;
    process::TransitionDef after = def.transitions[panel_transition_];
    after.executive = want;
    send_transition_edit(std::make_unique<ui::SetTransitionExecutive>(pm_, panel_transition_, want),
                         after, QStringLiteral("executive set"));
}

void ProcessEditor::on_order_row(int row) {
    QListWidgetItem* item = order_->item(row);
    if (item == nullptr) return;
    // A row that stands for the transitions the window leaves out names none, and an unset
    // `Qt::UserRole` reads as zero: selecting transition 0 for it would be the list moving the
    // user somewhere they did not ask to go.
    const QVariant which = item->data(Qt::UserRole);
    if (!which.isValid()) return;
    diagram_->select_transition(static_cast<std::size_t>(which.toULongLong()));
}

void ProcessEditor::on_warning_row(int row) {
    QListWidgetItem* item = warnings_->item(row);
    if (item == nullptr) return;
    const auto transition = static_cast<std::size_t>(item->data(Qt::UserRole + 1).toULongLong());
    if (transition < diagram_->machine().transitions.size()) {
        diagram_->select_transition(transition);
        return;
    }
    const std::string state = item->data(Qt::UserRole).toString().toStdString();
    if (!state.empty() && diagram_->layout().state(state) != nullptr) diagram_->select_state(state);
}

}  // namespace netlab::ui::proc
