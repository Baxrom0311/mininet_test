#include "netlab/ui/node/node_editor.hpp"

#include <QAction>
#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTableWidget>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <memory>
#include <string_view>
#include <unordered_map>
#include <utility>

#include "netlab/ui/node_model_commands.hpp"

namespace netlab::ui::node {
namespace {

// The kinds, in the order a combo box offers them. It is the enumerator order, which is also
// the order the file format numbers them in, so the index of a row is the kind's value and a
// test that reads `currentIndex` reads something stable.
constexpr model::ModuleKind kKinds[] = {
    model::ModuleKind::Processor,   model::ModuleKind::Queue, model::ModuleKind::Transmitter,
    model::ModuleKind::Receiver,   model::ModuleKind::Generator, model::ModuleKind::Sink,
    model::ModuleKind::Other};

// The value kinds a module attribute can be TYPED. A module's attributes have no schema in this
// format, so there is nothing to look the kind up in and the user says which it is.
constexpr model::ValueKind kScalarKinds[] = {model::ValueKind::Bool, model::ValueKind::Int,
                                             model::ValueKind::Double, model::ValueKind::String};

const char* describe_value_kind(model::ValueKind k) {
    switch (k) {
        case model::ValueKind::Bool: return "boolean";
        case model::ValueKind::Int: return "integer";
        case model::ValueKind::Double: return "number";
        case model::ValueKind::String: return "text";
        case model::ValueKind::Enum: return "symbol";
        case model::ValueKind::List: return "list";
        case model::ValueKind::Compound: return "compound";
    }
    return "unknown";
}

bool is_scalar(model::ValueKind k) {
    return k == model::ValueKind::Bool || k == model::ValueKind::Int ||
           k == model::ValueKind::Double || k == model::ValueKind::String ||
           k == model::ValueKind::Enum;
}

QString value_text(const model::Value& v) {
    switch (v.kind) {
        case model::ValueKind::Bool: return v.b ? QStringLiteral("true") : QStringLiteral("false");
        case model::ValueKind::Int: return QString::number(v.i);
        case model::ValueKind::Double: return QString::number(v.d, 'g', 17);
        case model::ValueKind::String:
        case model::ValueKind::Enum: return QString::fromStdString(v.s);
        case model::ValueKind::List:
            return QStringLiteral("<%1 entries>").arg(v.items.size());
        case model::ValueKind::Compound:
            return QStringLiteral("<%1 fields>").arg(v.fields.size());
    }
    return QString();
}

// Text to a value of a given kind, or nothing when the text is not one.
//
// The rule is the frame's attribute sheet's and is repeated here deliberately rather than
// loosened: text that is not a value of this kind is NOT AN EDIT. No command is submitted and
// the widget goes back to what the document holds. `nan`, `inf` and `-inf` are "not a number of
// this kind" even though `QString::toDouble` parses them, because `model::check_value` requires
// a double to be finite and a NaN in the document leaves it unsaveable (ui-frame.md 4).
std::optional<model::Value> parse_value(model::ValueKind kind, const QString& text) {
    const QString t = text.trimmed();
    switch (kind) {
        case model::ValueKind::Bool: {
            if (t.compare(QStringLiteral("true"), Qt::CaseInsensitive) == 0 || t == QLatin1String("1")) {
                return model::Value::boolean(true);
            }
            if (t.compare(QStringLiteral("false"), Qt::CaseInsensitive) == 0 || t == QLatin1String("0")) {
                return model::Value::boolean(false);
            }
            return std::nullopt;
        }
        case model::ValueKind::Int: {
            bool ok = false;
            const qlonglong n = t.toLongLong(&ok);
            if (!ok) return std::nullopt;
            return model::Value::integer(static_cast<std::int64_t>(n));
        }
        case model::ValueKind::Double: {
            bool ok = false;
            const double d = t.toDouble(&ok);
            if (!ok || !std::isfinite(d)) return std::nullopt;
            return model::Value::real(d);
        }
        case model::ValueKind::String: return model::Value::string(text.toStdString());
        case model::ValueKind::Enum: {
            // An Enum's symbol is a NAME in this file format, not free text: `model::check_value`
            // sends it through `check_name`, so an empty symbol, one over 256 bytes or one
            // carrying a control character leaves the document unsaveable - the same way `nan`
            // does for a double. The rule is therefore the same rule: text that is not a value
            // of this kind is not an edit at all. No command is submitted and the cell goes back
            // to what the document holds.
            const std::string s = text.toStdString();
            if (s.empty() || s.size() > model::kMaxNameLength) return std::nullopt;
            for (const char ch : s) {
                const auto c = static_cast<unsigned char>(ch);
                if (c < 0x20 || c == 0x7f) return std::nullopt;
            }
            return model::Value::enumerated(s);
        }
        case model::ValueKind::List:
        case model::ValueKind::Compound: break;
    }
    return std::nullopt;
}

// Writes one cell, REUSING the item that is already there.
//
// `clearContents()` and a fresh `QTableWidgetItem` per cell is the obvious way and it allocates
// the whole table on every notification: a node model with a thousand modules has a thousand
// connections, which is five thousand items per edit. Measured in the development build, one
// notification on such a node model went from 24 ms to 7 ms by writing into the items instead
// (`sim/docs/ui-node.md` 7.2). The run editor's cost review found the same shape in a table of
// its own, from the other direction - there the leak was cell WIDGETS that `clearContents`
// leaves behind, which is why there are no cell widgets in these two tables at all.
void set_cell(QTableWidget* t, int row, int col, const QString& text, bool editable = false) {
    QTableWidgetItem* item = t->item(row, col);
    if (item == nullptr) {
        item = new QTableWidgetItem(text);
        t->setItem(row, col, item);
    } else if (item->text() != text) {
        item->setText(text);
    }
    const Qt::ItemFlags wanted = editable ? (item->flags() | Qt::ItemIsEditable)
                                          : (item->flags() & ~Qt::ItemIsEditable);
    if (item->flags() != wanted) item->setFlags(wanted);
}

// Whether a list still has exactly the names a combo box was built from, WITHOUT building a
// second list to compare against.
//
// This is the cheap question every refresh asks first, and it was measured: the obvious version
// - build `names_of(...)` and compare the vectors - allocates one string per object on every
// notification, which on a document holding 2000 process models and 2000 packet formats cost
// 10.9 ms per edit for a document nobody had touched the library of. Comparing in place is the
// same answer with no allocation (`sim/docs/ui-node.md` 7.2).
template <typename T>
bool same_names(const std::vector<T>& v, const std::vector<std::string>& shape) {
    if (v.size() != shape.size()) return false;
    for (std::size_t i = 0; i < v.size(); ++i) {
        if (v[i].name != shape[i]) return false;
    }
    return true;
}

template <typename T>
std::vector<std::string> names_of(const std::vector<T>& v) {
    std::vector<std::string> out;
    out.reserve(v.size());
    for (const T& e : v) out.push_back(e.name);
    return out;
}

void fill_combo(QComboBox* box, const std::vector<std::string>& names, bool with_none) {
    const QSignalBlocker block(box);
    const QString was = box->currentText();
    box->clear();
    if (with_none) box->addItem(QStringLiteral("(none)"), QString());
    for (const std::string& n : names) {
        const QString q = QString::fromStdString(n);
        box->addItem(q, q);
    }
    const int at = box->findText(was);
    if (at >= 0) box->setCurrentIndex(at);
}

QToolButton* button_for(QAction* action) {
    auto* b = new QToolButton;
    b->setDefaultAction(action);
    b->setToolButtonStyle(Qt::ToolButtonTextOnly);
    return b;
}

}  // namespace

NodeEditor::NodeEditor(DocumentHost& host, QWidget* parent) : Editor(host, parent) {
    setObjectName(QStringLiteral("node.editor"));

    // --- the actions, built once, in the constructor, as the frame requires --------------
    add_module_ = new QAction(QStringLiteral("Add module"), this);
    add_module_->setObjectName(QStringLiteral("node.add_module"));
    delete_module_ = new QAction(QStringLiteral("Delete module"), this);
    delete_module_->setObjectName(QStringLiteral("node.delete_module"));
    rename_module_ = new QAction(QStringLiteral("Rename module..."), this);
    rename_module_->setObjectName(QStringLiteral("node.rename_module"));
    add_attr_ = new QAction(QStringLiteral("Set attribute"), this);
    add_attr_->setObjectName(QStringLiteral("node.add_attr"));
    clear_attr_ = new QAction(QStringLiteral("Clear attribute"), this);
    clear_attr_->setObjectName(QStringLiteral("node.clear_attr"));
    connect_ = new QAction(QStringLiteral("Connect"), this);
    connect_->setObjectName(QStringLiteral("node.connect"));
    disconnect_ = new QAction(QStringLiteral("Disconnect"), this);
    disconnect_->setObjectName(QStringLiteral("node.disconnect"));
    arrange_ = new QAction(QStringLiteral("Arrange automatically"), this);
    arrange_->setObjectName(QStringLiteral("node.arrange"));
    zoom_in_ = new QAction(QStringLiteral("Zoom in"), this);
    zoom_in_->setObjectName(QStringLiteral("node.zoom_in"));
    zoom_out_ = new QAction(QStringLiteral("Zoom out"), this);
    zoom_out_->setObjectName(QStringLiteral("node.zoom_out"));
    zoom_fit_ = new QAction(QStringLiteral("Zoom to fit"), this);
    zoom_fit_->setObjectName(QStringLiteral("node.zoom_fit"));

    // --- the widgets --------------------------------------------------------------------
    diagram_ = new NodeDiagram(host, this);
    status_ = new QLabel(this);
    status_->setObjectName(QStringLiteral("node.status"));
    status_->setWordWrap(true);

    node_model_box_ = new QComboBox(this);
    node_model_box_->setObjectName(QStringLiteral("node.model"));

    module_caption_ = new QLabel(QStringLiteral("No module selected"), this);
    module_caption_->setObjectName(QStringLiteral("node.module_name"));
    kind_box_ = new QComboBox(this);
    kind_box_->setObjectName(QStringLiteral("node.kind"));
    for (const model::ModuleKind k : kKinds) {
        kind_box_->addItem(QString::fromLatin1(ui::describe(k)), static_cast<int>(k));
    }
    process_box_ = new QComboBox(this);
    process_box_->setObjectName(QStringLiteral("node.process"));

    new_name_ = new QLineEdit(this);
    new_name_->setObjectName(QStringLiteral("node.new_name"));
    new_name_->setPlaceholderText(QStringLiteral("a name, or leave empty for module_1"));
    new_kind_ = new QComboBox(this);
    new_kind_->setObjectName(QStringLiteral("node.new_kind"));
    for (const model::ModuleKind k : kKinds) {
        new_kind_->addItem(QString::fromLatin1(ui::describe(k)), static_cast<int>(k));
    }
    new_process_ = new QComboBox(this);
    new_process_->setObjectName(QStringLiteral("node.new_process"));

    attrs_ = new QTableWidget(0, 3, this);
    attrs_->setObjectName(QStringLiteral("node.attrs"));
    attrs_->setHorizontalHeaderLabels(
        {QStringLiteral("attribute"), QStringLiteral("type"), QStringLiteral("value")});
    attrs_->verticalHeader()->setVisible(false);
    attrs_->setSelectionBehavior(QAbstractItemView::SelectRows);
    attrs_->setSelectionMode(QAbstractItemView::SingleSelection);
    // Not `ResizeToContents`: that mode re-measures every row of the table on every change,
    // which is the quadratic the run editor's cost review found (`sim/docs/ui-run.md` 7.4).
    attrs_->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    attrs_->horizontalHeader()->setStretchLastSection(true);

    attr_name_ = new QLineEdit(this);
    attr_name_->setObjectName(QStringLiteral("node.attr_name"));
    attr_type_ = new QComboBox(this);
    attr_type_->setObjectName(QStringLiteral("node.attr_type"));
    for (const model::ValueKind k : kScalarKinds) {
        attr_type_->addItem(QString::fromLatin1(describe_value_kind(k)), static_cast<int>(k));
    }
    attr_value_ = new QLineEdit(this);
    attr_value_->setObjectName(QStringLiteral("node.attr_value"));

    conns_ = new QTableWidget(0, 5, this);
    conns_->setObjectName(QStringLiteral("node.conns"));
    conns_->setHorizontalHeaderLabels({QStringLiteral("connection"), QStringLiteral("kind"),
                                       QStringLiteral("from"), QStringLiteral("to"),
                                       QStringLiteral("indices / statistics")});
    conns_->verticalHeader()->setVisible(false);
    conns_->setSelectionBehavior(QAbstractItemView::SelectRows);
    conns_->setSelectionMode(QAbstractItemView::SingleSelection);
    conns_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    conns_->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    conns_->horizontalHeader()->setStretchLastSection(true);

    conn_kind_ = new QComboBox(this);
    conn_kind_->setObjectName(QStringLiteral("node.conn_kind"));
    conn_kind_->addItem(QString::fromLatin1(ui::describe(model::ConnKind::Stream)),
                        static_cast<int>(model::ConnKind::Stream));
    conn_kind_->addItem(QString::fromLatin1(ui::describe(model::ConnKind::StatWire)),
                        static_cast<int>(model::ConnKind::StatWire));
    conn_src_ = new QComboBox(this);
    conn_src_->setObjectName(QStringLiteral("node.connect_src"));
    conn_dst_ = new QComboBox(this);
    conn_dst_->setObjectName(QStringLiteral("node.connect_dst"));
    src_index_ = new QSpinBox(this);
    src_index_->setObjectName(QStringLiteral("node.src_index"));
    // The command's own range. A spin box that offered 70000 would be offering an edit that is
    // refused, which is the kind of widget that teaches a user to distrust the tool.
    src_index_->setRange(0, 65535);
    dst_index_ = new QSpinBox(this);
    dst_index_->setObjectName(QStringLiteral("node.dst_index"));
    dst_index_->setRange(0, 65535);
    src_stat_ = new QLineEdit(this);
    src_stat_->setObjectName(QStringLiteral("node.src_stat"));
    dst_stat_ = new QLineEdit(this);
    dst_stat_->setObjectName(QStringLiteral("node.dst_stat"));

    // --- the layout ---------------------------------------------------------------------
    auto* side = new QVBoxLayout;

    auto* which = new QFormLayout;
    which->addRow(QStringLiteral("Node model"), node_model_box_);
    side->addLayout(which);

    auto* module_group = new QGroupBox(QStringLiteral("Selected module"), this);
    auto* module_form = new QFormLayout(module_group);
    module_form->addRow(module_caption_);
    module_form->addRow(QStringLiteral("Kind"), kind_box_);
    module_form->addRow(QStringLiteral("Process model"), process_box_);
    auto* module_buttons = new QHBoxLayout;
    module_buttons->addWidget(button_for(rename_module_));
    module_buttons->addWidget(button_for(delete_module_));
    module_form->addRow(module_buttons);
    side->addWidget(module_group);

    auto* new_group = new QGroupBox(QStringLiteral("New module"), this);
    auto* new_form = new QFormLayout(new_group);
    new_form->addRow(QStringLiteral("Name"), new_name_);
    new_form->addRow(QStringLiteral("Kind"), new_kind_);
    new_form->addRow(QStringLiteral("Process model"), new_process_);
    new_form->addRow(button_for(add_module_));
    side->addWidget(new_group);

    auto* attr_group = new QGroupBox(QStringLiteral("Module attributes"), this);
    auto* attr_box = new QVBoxLayout(attr_group);
    attr_box->addWidget(attrs_);
    auto* attr_form = new QFormLayout;
    attr_form->addRow(QStringLiteral("Name"), attr_name_);
    attr_form->addRow(QStringLiteral("Type"), attr_type_);
    attr_form->addRow(QStringLiteral("Value"), attr_value_);
    attr_box->addLayout(attr_form);
    auto* attr_buttons = new QHBoxLayout;
    attr_buttons->addWidget(button_for(add_attr_));
    attr_buttons->addWidget(button_for(clear_attr_));
    attr_box->addLayout(attr_buttons);
    side->addWidget(attr_group);
    side->addStretch(1);

    auto* conn_group = new QGroupBox(QStringLiteral("Connections"), this);
    auto* conn_box = new QVBoxLayout(conn_group);
    conn_box->addWidget(conns_);
    auto* conn_form = new QFormLayout;
    conn_form->addRow(QStringLiteral("Kind"), conn_kind_);
    conn_form->addRow(QStringLiteral("From"), conn_src_);
    conn_form->addRow(QStringLiteral("To"), conn_dst_);
    conn_form->addRow(QStringLiteral("Output index"), src_index_);
    conn_form->addRow(QStringLiteral("Input index"), dst_index_);
    conn_form->addRow(QStringLiteral("Source statistic"), src_stat_);
    conn_form->addRow(QStringLiteral("Destination statistic"), dst_stat_);
    conn_box->addLayout(conn_form);
    auto* conn_buttons = new QHBoxLayout;
    conn_buttons->addWidget(button_for(connect_));
    conn_buttons->addWidget(button_for(disconnect_));
    conn_box->addLayout(conn_buttons);

    auto* left = new QVBoxLayout;
    left->addWidget(diagram_, 1);
    left->addWidget(status_);

    auto* columns = new QHBoxLayout(this);
    columns->addLayout(left, 3);
    auto* right = new QVBoxLayout;
    right->addLayout(side, 1);
    right->addWidget(conn_group, 1);
    columns->addLayout(right, 2);

    // --- the wiring ---------------------------------------------------------------------
    connect(node_model_box_, &QComboBox::currentIndexChanged, this,
            &NodeEditor::on_node_model_chosen);
    connect(diagram_, &NodeDiagram::pick_changed, this, &NodeEditor::on_pick_changed);
    connect(diagram_, &NodeDiagram::connect_requested, this, &NodeEditor::on_connect_dragged);
    connect(diagram_, &NodeDiagram::rename_requested, this, &NodeEditor::on_rename_module);
    connect(diagram_, &NodeDiagram::status_message, this, &NodeEditor::say);
    connect(kind_box_, &QComboBox::currentIndexChanged, this, &NodeEditor::on_kind_chosen);
    connect(process_box_, &QComboBox::currentIndexChanged, this, &NodeEditor::on_process_chosen);
    connect(add_module_, &QAction::triggered, this, &NodeEditor::on_add_module);
    connect(delete_module_, &QAction::triggered, this, &NodeEditor::on_delete_module);
    connect(rename_module_, &QAction::triggered, this, [this] {
        // The pick is the source of truth, not the caption: a caption is a string a refresh
        // wrote and the pick is the name the view is holding.
        const Pick& p = diagram_->pick();
        on_rename_module(p.kind == PickKind::Module ? QString::fromStdString(p.name) : QString());
    });
    connect(attrs_, &QTableWidget::cellChanged, this, &NodeEditor::on_attribute_edited);
    connect(attrs_, &QTableWidget::itemSelectionChanged, this, [this] {
        if (!updating_) refresh_actions();  // Clear attribute needs a row to clear
    });
    connect(arrange_, &QAction::triggered, this, &NodeEditor::on_arrange);
    connect(add_attr_, &QAction::triggered, this, &NodeEditor::on_add_attribute);
    connect(clear_attr_, &QAction::triggered, this, &NodeEditor::on_clear_attribute);
    connect(connect_, &QAction::triggered, this, &NodeEditor::on_connect);
    connect(disconnect_, &QAction::triggered, this, &NodeEditor::on_disconnect);
    connect(conns_, &QTableWidget::itemSelectionChanged, this,
            &NodeEditor::on_connection_row_chosen);
    connect(conn_kind_, &QComboBox::currentIndexChanged, this, &NodeEditor::on_conn_kind_chosen);
    connect(zoom_in_, &QAction::triggered, diagram_, &NodeDiagram::zoom_in);
    connect(zoom_out_, &QAction::triggered, diagram_, &NodeDiagram::zoom_out);
    connect(zoom_fit_, &QAction::triggered, diagram_, &NodeDiagram::zoom_to_fit);

    name_prompt_ = [this](const QString& current) -> std::optional<QString> {
        bool ok = false;
        const QString text = QInputDialog::getText(this, QStringLiteral("Rename module"),
                                                   QStringLiteral("New name"), QLineEdit::Normal,
                                                   current, &ok);
        if (!ok) return std::nullopt;
        return text;
    };

    rebuild(true);
}

NodeEditor::~NodeEditor() = default;

QList<QAction*> NodeEditor::menu_actions() const {
    return {add_module_, rename_module_, delete_module_, connect_,  disconnect_,
            add_attr_,   clear_attr_,    arrange_,       zoom_in_,  zoom_out_,
            zoom_fit_};
}

QString NodeEditor::status_text() const { return status_->text(); }

std::string NodeEditor::node_model() const { return diagram_->node_model(); }

void NodeEditor::open_node_model(const std::string& name) {
    diagram_->set_node_model(name);
    sync_node_model_box();
    refresh_process_boxes();
    refresh_module_panel();
    refresh_attributes();
    refresh_connections();
    refresh_actions();
}

// --- reading the document ------------------------------------------------------------------

const model::NodeModel* NodeEditor::current() const {
    const std::string& name = diagram_->node_model();
    for (const model::NodeModel& nm : model().node_models) {
        if (nm.name == name) return &nm;
    }
    return nullptr;
}

const model::Module* NodeEditor::selected_module() const {
    const model::NodeModel* nm = current();
    if (nm == nullptr) return nullptr;
    const Pick& p = diagram_->pick();
    if (p.kind != PickKind::Module) return nullptr;
    for (const model::Module& mod : nm->modules) {
        if (mod.name == p.name) return &mod;
    }
    return nullptr;  // a name the document no longer holds: the caller must cope
}

std::size_t NodeEditor::connection_namesakes(const std::string& name) const {
    const model::NodeModel* nm = current();
    if (nm == nullptr) return 0;
    std::size_t n = 0;
    for (const model::Connection& c : nm->connections) {
        if (c.name == name) ++n;
    }
    return n;
}

const model::Connection* NodeEditor::selected_wire() const {
    const model::NodeModel* nm = current();
    if (nm == nullptr) return nullptr;
    const Pick& p = diagram_->pick();
    if (p.kind != PickKind::Wire) return nullptr;
    for (const model::Connection& c : nm->connections) {
        if (c.name == p.name) return &c;
    }
    return nullptr;
}

// --- rebuilding ----------------------------------------------------------------------------

void NodeEditor::document_changed(ChangeScope scope) {
    if (scope == ChangeScope::Metadata) return;  // the file moved, not the model
    rebuild(scope == ChangeScope::Reloaded);
}

void NodeEditor::rebuild(bool reloaded) {
    if (reloaded) {
        diagram_->document_reloaded();
        node_model_shape_.clear();
        process_shape_.clear();
        module_shape_.clear();
        say(QString());
    }
    refresh_node_model_box();
    // A node model may have gone - a `File > Open`, or a later editor deleting one. Fall back
    // to the first one the document has rather than showing a diagram of nothing.
    if (current() == nullptr && !model().node_models.empty()) {
        diagram_->set_node_model(model().node_models.front().name);
    }
    diagram_->rebuild();
    sync_node_model_box();
    refresh_process_boxes();
    refresh_module_panel();
    refresh_attributes();
    refresh_connections();
    refresh_actions();
}

void NodeEditor::sync_node_model_box() {
    const bool was = updating_;
    updating_ = true;
    const int at = node_model_box_->findText(QString::fromStdString(diagram_->node_model()));
    if (at >= 0) node_model_box_->setCurrentIndex(at);
    updating_ = was;
}

void NodeEditor::refresh_node_model_box() {
    if (same_names(model().node_models, node_model_shape_)) return;  // the cheap question first
    node_model_shape_ = names_of(model().node_models);
    const bool was = updating_;
    updating_ = true;
    fill_combo(node_model_box_, node_model_shape_, false);
    updating_ = was;
}

void NodeEditor::refresh_process_boxes() {
    if (same_names(model().process_models, process_shape_)) return;  // the cheap question first
    process_shape_ = names_of(model().process_models);
    const std::vector<std::string>& names = process_shape_;
    const bool was = updating_;
    updating_ = true;
    // BOTH combos, here and nowhere else. A combo of every process model in an opened library
    // rebuilt on each of the thousands of edits a user makes inside one node model is the
    // shape of cost the run editor's review measured at 638 ms (`sim/docs/ui-run.md` 7.4).
    fill_combo(new_process_, names, true);
    fill_combo(process_box_, names, true);
    updating_ = was;
}

void NodeEditor::refresh_module_panel() {
    const bool was = updating_;
    updating_ = true;
    const model::Module* mod = selected_module();
    const model::NodeModel* nm = current();

    // The module combos for the connect form, rebuilt only when the module list changes - and
    // the question asked without building a list to ask it with. A node model with a thousand
    // modules is one a generator wrote, and `names_of` on every notification is a thousand
    // string allocations per edit.
    const bool modules_moved = nm == nullptr ? !module_shape_.empty()
                                             : !same_names(nm->modules, module_shape_);
    if (modules_moved) {
        module_shape_ = nm == nullptr ? std::vector<std::string>{} : names_of(nm->modules);
        fill_combo(conn_src_, module_shape_, false);
        fill_combo(conn_dst_, module_shape_, false);
    }

    if (mod == nullptr) {
        module_caption_->setText(QStringLiteral("No module selected"));
        kind_box_->setEnabled(false);
        process_box_->setEnabled(false);
        // NOT cleared: the list of process models is what `refresh_process_boxes` filled, and
        // emptying it here would make its shape check wrong on the next refresh.
        if (process_box_->count() > 0) process_box_->setCurrentIndex(0);
        updating_ = was;
        return;
    }
    QString caption = QStringLiteral("%1 (%2)")
                          .arg(QString::fromStdString(mod->name),
                               QString::fromLatin1(ui::describe(mod->kind)));
    kind_box_->setEnabled(true);
    const int kind_row = kind_box_->findData(static_cast<int>(mod->kind));
    if (kind_row >= 0) kind_box_->setCurrentIndex(kind_row);

    // A module may name a process model the document does not have: `SetProcessModel` refuses
    // an unknown name, so it can only come from a file - and a file written by another tool is
    // exactly where it comes from. Clamping that to row 0 would read as `(none)`, which is a
    // different document from the one on disk and the one `why_kind_refused` then quotes back
    // at the user. -1 shows nothing instead, and the caption says what is missing.
    const int at = process_box_->findText(QString::fromStdString(mod->process_model));
    process_box_->setCurrentIndex(mod->process_model.empty() ? 0 : at);
    if (at < 0 && !mod->process_model.empty()) {
        caption += QStringLiteral(" — runs '%1', which is not a process model of this document")
                       .arg(QString::fromStdString(mod->process_model));
    }
    module_caption_->setText(caption);
    // Only the kinds that may hold one. The command refuses the rest, and a combo box that
    // offers an edit which is always refused is a combo box the user learns to ignore.
    const bool may = mod->kind == model::ModuleKind::Processor ||
                     mod->kind == model::ModuleKind::Queue ||
                     mod->kind == model::ModuleKind::Generator;
    process_box_->setEnabled(may);
    updating_ = was;
}

void NodeEditor::refresh_attributes() {
    const bool was = updating_;
    updating_ = true;
    const model::Module* mod = selected_module();
    attrs_->setRowCount(mod == nullptr ? 0 : static_cast<int>(mod->attrs.size()));
    if (mod != nullptr) {
        for (int row = 0; row < static_cast<int>(mod->attrs.size()); ++row) {
            const model::NamedValue& nv = mod->attrs[static_cast<std::size_t>(row)];
            set_cell(attrs_, row, 0, QString::fromStdString(nv.name));
            set_cell(attrs_, row, 1, QString::fromLatin1(describe_value_kind(nv.value.kind)));
            // A list or a compound is edited by the kind of tree the frame's inspector is, and
            // there is no schema here to build one from: it is shown and not offered.
            set_cell(attrs_, row, 2, value_text(nv.value), is_scalar(nv.value.kind));
        }
    }
    updating_ = was;
}

void NodeEditor::refresh_connections() {
    const bool was = updating_;
    updating_ = true;
    const model::NodeModel* nm = current();
    conns_->setRowCount(nm == nullptr ? 0 : static_cast<int>(nm->connections.size()));
    if (nm != nullptr) {
        for (int row = 0; row < static_cast<int>(nm->connections.size()); ++row) {
            const model::Connection& c = nm->connections[static_cast<std::size_t>(row)];
            set_cell(conns_, row, 0, QString::fromStdString(c.name));
            set_cell(conns_, row, 1, QString::fromLatin1(ui::describe(c.kind)));
            set_cell(conns_, row, 2, QString::fromStdString(c.src_module));
            set_cell(conns_, row, 3, QString::fromStdString(c.dst_module));
            // The two kinds say different things here, because they ARE different things: a
            // stream carries two indices and a statistic wire carries two statistic names.
            const QString detail =
                c.kind == model::ConnKind::Stream
                    ? QStringLiteral("%1 → %2").arg(c.src_index).arg(c.dst_index)
                    : QStringLiteral("%1 → %2")
                          .arg(QString::fromStdString(c.src_stat),
                               QString::fromStdString(c.dst_stat));
            set_cell(conns_, row, 4, detail);
        }
    }
    updating_ = was;
    follow_pick_in_connections();
}

void NodeEditor::follow_pick_in_connections() {
    // Moving the HIGHLIGHT, and nothing else. This used to be the tail of `refresh_connections`
    // and was therefore reached only by rewriting every cell of the table, which is what a
    // selection change paid for: on a node model with 4000 connections one click cost 15 ms of
    // table writes alone, and not one cell of the 20 000 it wrote had changed - a connection's
    // row can only change when the DOCUMENT changes, and a pick is not a document change
    // (`sim/docs/ui-node.md` 7.4).
    const bool was = updating_;
    updating_ = true;
    const model::NodeModel* nm = current();
    const Pick& p = diagram_->pick();
    if (nm == nullptr || p.kind != PickKind::Wire) {
        conns_->clearSelection();
        updating_ = was;
        return;
    }
    // The table is filled in `connections` order, so the row is the index - found by comparing
    // std::strings rather than by building a QString per row, and only while the two agree. They
    // disagree for the moment between `set_node_model` (which drops the pick and emits) and the
    // refill that follows it, and then there is nothing to highlight anyway.
    if (conns_->rowCount() == static_cast<int>(nm->connections.size())) {
        for (std::size_t i = 0; i < nm->connections.size(); ++i) {
            if (nm->connections[i].name == p.name) {
                conns_->selectRow(static_cast<int>(i));
                updating_ = was;
                return;
            }
        }
    }
    conns_->clearSelection();
    updating_ = was;
}

void NodeEditor::refresh_actions() {
    const model::NodeModel* nm = current();
    const model::Module* mod = selected_module();
    const bool stat = conn_kind_->currentData().toInt() ==
                      static_cast<int>(model::ConnKind::StatWire);
    add_module_->setEnabled(nm != nullptr);
    delete_module_->setEnabled(mod != nullptr);
    rename_module_->setEnabled(mod != nullptr);
    add_attr_->setEnabled(mod != nullptr);
    clear_attr_->setEnabled(mod != nullptr && attrs_->currentRow() >= 0);
    connect_->setEnabled(nm != nullptr && nm->modules.size() >= 1);
    disconnect_->setEnabled(selected_wire() != nullptr);
    arrange_->setEnabled(nm != nullptr && !nm->modules.empty());
    // A statistic wire has no indices and a stream has no statistic names: the command refuses
    // the other combination outright, so the fields that cannot apply are switched off rather
    // than quietly ignored.
    src_index_->setEnabled(!stat);
    dst_index_->setEnabled(!stat);
    src_stat_->setEnabled(stat);
    dst_stat_->setEnabled(stat);
}

void NodeEditor::say(const QString& text) { status_->setText(text); }

// --- what the user did ---------------------------------------------------------------------

void NodeEditor::on_node_model_chosen() {
    if (updating_) return;
    open_node_model(node_model_box_->currentText().toStdString());
    say(QString());
}

void NodeEditor::on_pick_changed() {
    refresh_module_panel();
    refresh_attributes();
    // The HIGHLIGHT only: the rows themselves cannot have changed, because nothing about the
    // document changed. See `follow_pick_in_connections`.
    follow_pick_in_connections();
    refresh_actions();
    // The shared attribute inspector follows this. A module has no attribute SCHEMA in this
    // format, so the frame's sheet shows nothing for one today (ui-frame.md 8) and the module
    // attributes above are this editor's own; reporting it anyway is what makes the selection
    // mean the same thing in every tab, and what makes the sheet work the day the frame grows
    // a module case.
    Selection s;
    const Pick& p = diagram_->pick();
    if (p.kind == PickKind::Module) {
        s.kind = Selection::Kind::Module;
        s.object = p.name;
        s.container = diagram_->node_model();
    }
    report_selection(s);
}

void NodeEditor::on_kind_chosen() {
    if (updating_) return;
    const model::Module* mod = selected_module();
    if (mod == nullptr) return;
    const auto kind = static_cast<model::ModuleKind>(kind_box_->currentData().toInt());
    if (kind == mod->kind) return;
    // Copied, because the command is about to change the model this pointer is into.
    const model::Module before = *mod;
    const EditError e = submit(std::make_unique<ui::SetModuleKind>(diagram_->node_model(),
                                                                   before.name, kind));
    if (e == EditError::Ok) {
        say(QStringLiteral("%1 is now a %2.")
                .arg(QString::fromStdString(before.name), QString::fromLatin1(ui::describe(kind))));
        return;
    }
    // The host announces nothing when it refuses, so the combo box is still showing a kind the
    // document does not hold. Put it back, and say why in words the user can act on.
    say(why_kind_refused(before, kind));
    refresh_module_panel();
}

void NodeEditor::on_process_chosen() {
    if (updating_) return;
    const model::Module* mod = selected_module();
    if (mod == nullptr) return;
    const std::string wanted = process_box_->currentData().toString().toStdString();
    if (wanted == mod->process_model) return;
    const std::string name = mod->name;
    const EditError e =
        submit(std::make_unique<ui::SetProcessModel>(diagram_->node_model(), name, wanted));
    if (e == EditError::Ok) {
        say(wanted.empty() ? QStringLiteral("%1 runs no process model.")
                                 .arg(QString::fromStdString(name))
                           : QStringLiteral("%1 runs %2.")
                                 .arg(QString::fromStdString(name),
                                      QString::fromStdString(wanted)));
        return;
    }
    if (e == EditError::KindInvalid && wanted.empty()) {
        say(QStringLiteral("A processor must run a process model, so %1's cannot be cleared. "
                           "Change its kind first.")
                .arg(QString::fromStdString(name)));
    } else if (e == EditError::NoSuchObject) {
        say(QStringLiteral("This document has no process model called '%1'.")
                .arg(QString::fromStdString(wanted)));
    } else {
        say(QStringLiteral("Could not set the process model: %1.")
                .arg(QString::fromLatin1(ui::describe(e))));
    }
    refresh_module_panel();
}

void NodeEditor::on_add_module() {
    const model::NodeModel* nm = current();
    if (nm == nullptr) {
        say(QStringLiteral("Choose a node model first."));
        return;
    }
    model::Module mod;
    const QString typed = new_name_->text().trimmed();
    mod.name = typed.isEmpty() ? fresh_module_name() : typed.toStdString();
    mod.kind = static_cast<model::ModuleKind>(new_kind_->currentData().toInt());
    mod.process_model = new_process_->currentData().toString().toStdString();
    const EditError e =
        submit(std::make_unique<ui::AddModule>(diagram_->node_model(), mod));
    if (e == EditError::Ok) {
        new_name_->clear();
        diagram_->set_pick(Pick{PickKind::Module, mod.name});
        say(QStringLiteral("Added %1.").arg(QString::fromStdString(mod.name)));
        return;
    }
    switch (e) {
        case EditError::NameInUse:
            say(QStringLiteral("This node model already has a module called '%1'.")
                    .arg(QString::fromStdString(mod.name)));
            break;
        case EditError::NameInvalid:
            say(QStringLiteral("'%1' is not a name a model file can carry.")
                    .arg(QString::fromStdString(mod.name)));
            break;
        case EditError::KindInvalid:
            say(mod.process_model.empty()
                    ? QStringLiteral("A processor must run a process model. Choose one.")
                    : QStringLiteral("A %1 cannot run a process model.")
                          .arg(QString::fromLatin1(ui::describe(mod.kind))));
            break;
        case EditError::NoSuchObject:
            say(QStringLiteral("This document has no process model called '%1'.")
                    .arg(QString::fromStdString(mod.process_model)));
            break;
        default:
            say(QStringLiteral("Could not add the module: %1.")
                    .arg(QString::fromLatin1(ui::describe(e))));
            break;
    }
}

void NodeEditor::on_delete_module() {
    const model::Module* mod = selected_module();
    if (mod == nullptr) {
        say(QStringLiteral("Select a module first."));
        return;
    }
    const std::string name = mod->name;
    auto command = std::make_unique<ui::DeleteModule>(diagram_->node_model(), name);
    ui::DeleteModule* raw = command.get();
    const EditError e = submit(std::move(command));
    if (e != EditError::Ok) {
        say(QStringLiteral("Could not delete %1: %2.")
                .arg(QString::fromStdString(name), QString::fromLatin1(ui::describe(e))));
        return;
    }
    // What it cost, which the command measured while it was doing it. A delete that silently
    // takes wiring with it is a delete the user will not expect to have to undo.
    const std::size_t wires = raw->connections_removed();
    const std::size_t ports = raw->endpoints_cleared();
    QString text = QStringLiteral("Deleted %1").arg(QString::fromStdString(name));
    if (wires > 0) text += QStringLiteral(", with %1 connection(s)").arg(wires);
    if (ports > 0) text += QStringLiteral(", and cleared %1 link port(s)").arg(ports);
    say(text + QStringLiteral("."));
}

void NodeEditor::on_rename_module(const QString& module) {
    if (module.isEmpty() || !name_prompt_) return;
    // Looked up again: the name came from a widget and the document may have moved since.
    const model::NodeModel* nm = current();
    if (nm == nullptr) return;
    bool exists = false;
    for (const model::Module& mod : nm->modules) {
        if (mod.name == module.toStdString()) { exists = true; break; }
    }
    if (!exists) {
        say(QStringLiteral("'%1' is not a module of this node model any more.").arg(module));
        return;
    }
    const std::optional<QString> wanted = name_prompt_(module);
    if (!wanted.has_value()) return;  // cancelled: not an edit, not an undo entry
    const QString next = wanted->trimmed();
    if (next == module) return;
    auto command = std::make_unique<ui::RenameModule>(diagram_->node_model(), module.toStdString(),
                                                      next.toStdString());
    ui::RenameModule* raw = command.get();
    const EditError e = submit(std::move(command));
    if (e != EditError::Ok) {
        say(e == EditError::NameInUse
                ? QStringLiteral("This node model already has a module called '%1'.").arg(next)
                : QStringLiteral("Could not rename %1: %2.")
                      .arg(module, QString::fromLatin1(ui::describe(e))));
        return;
    }
    // The name MOVED, so everything holding the old one has to be told, this editor included.
    diagram_->set_pick(Pick{PickKind::Module, next.toStdString()});
    QString text = QStringLiteral("Renamed %1 to %2").arg(module, next);
    const std::size_t wires = raw->connections_rewritten();
    const std::size_t ports = raw->endpoints_rewritten();
    if (wires > 0) text += QStringLiteral(", following into %1 connection end(s)").arg(wires);
    if (ports > 0) text += QStringLiteral(" and %1 link port(s)").arg(ports);
    say(text + QStringLiteral("."));
}

void NodeEditor::on_attribute_edited(int row, int column) {
    if (updating_ || column != 2) return;
    const model::Module* mod = selected_module();
    if (mod == nullptr || row < 0 || row >= static_cast<int>(mod->attrs.size())) {
        refresh_attributes();
        return;
    }
    const model::NamedValue& nv = mod->attrs[static_cast<std::size_t>(row)];
    const QString text = attrs_->item(row, column)->text();
    const std::optional<model::Value> value = parse_value(nv.value.kind, text);
    if (!value.has_value()) {
        // Not a value of this kind: not an edit at all. No command, no dialog, and the widget
        // goes back to what the document holds (ui-frame.md 4).
        say(QStringLiteral("'%1' is not a %2.")
                .arg(text, QString::fromLatin1(describe_value_kind(nv.value.kind))));
        refresh_attributes();
        return;
    }
    if (*value == nv.value) {
        // Text that parses to the value already there submits nothing - and the widget is put
        // back as well, so a sheet showing `007` for a document holding `7` cannot happen.
        refresh_attributes();
        return;
    }
    const std::string name = nv.name;
    const std::string module_name = mod->name;
    const EditError e = submit(std::make_unique<ui::SetModuleAttr>(diagram_->node_model(),
                                                                   module_name, name, *value));
    if (e != EditError::Ok) {
        say(QStringLiteral("Could not set %1: %2.")
                .arg(QString::fromStdString(name), QString::fromLatin1(ui::describe(e))));
        refresh_attributes();
        return;
    }
    say(QStringLiteral("Set %1 on %2.")
            .arg(QString::fromStdString(name), QString::fromStdString(module_name)));
}

void NodeEditor::on_add_attribute() {
    const model::Module* mod = selected_module();
    if (mod == nullptr) {
        say(QStringLiteral("Select a module first."));
        return;
    }
    const QString name = attr_name_->text().trimmed();
    if (name.isEmpty()) {
        say(QStringLiteral("Give the attribute a name."));
        return;
    }
    const auto kind = static_cast<model::ValueKind>(attr_type_->currentData().toInt());
    const std::optional<model::Value> value = parse_value(kind, attr_value_->text());
    if (!value.has_value()) {
        say(QStringLiteral("'%1' is not a %2.")
                .arg(attr_value_->text(), QString::fromLatin1(describe_value_kind(kind))));
        return;
    }
    const std::string module_name = mod->name;
    const EditError e = submit(std::make_unique<ui::SetModuleAttr>(
        diagram_->node_model(), module_name, name.toStdString(), *value));
    if (e != EditError::Ok) {
        say(QStringLiteral("Could not set %1: %2.")
                .arg(name, QString::fromLatin1(ui::describe(e))));
        return;
    }
    attr_name_->clear();
    attr_value_->clear();
    say(QStringLiteral("Set %1 on %2.").arg(name, QString::fromStdString(module_name)));
}

void NodeEditor::on_clear_attribute() {
    const model::Module* mod = selected_module();
    const int row = attrs_->currentRow();
    if (mod == nullptr || row < 0 || row >= static_cast<int>(mod->attrs.size())) {
        say(QStringLiteral("Select an attribute first."));
        return;
    }
    const std::string name = mod->attrs[static_cast<std::size_t>(row)].name;
    const std::string module_name = mod->name;
    const EditError e = submit(
        std::make_unique<ui::ClearModuleAttr>(diagram_->node_model(), module_name, name));
    if (e == EditError::Ok) {
        say(QStringLiteral("Cleared %1 on %2.")
                .arg(QString::fromStdString(name), QString::fromStdString(module_name)));
        return;
    }
    // `NothingToDo` is success with nothing to do: the attribute is already unassigned. It is
    // not an error and there is nothing to tell the user (command.hpp says so).
    if (e == EditError::NothingToDo) return;
    say(QStringLiteral("Could not clear %1: %2.")
            .arg(QString::fromStdString(name), QString::fromLatin1(ui::describe(e))));
}

void NodeEditor::on_connect() {
    on_connect_dragged(conn_src_->currentText(), conn_dst_->currentText());
}

void NodeEditor::on_connect_dragged(const QString& src, const QString& dst) {
    const model::NodeModel* nm = current();
    if (nm == nullptr || src.isEmpty() || dst.isEmpty()) {
        say(QStringLiteral("Choose two modules to connect."));
        return;
    }
    // A drag sets the form, so that what was just made is visible in the fields that made it
    // and the next connection starts from there.
    {
        const bool was = updating_;
        updating_ = true;
        const int s = conn_src_->findText(src);
        const int d = conn_dst_->findText(dst);
        if (s >= 0) conn_src_->setCurrentIndex(s);
        if (d >= 0) conn_dst_->setCurrentIndex(d);
        updating_ = was;
    }
    const auto kind = static_cast<model::ConnKind>(conn_kind_->currentData().toInt());
    const std::string name = fresh_connection_name();
    ui::Connect command =
        kind == model::ConnKind::Stream
            ? ui::Connect::stream(diagram_->node_model(), name, src.toStdString(),
                                  src_index_->value(), dst.toStdString(), dst_index_->value())
            : ui::Connect::stat_wire(diagram_->node_model(), name, src.toStdString(),
                                     src_stat_->text().toStdString(), dst.toStdString(),
                                     dst_stat_->text().toStdString());
    const EditError e = submit(std::make_unique<ui::Connect>(std::move(command)));
    if (e == EditError::Ok) {
        diagram_->set_pick(Pick{PickKind::Wire, name});
        say(kind == model::ConnKind::Stream
                ? QStringLiteral("Connected %1 output %2 to %3 input %4.")
                      .arg(src)
                      .arg(src_index_->value())
                      .arg(dst)
                      .arg(dst_index_->value())
                : QStringLiteral("Wired %1's '%2' to %3's '%4'.")
                      .arg(src, src_stat_->text(), dst, dst_stat_->text()));
        return;
    }
    switch (e) {
        case EditError::KindInvalid:
            say(QStringLiteral("A packet stream cannot leave a %1 or enter a %2: a transmitter "
                               "has no output stream and a receiver has no input stream.")
                    .arg(QString::fromLatin1(ui::describe(model::ModuleKind::Transmitter)),
                         QString::fromLatin1(ui::describe(model::ModuleKind::Receiver))));
            break;
        case EditError::InUse:
            say(QStringLiteral("Output %1 of %2 is already connected. One output stream feeds "
                               "one input stream.")
                    .arg(src_index_->value())
                    .arg(src));
            break;
        case EditError::ValueInvalid:
            say(kind == model::ConnKind::Stream
                    ? QStringLiteral("A packet stream carries no statistic names.")
                    : QStringLiteral("A statistic wire needs both statistic names."));
            break;
        case EditError::IndexOutOfRange:
            say(QStringLiteral("A stream index must be between 0 and 65535, and a statistic "
                               "wire has no index at all."));
            break;
        case EditError::NoSuchObject:
            say(QStringLiteral("One of '%1' and '%2' is not a module of this node model.")
                    .arg(src, dst));
            break;
        default:
            say(QStringLiteral("Could not connect: %1.")
                    .arg(QString::fromLatin1(ui::describe(e))));
            break;
    }
}

void NodeEditor::on_arrange() {
    const model::NodeModel* nm = current();
    if (nm == nullptr || nm->modules.empty()) {
        say(QStringLiteral("There is nothing to arrange."));
        return;
    }
    const std::size_t count = nm->modules.size();
    auto command = std::make_unique<ui::ArrangeNodeModel>(diagram_->node_model());
    const EditError e = submit(std::move(command));
    if (e == EditError::NothingToDo) {
        say(QStringLiteral("Every module is already where the layout would put it."));
        return;
    }
    if (e != EditError::Ok) {
        say(QStringLiteral("Could not arrange %1: %2.")
                .arg(QString::fromStdString(diagram_->node_model()),
                     QString::fromLatin1(ui::describe(e))));
        return;
    }
    // It throws away work, so it says so, and it says what takes it back. One undo restores
    // every position exactly, including the modules that had none.
    say(QStringLiteral("Arranged %1 modules by kind, replacing the positions they had. Undo "
                       "brings those back.")
            .arg(count));
}

void NodeEditor::on_disconnect() {
    const model::Connection* c = selected_wire();
    if (c == nullptr) {
        say(QStringLiteral("Select a connection first."));
        return;
    }
    const std::string name = c->name;
    // `ui::Disconnect` addresses a connection BY NAME and removes the first one that answers to
    // it. A document the validator refuses can carry two of one name, and then a click on the
    // second row selects the first (which is what the table highlights and the diagram draws
    // selected) and the second cannot be deleted from here at all. The delete still happens -
    // refusing it would leave a document that cannot be saved with no way out of this editor -
    // but it says which one went and that there was more than one.
    const std::size_t many = connection_namesakes(name);
    const EditError e =
        submit(std::make_unique<ui::Disconnect>(diagram_->node_model(), name));
    if (e != EditError::Ok) {
        say(QStringLiteral("Could not disconnect %1: %2.")
                .arg(QString::fromStdString(name), QString::fromLatin1(ui::describe(e))));
        return;
    }
    QString text = QStringLiteral("Disconnected %1.").arg(QString::fromStdString(name));
    if (many > 1) {
        text += QStringLiteral(" %1 connections of this node model were called '%2', which a "
                               "model file cannot carry; the FIRST of them was the one removed.")
                    .arg(many)
                    .arg(QString::fromStdString(name));
    }
    say(text);
}

void NodeEditor::on_connection_row_chosen() {
    if (updating_) return;
    const int row = conns_->currentRow();
    if (row < 0 || conns_->item(row, 0) == nullptr) return;
    diagram_->set_pick(Pick{PickKind::Wire, conns_->item(row, 0)->text().toStdString()});
}

void NodeEditor::on_conn_kind_chosen() {
    if (updating_) return;
    refresh_actions();
}

// --- the refusal that needed words ---------------------------------------------------------

QString NodeEditor::why_kind_refused(const model::Module& mod, model::ModuleKind kind) const {
    const QString name = QString::fromStdString(mod.name);
    const QString wanted = QString::fromLatin1(ui::describe(kind));
    const auto may_have_process = [](model::ModuleKind k) {
        return k == model::ModuleKind::Processor || k == model::ModuleKind::Queue ||
               k == model::ModuleKind::Generator;
    };
    const auto can_source = [](model::ModuleKind k) {
        return k == model::ModuleKind::Receiver || k == model::ModuleKind::Processor ||
               k == model::ModuleKind::Queue || k == model::ModuleKind::Generator;
    };
    const auto can_sink = [](model::ModuleKind k) {
        return k == model::ModuleKind::Transmitter || k == model::ModuleKind::Processor ||
               k == model::ModuleKind::Queue || k == model::ModuleKind::Sink;
    };

    if (!mod.process_model.empty() && !may_have_process(kind)) {
        return QStringLiteral("%1 cannot become a %2 while it runs the process model '%3'. "
                              "Clear its process model first.")
            .arg(name, wanted, QString::fromStdString(mod.process_model));
    }
    if (mod.process_model.empty() && kind == model::ModuleKind::Processor) {
        return QStringLiteral("A processor must run a process model, so %1 cannot become one "
                              "until it has one.")
            .arg(name);
    }
    const model::NodeModel* nm = current();
    if (nm != nullptr) {
        for (const model::Connection& c : nm->connections) {
            if (c.kind != model::ConnKind::Stream) continue;
            if (c.src_module == mod.name && !can_source(kind)) {
                return QStringLiteral("%1 cannot become a %2: the packet stream '%3' leaves it, "
                                      "and a %2 has no output stream. Disconnect it first.")
                    .arg(name, wanted, QString::fromStdString(c.name));
            }
            if (c.dst_module == mod.name && !can_sink(kind)) {
                return QStringLiteral("%1 cannot become a %2: the packet stream '%3' arrives at "
                                      "it, and a %2 has no input stream. Disconnect it first.")
                    .arg(name, wanted, QString::fromStdString(c.name));
            }
        }
        // The last case: a link on the project canvas names this module as its port, which only
        // a transmitter or a receiver may be. The links are in another editor entirely, so the
        // message has to say where to go.
        if (kind != model::ModuleKind::Transmitter && kind != model::ModuleKind::Receiver) {
            // INDEXED, which is the whole point of this block. `ui::SetModuleKind` asks the same
            // question and was given a `detail::ByName<model::Node>` for it by an earlier review
            // ("the cost the robustness review measured at 17.8 ms on 2000 nodes and 4000
            // links"); this explanation of its refusal re-created the linear scan the command no
            // longer has, so the REFUSAL was the expensive half. A link whose node runs a
            // different node model does not return, so the scan runs to the end of the node list
            // for every link that names the module - and a module name shared between two node
            // models is the ordinary case, not a contrived one (`project()` shares `mac`).
            // Measured at 9.9 / 149.5 / 483.3 ms for 250 / 1000 / 2000 nodes with twice as many
            // links: x48.9 over an eight-fold range, which is a quadratic (ui-node.md 7.4).
            //
            // Looked up and never iterated, so it puts no order into anything (sim/CONTRACT.md),
            // and `emplace` keeps the FIRST node of a repeated name, which is the one
            // `detail::find_by_name` and `detail::ByName` both reach.
            std::unordered_map<std::string_view, std::string_view> runs;
            runs.reserve(model().nodes.size() * 2);
            for (const model::Node& n : model().nodes) {
                runs.emplace(std::string_view(n.name), std::string_view(n.node_model));
            }
            for (const model::Link& l : model().links) {
                const bool a_hit = l.a_module == mod.name;
                const bool b_hit = l.b_module == mod.name;
                if (!a_hit && !b_hit) continue;
                const std::string& node = a_hit ? l.a : l.b;
                const auto at = runs.find(std::string_view(node));
                if (at == runs.end() || at->second != nm->name) continue;
                return QStringLiteral("%1 cannot become a %2: the link '%3' uses it as the "
                                      "port at node '%4', and only a transmitter or a "
                                      "receiver may be a link's port.")
                    .arg(name, wanted, QString::fromStdString(l.name),
                         QString::fromStdString(node));
            }
        }
    }
    return QStringLiteral("%1 cannot become a %2.").arg(name, wanted);
}

// --- fresh names ---------------------------------------------------------------------------

namespace {

// The first `<stem>_<n>` that `taken` does not hold. The names are SORTED first rather than
// scanned per candidate: a scan per candidate is quadratic in the number of objects, which for
// a node model built by a generator - and they are, the standard library's models have
// hundreds of modules - is the kind of cost that only shows up on somebody else's file.
std::string first_free(std::vector<std::string> taken, const char* stem) {
    std::sort(taken.begin(), taken.end());
    for (std::size_t i = 1;; ++i) {
        const std::string candidate = std::string(stem) + "_" + std::to_string(i);
        if (!std::binary_search(taken.begin(), taken.end(), candidate)) return candidate;
    }
}

}  // namespace

std::string NodeEditor::fresh_module_name() const {
    const model::NodeModel* nm = current();
    if (nm == nullptr) return "module_1";
    return first_free(names_of(nm->modules), "module");
}

std::string NodeEditor::fresh_connection_name() const {
    const model::NodeModel* nm = current();
    if (nm == nullptr) return "conn_1";
    return first_free(names_of(nm->connections), "conn");
}

}  // namespace netlab::ui::node
