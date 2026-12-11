#include "netlab/ui/frame/inspector.hpp"

#include <QBrush>
#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QSignalBlocker>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <unordered_map>
#include <utility>

#include "netlab/ui/commands.hpp"

namespace netlab::ui::frame {
namespace {

using model::AttrDef;
using model::NamedValue;
using model::Value;
using model::ValueKind;

constexpr int kDepthLimit = model::kMaxValueDepth;

// How many elements of a list attribute get a row of their own. Nothing in the `.nlm` format or
// in `model::validate` limits a list's length - a twenty-thousand-element list is a valid value
// in a file under a megabyte - and one row, one tree item and one editing widget per element is
// a sheet nobody can read built over minutes nobody will wait. The rest are counted in one row
// that says how many there are, which is the same decision `kDepthLimit` already makes about a
// value that nests too far.
constexpr std::size_t kMaxListRows = 256;

// Hides a widget for as long as the rows are being built, and puts it back exactly as it was.
//
// WHY A SHEET IS BUILT HIDDEN, which is a cost fix and not a cosmetic one. Every editable row
// gets an editing widget of its own through `QTreeWidget::setItemWidget`, and a view that is
// SHOWN re-lays out every editor it is already holding each time another one arrives: the cost
// of building N editable rows is quadratic in N, in Qt's code and not in ours. Measured on
// Qt 6.10.2 at this revision, optimised: 2000 rows took 11.3 s shown and 45 ms built hidden,
// 500 rows 870 ms against 12 ms - and every widget ends up in the same place, which is what the
// throwaway program that measured it checked (2000 of 2000 placed, 0 misplaced). A schema with a
// thousand attributes is not hypothetical; neither is a 256-element list of compounds, which is
// what `kMaxListRows` already allows.
//
// It is hidden and shown inside one call with no event processed in between, so nothing repaints
// in the middle and nothing flickers. What it does cost: if the keyboard focus is inside the
// tree, hiding it moves the focus out - but the rows are destroyed and rebuilt here anyway, so a
// focus inside them was going to move whatever this did.
class BuiltHidden {
public:
    explicit BuiltHidden(QWidget* w) : widget_(w), reshow_(w != nullptr && w->isVisible()) {
        if (reshow_) widget_->setVisible(false);
    }
    ~BuiltHidden() {
        if (reshow_) widget_->setVisible(true);
    }
    BuiltHidden(const BuiltHidden&) = delete;
    BuiltHidden& operator=(const BuiltHidden&) = delete;
    BuiltHidden(BuiltHidden&&) = delete;
    BuiltHidden& operator=(BuiltHidden&&) = delete;

private:
    QWidget* widget_;
    bool reshow_;
};

bool is_container(ValueKind k) { return k == ValueKind::List || k == ValueKind::Compound; }

// The definition of an element of a list. `AttrDef` carries a list's element type in
// `element_kind` and the element's own enum values / compound fields in the SAME members the
// non-list case uses, which is exactly how `model::validate` reads it - `conform` passes the
// list's own definition down to each element - so an element's definition is the list's
// definition with its kind swapped in.
AttrDef element_def(const AttrDef& def) {
    AttrDef e = def;
    e.kind = def.element_kind;
    e.element_kind = ValueKind::Bool;
    // A default on the list is a default for the whole list, not for an element.
    e.has_default = false;
    e.default_value = Value{};
    return e;
}

double clamp_to_range(const AttrDef& def, double v) {
    if (!def.has_range) return v;
    return std::min(std::max(v, def.min), def.max);
}

std::int64_t clamp_int_to_range(const AttrDef& def, std::int64_t v) {
    if (!def.has_range) return v;
    if (static_cast<double>(v) < def.min) {
        const double lo = std::ceil(def.min);
        if (lo <= static_cast<double>(std::numeric_limits<std::int64_t>::min())) {
            return std::numeric_limits<std::int64_t>::min();
        }
        if (lo >= static_cast<double>(std::numeric_limits<std::int64_t>::max())) {
            return std::numeric_limits<std::int64_t>::max();
        }
        return static_cast<std::int64_t>(lo);
    }
    if (static_cast<double>(v) > def.max) {
        const double hi = std::floor(def.max);
        if (hi <= static_cast<double>(std::numeric_limits<std::int64_t>::min())) {
            return std::numeric_limits<std::int64_t>::min();
        }
        if (hi >= static_cast<double>(std::numeric_limits<std::int64_t>::max())) {
            return std::numeric_limits<std::int64_t>::max();
        }
        return static_cast<std::int64_t>(hi);
    }
    return v;
}

// A value of `def`'s type that `model::validate` accepts: the declared default when there is
// one, otherwise the empty value of the kind, with every compound field filled in so that no
// later edit has to insert one. Bounded by `kDepthLimit`, because a broken or hostile schema can
// nest and an unbounded recursion here is a stack overflow rather than a complaint.
Value conforming_value(const AttrDef& def, int depth = 0) {
    if (def.has_default && def.default_value.kind == def.kind) return def.default_value;
    Value v;
    v.kind = def.kind;
    switch (def.kind) {
        case ValueKind::Bool: v.b = false; break;
        case ValueKind::Int: v.i = clamp_int_to_range(def, 0); break;
        case ValueKind::Double: v.d = clamp_to_range(def, 0.0); break;
        case ValueKind::String: break;
        case ValueKind::Enum:
            v.s = def.enum_values.empty() ? std::string{} : def.enum_values.front();
            break;
        case ValueKind::List: break;  // an empty list conforms
        case ValueKind::Compound:
            if (depth >= kDepthLimit) break;
            for (const AttrDef& f : def.fields) {
                v.fields.push_back(NamedValue{f.name, conforming_value(f, depth + 1)});
            }
            break;
    }
    return v;
}

// Reads the value `steps` below `v`. A compound field the object does not assign is not an
// error - the schema's default is what the user should be looking at - so it is filled in.
// nullopt means the document's shape does not admit the path at all, which only a document the
// validator has already rejected can manage.
std::optional<Value> value_at(const Value& v, const AttrDef& def, std::span<const AttrStep> steps,
                              int depth = 0) {
    if (steps.empty()) return v;
    if (depth >= kDepthLimit) return std::nullopt;
    const AttrStep& s = steps.front();
    if (s.is_index) {
        if (def.kind != ValueKind::List || v.kind != ValueKind::List) return std::nullopt;
        if (s.index >= v.items.size()) return std::nullopt;
        const AttrDef ed = element_def(def);
        return value_at(v.items[s.index], ed, steps.subspan(1), depth + 1);
    }
    if (def.kind != ValueKind::Compound || v.kind != ValueKind::Compound) return std::nullopt;
    const AttrDef* fd = nullptr;
    for (const AttrDef& d : def.fields) {
        if (d.name == s.field) { fd = &d; break; }
    }
    if (fd == nullptr) return std::nullopt;
    for (const NamedValue& nv : v.fields) {
        if (nv.name == s.field) return value_at(nv.value, *fd, steps.subspan(1), depth + 1);
    }
    // Not assigned: the schema's default stands in, and the rest of the path is read from it.
    const Value filled = conforming_value(*fd, depth + 1);
    return value_at(filled, *fd, steps.subspan(1), depth + 1);
}

// Writes `leaf` at `steps` below `v`, creating the compound fields the path passes through that
// the object had left to their defaults. False on a structural mismatch or a missing list
// element; `v` is then partially written and must be discarded, which is why the caller works on
// a copy and only submits it on success.
bool set_at(Value& v, const AttrDef& def, std::span<const AttrStep> steps, const Value& leaf,
            int depth = 0) {
    if (steps.empty()) {
        v = leaf;
        return true;
    }
    if (depth >= kDepthLimit) return false;
    const AttrStep& s = steps.front();
    if (s.is_index) {
        if (def.kind != ValueKind::List || v.kind != ValueKind::List) return false;
        if (s.index >= v.items.size()) return false;
        const AttrDef ed = element_def(def);
        return set_at(v.items[s.index], ed, steps.subspan(1), leaf, depth + 1);
    }
    if (def.kind != ValueKind::Compound || v.kind != ValueKind::Compound) return false;
    const AttrDef* fd = nullptr;
    for (const AttrDef& d : def.fields) {
        if (d.name == s.field) { fd = &d; break; }
    }
    if (fd == nullptr) return false;
    for (NamedValue& nv : v.fields) {
        if (nv.name == s.field) return set_at(nv.value, *fd, steps.subspan(1), leaf, depth + 1);
    }
    v.fields.push_back(NamedValue{s.field, conforming_value(*fd, depth + 1)});
    return set_at(v.fields.back().value, *fd, steps.subspan(1), leaf, depth + 1);
}

QString render_value(const Value& v) {
    switch (v.kind) {
        case ValueKind::Bool: return v.b ? QStringLiteral("true") : QStringLiteral("false");
        case ValueKind::Int: return QString::number(static_cast<qlonglong>(v.i));
        case ValueKind::Double: return QString::fromStdString(std::format("{}", v.d));
        case ValueKind::String:
        case ValueKind::Enum: return QString::fromStdString(v.s);
        case ValueKind::List:
            return QStringLiteral("%1 item%2")
                .arg(v.items.size())
                .arg(v.items.size() == 1 ? QString() : QStringLiteral("s"));
        case ValueKind::Compound:
            return QStringLiteral("%1 field%2")
                .arg(v.fields.size())
                .arg(v.fields.size() == 1 ? QString() : QStringLiteral("s"));
    }
    return {};
}

QString kind_label(ValueKind k) {
    switch (k) {
        case ValueKind::Bool: return QStringLiteral("bool");
        case ValueKind::Int: return QStringLiteral("int");
        case ValueKind::Double: return QStringLiteral("double");
        case ValueKind::String: return QStringLiteral("string");
        case ValueKind::Enum: return QStringLiteral("enum");
        case ValueKind::List: return QStringLiteral("list");
        case ValueKind::Compound: return QStringLiteral("compound");
    }
    return {};
}

template <class T>
const T* find_named(const std::vector<T>& v, const std::string& name) {
    for (const T& x : v) {
        if (x.name == name) return &x;
    }
    return nullptr;
}

// The same, given the position the name was at when the row was built. A `SetAttr` appends, so
// the positions of the entries already there do not move and the hint holds; when it does not -
// a `ClearAttr` erased an earlier one, or the document was replaced - the name check fails and
// the scan answers. One comparison instead of one scan per row is the difference between linear
// and quadratic in the size of an attribute interface.
template <class T>
const T* find_named_at(const std::vector<T>& v, const std::string& name, std::size_t hint) {
    if (hint < v.size() && v[hint].name == name) return &v[hint];
    return find_named(v, name);
}

}  // namespace

// ---------------------------------------------------------------------------------------------

AttributeInspector::AttributeInspector(DocumentHost& host, QWidget* parent)
    : QWidget(parent), host_(host) {
    setObjectName(QStringLiteral("inspector"));

    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(0, 0, 0, 0);

    auto* bar = new QHBoxLayout;
    bar->setContentsMargins(2, 2, 2, 2);
    add_button_ = new QToolButton(this);
    add_button_->setObjectName(QStringLiteral("inspector.add_item"));
    add_button_->setText(QStringLiteral("Add item"));
    add_button_->setToolTip(QStringLiteral("Append an element to the selected list attribute"));
    remove_button_ = new QToolButton(this);
    remove_button_->setObjectName(QStringLiteral("inspector.remove_item"));
    remove_button_->setText(QStringLiteral("Remove item"));
    remove_button_->setToolTip(QStringLiteral("Remove the selected list element"));
    bar->addWidget(add_button_);
    bar->addWidget(remove_button_);
    bar->addStretch();
    column->addLayout(bar);

    tree_ = new QTreeWidget(this);
    tree_->setObjectName(QStringLiteral("inspector.tree"));
    tree_->setColumnCount(2);
    tree_->setHeaderLabels({QStringLiteral("Attribute"), QStringLiteral("Value")});
    tree_->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    tree_->setUniformRowHeights(false);
    tree_->setAlternatingRowColors(true);
    column->addWidget(tree_);

    connect(add_button_, &QToolButton::clicked, this, [this] {
        const QString path = current_path();
        // A list element is selected more often than the list itself, and the user means the
        // list it is in, so the element's own path is lifted to its parent's.
        const Row* row = find_row(path);
        if (row != nullptr && !row->is_list) {
            QTreeWidgetItem* parent_item = row->item != nullptr ? row->item->parent() : nullptr;
            for (const Row& r : rows_) {
                if (r.item == parent_item && r.is_list) {
                    append_list_item(r.path);
                    return;
                }
            }
        }
        append_list_item(path);
    });
    connect(remove_button_, &QToolButton::clicked, this, [this] {
        const Row* row = find_row(current_path());
        if (row == nullptr || row->steps.empty() || !row->steps.back().is_index) return;
        QTreeWidgetItem* parent_item = row->item != nullptr ? row->item->parent() : nullptr;
        const std::size_t index = row->steps.back().index;
        for (const Row& r : rows_) {
            if (r.item == parent_item && r.is_list) {
                remove_list_item(r.path, index);
                return;
            }
        }
    });
    connect(tree_, &QTreeWidget::currentItemChanged, this, [this] { sync_buttons(); });

    rebuild();
}

AttributeInspector::~AttributeInspector() = default;

void AttributeInspector::set_target(const Selection& s) {
    target_ = s;
    rebuild();
}

const std::vector<model::NamedValue>* AttributeInspector::target_attrs() const {
    const model::Model& m = host_.model();
    if (target_.kind == Selection::Kind::Node) {
        const model::Node* n = find_named(m.nodes, target_.object);
        return n == nullptr ? nullptr : &n->attrs;
    }
    if (target_.kind == Selection::Kind::Link) {
        const model::Link* l = find_named(m.links, target_.object);
        return l == nullptr ? nullptr : &l->attrs;
    }
    return nullptr;
}

const std::vector<model::AttrDef>* AttributeInspector::target_defs() const {
    const model::Model& m = host_.model();
    if (target_.kind == Selection::Kind::Node) {
        const model::Node* n = find_named(m.nodes, target_.object);
        if (n == nullptr) return nullptr;
        const model::NodeModel* nm = find_named(m.node_models, n->node_model);
        return nm == nullptr ? nullptr : &nm->attributes;
    }
    if (target_.kind == Selection::Kind::Link) {
        const model::Link* l = find_named(m.links, target_.object);
        if (l == nullptr) return nullptr;
        const model::LinkModel* lm = find_named(m.link_models, l->link_model);
        return lm == nullptr ? nullptr : &lm->attributes;
    }
    return nullptr;
}

model::Value AttributeInspector::row_value(const Row& row) const {
    const std::vector<model::AttrDef>* defs = target_defs();
    const std::vector<model::NamedValue>* attrs = target_attrs();
    if (defs == nullptr || attrs == nullptr) return Value{};
    const AttrDef* root_def = find_named_at(*defs, row.root.name, row.root.def_at);
    if (root_def == nullptr) return Value{};
    const NamedValue* assigned = find_named_at(*attrs, row.root.name, row.root.attr_at);
    // Read THROUGH the assignment rather than copying it first. The copy cost one deep copy of
    // the root attribute's whole value per row, which for a list attribute is one copy of the
    // list per element - quadratic, and measurably so: a 20000-element list took seven minutes
    // to put on screen, nearly all of it here.
    if (assigned != nullptr) {
        std::optional<Value> v = value_at(assigned->value, *root_def, row.steps);
        return v.has_value() ? std::move(*v) : Value{};
    }
    const Value root = conforming_value(*root_def);
    std::optional<Value> v = value_at(root, *root_def, row.steps);
    return v.has_value() ? std::move(*v) : Value{};
}

QStringList AttributeInspector::rows() const {
    QStringList out;
    out.reserve(static_cast<qsizetype>(rows_.size()));
    for (const Row& r : rows_) out.push_back(r.path);
    return out;
}

const AttributeInspector::Row* AttributeInspector::find_row(const QString& path) const {
    for (const Row& r : rows_) {
        if (r.path == path) return &r;
    }
    return nullptr;
}

QWidget* AttributeInspector::editor_for(const QString& path) const {
    const Row* r = find_row(path);
    return r == nullptr ? nullptr : r->editor;
}

QString AttributeInspector::current_path() const {
    const QTreeWidgetItem* item = tree_->currentItem();
    if (item == nullptr) return {};
    for (const Row& r : rows_) {
        if (r.item == item) return r.path;
    }
    return {};
}

void AttributeInspector::refresh() {
    const std::vector<model::AttrDef>* defs = target_defs();
    // Nothing selected, and nothing was selected: there is no sheet to update, and a canvas drag
    // sends one of these per mouse move.
    if (defs == nullptr && target_ == built_target_ && rows_.empty()) return;
    const bool same_shape = target_ == built_target_ && defs != nullptr &&
                            *defs == built_defs_ && !list_shape_changed();
    if (same_shape) {
        update_in_place();
    } else {
        rebuild();
    }
    sync_buttons();
}

bool AttributeInspector::list_shape_changed() const {
    for (const Row& r : rows_) {
        if (!r.is_list || r.item == nullptr) continue;
        const Value v = row_value(r);
        // How many element rows this value WOULD be built from now. Both reviews of this frame
        // landed on this line from opposite sides and each was right about one half:
        //
        //   * a value whose kind is not a list at all (a document the validator has already
        //     rejected, which the sheet still has to show) is built from NO elements, so a row
        //     set built from it is still current. Calling that a change rebuilt the sheet on
        //     every refresh - which is every edit - and so destroyed the editing widget the edit
        //     had just come out of, inside its own signal.
        //   * the comparison has to be against the length the rows were BUILT from and not
        //     against the number of child items, because past `kMaxListRows` those two stop
        //     being the same number and a list that grows from 300 to 301 would look unchanged.
        //
        // `list_items` is 0 unless the rows were built from a list, so one comparison answers
        // both, including a value that stopped being a list: 0 against the length it had.
        const std::size_t expected = v.kind == ValueKind::List ? v.items.size() : 0;
        if (expected != r.list_items) return true;
    }
    return false;
}

void AttributeInspector::rebuild() {
    // Destroys every row widget, so it must never run from inside one of their signals. The only
    // things that change the row SET are a new target and a list changing length, and both of
    // those arrive from the frame or from the two tool buttons above the tree, never from a row.
    const QString was_current = current_path();
    // Built hidden, and shown again on every exit from here: see `BuiltHidden`. A sheet of a
    // thousand editable rows is 400 times cheaper this way and looks exactly the same.
    const BuiltHidden quiet(tree_);
    rows_.clear();
    tree_->clear();
    built_target_ = target_;
    built_defs_.clear();

    const std::vector<model::AttrDef>* defs = target_defs();
    if (defs == nullptr) {
        auto* item = new QTreeWidgetItem(tree_);
        if (target_.empty()) {
            item->setText(0, QStringLiteral("Nothing selected"));
        } else if (target_.kind == Selection::Kind::Node ||
                   target_.kind == Selection::Kind::Link) {
            item->setText(0, QStringLiteral("No attribute interface"));
            item->setText(1, QStringLiteral("'%1' is not in the document, or its model is not")
                                 .arg(QString::fromStdString(target_.object)));
        } else {
            item->setText(0, QStringLiteral("Not inspectable yet"));
            item->setText(1, QStringLiteral("this kind of object has no attribute interface in "
                                            "the frame (see sim/docs/ui-frame.md)"));
        }
        item->setFlags(Qt::ItemIsEnabled);
        sync_buttons();
        return;
    }
    built_defs_ = *defs;

    // Where each assignment sits, looked up once for the whole sheet rather than scanned once
    // per row. Only ever looked up, never iterated, so it puts no order into anything
    // (sim/CONTRACT.md).
    const std::vector<NamedValue>* attrs = target_attrs();
    std::unordered_map<std::string_view, std::size_t> assigned_at;
    if (attrs != nullptr) {
        assigned_at.reserve(attrs->size() * 2);
        for (std::size_t i = 0; i < attrs->size(); ++i) {
            assigned_at.emplace(std::string_view((*attrs)[i].name), i);
        }
    }

    for (std::size_t i = 0; i < defs->size(); ++i) {
        const AttrDef& def = (*defs)[i];
        // `model::validate` refuses an instance assignment to an attribute that is derived or
        // not promoted, so offering an editor for one would be offering an edit that cannot be
        // saved. They are shown, because the value is worth seeing, and not editable.
        const bool editable = def.promoted && def.derived.empty();
        RootRef root;
        root.name = def.name;
        root.def_at = i;
        const auto at = assigned_at.find(std::string_view(def.name));
        root.attr_at = at == assigned_at.end() ? 0 : at->second;
        build_rows(nullptr, QString::fromStdString(def.name), QString::fromStdString(def.name),
                   root, {}, def, editable, 0);
    }
    tree_->expandAll();

    if (!was_current.isEmpty()) {
        const Row* again = find_row(was_current);
        if (again != nullptr) tree_->setCurrentItem(again->item);
    }
    sync_buttons();
}

void AttributeInspector::build_rows(QTreeWidgetItem* parent, const QString& label,
                                    const QString& path, const RootRef& root,
                                    std::vector<AttrStep> steps, const model::AttrDef& def,
                                    bool editable, int depth) {
    // `model::kMaxValueDepth` is 32 and a document that reaches it is one the validator has
    // already complained about - but the inspector still has to SHOW it, so the walk is bounded
    // here rather than trusted to be shallow.
    if (depth >= kDepthLimit) {
        auto* deep = parent == nullptr ? new QTreeWidgetItem(tree_) : new QTreeWidgetItem(parent);
        deep->setText(0, label);
        deep->setText(1, QStringLiteral("nested deeper than %1; not shown").arg(kDepthLimit));
        deep->setFlags(Qt::ItemIsEnabled);
        return;
    }

    auto* item = parent == nullptr ? new QTreeWidgetItem(tree_) : new QTreeWidgetItem(parent);
    QString shown = label;
    if (!def.units.empty()) shown += QStringLiteral(" (%1)").arg(QString::fromStdString(def.units));
    item->setText(0, shown);

    QString tip = kind_label(def.kind);
    if (def.kind == ValueKind::List) tip += QStringLiteral(" of ") + kind_label(def.element_kind);
    if (!def.description.empty()) {
        tip += QStringLiteral("\n") + QString::fromStdString(def.description);
    }
    if (def.has_range) {
        tip += QStringLiteral("\nrange [%1, %2]").arg(def.min).arg(def.max);
    }
    if (!def.derived.empty()) {
        tip += QStringLiteral("\nderived from '%1': read-only")
                   .arg(QString::fromStdString(def.derived));
    } else if (!def.promoted) {
        tip += QStringLiteral("\nnot promoted: this model's own value, not settable per object");
    }
    item->setToolTip(0, tip);

    Row row;
    row.path = path;
    row.root = root;
    row.steps = std::move(steps);
    row.def = def;
    row.is_list = def.kind == ValueKind::List;
    row.writable = editable;
    row.editable = editable && !is_container(def.kind);
    row.item = item;

    const std::size_t index = rows_.size();
    rows_.push_back(std::move(row));

    const Value value = row_value(rows_[index]);
    if (value.kind == ValueKind::List) rows_[index].list_items = value.items.size();
    if (rows_[index].editable) {
        QWidget* w = make_editor(index);
        rows_[index].editor = w;
        tree_->setItemWidget(item, 1, w);
    } else {
        item->setText(1, render_value(value));
        if (!is_container(def.kind)) item->setForeground(1, Qt::gray);
    }

    if (def.kind == ValueKind::Compound) {
        for (const AttrDef& f : def.fields) {
            std::vector<AttrStep> child = rows_[index].steps;
            child.push_back(AttrStep{false, 0, f.name});
            build_rows(item, QString::fromStdString(f.name),
                       path + QStringLiteral(".") + QString::fromStdString(f.name), root,
                       std::move(child), f, editable, depth + 1);
        }
    } else if (def.kind == ValueKind::List && value.kind == ValueKind::List) {
        const AttrDef ed = element_def(def);
        const std::size_t with_rows = std::min(value.items.size(), kMaxListRows);
        for (std::size_t i = 0; i < with_rows; ++i) {
            std::vector<AttrStep> child = rows_[index].steps;
            child.push_back(AttrStep{true, i, {}});
            build_rows(item, QStringLiteral("[%1]").arg(i),
                       path + QStringLiteral("[%1]").arg(i), root, std::move(child), ed,
                       editable, depth + 1);
        }
        if (with_rows < value.items.size()) {
            // Counted, not hidden: the sheet says how much of the value it is not showing, so a
            // list the user cannot scroll to the end of is still a list they can see the size of.
            const std::size_t rest = value.items.size() - with_rows;
            auto* more = new QTreeWidgetItem(item);
            more->setText(0,
                          QStringLiteral("[%1...%2]").arg(with_rows).arg(value.items.size() - 1));
            more->setText(1, QStringLiteral("%1 more element%2; not shown")
                                 .arg(rest)
                                 .arg(rest == 1 ? QString() : QStringLiteral("s")));
            more->setFlags(Qt::ItemIsEnabled);
        }
    }
}

QWidget* AttributeInspector::make_editor(std::size_t row_index) {
    const Row& row = rows_[row_index];
    const Value value = row_value(row);
    switch (row.def.kind) {
        case ValueKind::Bool: {
            auto* box = new QCheckBox(tree_);
            box->setChecked(value.kind == ValueKind::Bool && value.b);
            connect(box, &QCheckBox::toggled, this, [this, row_index] { commit(row_index); });
            return box;
        }
        case ValueKind::Enum: {
            auto* combo = new QComboBox(tree_);
            for (const std::string& e : row.def.enum_values) {
                combo->addItem(QString::fromStdString(e));
            }
            const int at = combo->findText(QString::fromStdString(value.s));
            // A value outside the symbol list is what an invalid document looks like here. It is
            // shown rather than silently snapped to a legal symbol, which would hide the defect
            // and, worse, make merely looking at the attribute change the document.
            if (at < 0 && value.kind == ValueKind::Enum) {
                combo->addItem(QString::fromStdString(value.s));
                combo->setCurrentIndex(combo->count() - 1);
            } else {
                combo->setCurrentIndex(at);
            }
            connect(combo, &QComboBox::currentIndexChanged, this,
                    [this, row_index] { commit(row_index); });
            return combo;
        }
        case ValueKind::Int:
        case ValueKind::Double:
        case ValueKind::String: {
            auto* line = new QLineEdit(tree_);
            line->setText(render_value(value));
            // Not a QSpinBox: an attribute's integer is an int64 and its range may be the whole
            // of it, which QSpinBox cannot carry, and a QDoubleSpinBox would round a rate of
            // 1e9 into a fixed number of decimals. The parse is in `commit`.
            connect(line, &QLineEdit::editingFinished, this,
                    [this, row_index] { commit(row_index); });
            return line;
        }
        case ValueKind::List:
        case ValueKind::Compound: break;
    }
    return nullptr;
}

void AttributeInspector::commit(std::size_t row_index) {
    if (updating_ || row_index >= rows_.size()) return;
    // By value: submitting an edit makes the frame refresh this inspector, and a refresh is
    // allowed to replace `rows_`. Nothing below may read through a reference into it.
    const Row row = rows_[row_index];
    if (!row.editable || row.editor == nullptr) return;

    Value leaf;
    leaf.kind = row.def.kind;
    switch (row.def.kind) {
        case ValueKind::Bool: {
            auto* box = qobject_cast<QCheckBox*>(row.editor);
            if (box == nullptr) return;
            leaf.b = box->isChecked();
            break;
        }
        case ValueKind::Enum: {
            auto* combo = qobject_cast<QComboBox*>(row.editor);
            if (combo == nullptr) return;
            leaf.s = combo->currentText().toStdString();
            break;
        }
        case ValueKind::Int: {
            auto* line = qobject_cast<QLineEdit*>(row.editor);
            if (line == nullptr) return;
            bool ok = false;
            const qlonglong parsed = line->text().trimmed().toLongLong(&ok);
            // Text that is not a number of this type is not an edit: the model is left alone and
            // the widget is put back to what the model says, which is the only honest answer a
            // property sheet can give without a dialog.
            if (!ok) { update_in_place(); return; }
            leaf.i = clamp_int_to_range(row.def, static_cast<std::int64_t>(parsed));
            break;
        }
        case ValueKind::Double: {
            auto* line = qobject_cast<QLineEdit*>(row.editor);
            if (line == nullptr) return;
            bool ok = false;
            const double parsed = line->text().trimmed().toDouble(&ok);
            // `QString::toDouble` accepts "nan", "inf" and "-inf" and reports SUCCESS for
            // them, and not finite is not a number this format can carry: `model::check_value`
            // refuses it and `model::write` validates before it serialises, so taking one would
            // cost the user the ability to SAVE. Both reviews of this frame found this
            // independently and wrote the same line; each saw a consequence the other did not:
            //
            //   * the range clamp cannot stop it, because every comparison against a NaN is
            //     false and it walks straight through min and max.
            //   * the attribute would then differ from itself, which makes every later pass of
            //     the focus through this field another undo step.
            //
            // "inf" is refused rather than clamped to the maximum for the same reason the text
            // is refused: a user who typed it did not ask for the biggest legal number. It is
            // not a number of this type, and the same answer is given as for "twelve" - the
            // model is left alone and the field is put back to what the model says.
            if (!ok || !std::isfinite(parsed)) { update_in_place(); return; }
            leaf.d = clamp_to_range(row.def, parsed);
            break;
        }
        case ValueKind::String: {
            auto* line = qobject_cast<QLineEdit*>(row.editor);
            if (line == nullptr) return;
            leaf.s = line->text().toStdString();
            break;
        }
        case ValueKind::List:
        case ValueKind::Compound: return;
    }

    const Value current = row_value(row);
    if (current == leaf) {
        // Nothing to submit: either the focus moved through the widget without a keystroke, or
        // the text parses to what the document already holds ("007" for 7, " 7 " for 7). The
        // widget is still put back, because otherwise the sheet is left stating a value the
        // document does not carry - the same lie as a stale modified flag, one row down.
        update_in_place();
        return;
    }
    if (!write_row(row, leaf)) update_in_place();
}

bool AttributeInspector::write_row(const Row& row, const model::Value& leaf) {
    const std::vector<model::AttrDef>* defs = target_defs();
    const std::vector<model::NamedValue>* attrs = target_attrs();
    if (defs == nullptr || attrs == nullptr) return false;
    const AttrDef* root_def = find_named_at(*defs, row.root.name, row.root.def_at);
    if (root_def == nullptr) return false;

    const NamedValue* assigned = find_named_at(*attrs, row.root.name, row.root.attr_at);
    Value root = assigned != nullptr ? assigned->value : conforming_value(*root_def);
    if (!set_at(root, *root_def, row.steps, leaf)) return false;

    const SetAttr::Target t = target_.kind == Selection::Kind::Node ? SetAttr::Target::Node
                                                                    : SetAttr::Target::Link;
    return host_.submit(std::make_unique<SetAttr>(t, target_.object, row.root.name,
                                                  std::move(root))) == EditError::Ok;
}

bool AttributeInspector::append_list_item(const QString& path) {
    const Row* row = find_row(path);
    // `row->writable`, not this row's own definition: a list nested in a compound carries the
    // field's flags, which are not what decides whether the assignment is legal. Reading them
    // here refused an edit the validator accepts for a list under a promoted compound, and
    // offered one it rejects for a list whose root attribute is not promoted - which submitted a
    // command that left the document invalid and unsaveable.
    if (row == nullptr || !row->is_list || !row->writable) return false;
    Value list = row_value(*row);
    if (list.kind != ValueKind::List) return false;
    const AttrDef ed = element_def(row->def);
    list.items.push_back(conforming_value(ed));
    // A copy, because `write_row` reads the row through `rows_`, which the refresh that follows
    // a successful submit destroys.
    const Row copy = *row;
    return write_row(copy, list);
}

bool AttributeInspector::remove_list_item(const QString& path, std::size_t index) {
    const Row* row = find_row(path);
    if (row == nullptr || !row->is_list || !row->writable) return false;
    Value list = row_value(*row);
    if (list.kind != ValueKind::List || index >= list.items.size()) return false;
    list.items.erase(list.items.begin() + static_cast<std::ptrdiff_t>(index));
    const Row copy = *row;
    return write_row(copy, list);
}

void AttributeInspector::update_in_place() {
    updating_ = true;
    for (Row& row : rows_) {
        const Value v = row_value(row);
        if (row.editor == nullptr) {
            if (row.item != nullptr) row.item->setText(1, render_value(v));
            continue;
        }
        const QSignalBlocker block(row.editor);
        if (auto* box = qobject_cast<QCheckBox*>(row.editor)) {
            box->setChecked(v.kind == ValueKind::Bool && v.b);
        } else if (auto* combo = qobject_cast<QComboBox*>(row.editor)) {
            const int at = combo->findText(QString::fromStdString(v.s));
            if (at >= 0) combo->setCurrentIndex(at);
        } else if (auto* line = qobject_cast<QLineEdit*>(row.editor)) {
            const QString text = render_value(v);
            if (line->text() != text) line->setText(text);
        }
    }
    updating_ = false;
}

void AttributeInspector::sync_buttons() {
    const Row* row = find_row(current_path());
    bool can_add = false;
    bool can_remove = false;
    if (row != nullptr) {
        can_add = row->is_list && row->writable;
        if (!row->steps.empty() && row->steps.back().is_index) {
            // An element: the list it belongs to is its parent row.
            QTreeWidgetItem* parent_item = row->item != nullptr ? row->item->parent() : nullptr;
            for (const Row& r : rows_) {
                if (r.item == parent_item && r.is_list) {
                    can_add = can_add || r.writable;
                    can_remove = r.writable;
                }
            }
        }
    }
    add_button_->setEnabled(can_add);
    remove_button_->setEnabled(can_remove);
}

}  // namespace netlab::ui::frame
