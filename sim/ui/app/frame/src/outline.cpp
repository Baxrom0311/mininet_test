#include "netlab/ui/frame/outline.hpp"

#include <QAction>
#include <QKeySequence>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>
#include <QVariant>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "netlab/ui/commands.hpp"

namespace netlab::ui::frame {
namespace {

// The selection is carried on the item in the model's own terms - a kind and a name - so that a
// rebuild can find the row again and a delete knows which command to submit. An index into
// `Model::nodes` would be wrong the moment a command removes an earlier node.
constexpr int kKindRole = Qt::UserRole + 1;
constexpr int kNameRole = Qt::UserRole + 2;

Selection selection_of(const QTreeWidgetItem* item) {
    if (item == nullptr) return Selection{};
    const QVariant kind = item->data(0, kKindRole);
    if (!kind.isValid()) return Selection{};
    Selection s;
    s.kind = static_cast<Selection::Kind>(kind.toInt());
    s.object = item->data(0, kNameRole).toString().toStdString();
    return s;
}

void tag(QTreeWidgetItem* item, Selection::Kind kind, const std::string& name) {
    item->setData(0, kKindRole, static_cast<int>(kind));
    item->setData(0, kNameRole, QString::fromStdString(name));
}

}  // namespace

OutlineEditor::OutlineEditor(DocumentHost& host, QWidget* parent) : Editor(host, parent) {
    setObjectName(QStringLiteral("editor.outline"));
    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(0, 0, 0, 0);
    tree_ = new QTreeWidget(this);
    tree_->setObjectName(QStringLiteral("outline.tree"));
    tree_->setColumnCount(2);
    tree_->setHeaderLabels({QStringLiteral("Object"), QStringLiteral("Model")});
    column->addWidget(tree_);

    delete_ = new QAction(QStringLiteral("Delete selected"), this);
    delete_->setObjectName(QStringLiteral("outline.delete"));
    delete_->setShortcut(QKeySequence::Delete);
    delete_->setEnabled(false);
    connect(delete_, &QAction::triggered, this, &OutlineEditor::on_delete);

    connect(tree_, &QTreeWidget::currentItemChanged, this, &OutlineEditor::on_current_changed);
    rebuild();
}

QList<QAction*> OutlineEditor::menu_actions() const { return {delete_}; }

void OutlineEditor::document_changed(ChangeScope scope) {
    // Nothing in this view depends on the file's name or its modified flag.
    if (scope == ChangeScope::Metadata) return;
    rebuild();
}

void OutlineEditor::rebuild() {
    const Selection keep = selection();
    rebuilding_ = true;
    tree_->clear();

    const model::Model& m = model();
    // Subnets first, each under its parent, so a node can be put inside the subnet it names.
    std::vector<QTreeWidgetItem*> subnet_items(m.subnets.size(), nullptr);
    for (std::size_t i = 0; i < m.subnets.size(); ++i) {
        auto* item = new QTreeWidgetItem;
        item->setText(0, QString::fromStdString(m.subnets[i].name));
        item->setText(1, QStringLiteral("subnet"));
        tag(item, Selection::Kind::Subnet, m.subnets[i].name);
        subnet_items[i] = item;
    }
    // By name, because the alternative is a scan of the subnet list per subnet and then per
    // node - and this is the editor the next four authors will copy. It is only ever looked up,
    // never iterated, so it cannot put an order into anything (sim/CONTRACT.md).
    std::unordered_map<std::string_view, QTreeWidgetItem*> by_subnet;
    by_subnet.reserve(m.subnets.size() * 2);
    for (std::size_t i = 0; i < m.subnets.size(); ++i) {
        by_subnet.emplace(std::string_view(m.subnets[i].name), subnet_items[i]);
    }
    auto subnet_item = [&by_subnet](const std::string& name) -> QTreeWidgetItem* {
        if (name.empty()) return nullptr;
        const auto it = by_subnet.find(std::string_view(name));
        return it == by_subnet.end() ? nullptr : it->second;
    };

    // True when `maybe` is `item` or is above it in the item tree built so far.
    auto at_or_above = [](const QTreeWidgetItem* maybe, QTreeWidgetItem* item) {
        for (const QTreeWidgetItem* p = item; p != nullptr; p = p->parent()) {
            if (p == maybe) return true;
        }
        return false;
    };

    for (std::size_t i = 0; i < m.subnets.size(); ++i) {
        QTreeWidgetItem* under = subnet_item(m.subnets[i].parent);
        // A parent chain that loops - a subnet that is its own parent, or two that name each
        // other - is an invalid document, which `model::validate` refuses and `ui::Reparent`
        // will not make. The frame still shows invalid documents, and this is not a drawing
        // defect: `QTreeWidgetItem::addChild` does not check for a loop, both items then own
        // each other with neither reachable from the tree's root, and the walks that follow do
        // not terminate: measured before this guard existed, this constructor never returned at
        // all - a view that hangs, not one that draws something strange. Such a subnet is shown
        // at the top level instead.
        if (at_or_above(subnet_items[i], under)) under = nullptr;
        // A subnet whose parent is missing is an invalid document, which the status area is
        // already saying; it is shown at the top level rather than dropped.
        if (under != nullptr) {
            under->addChild(subnet_items[i]);
        } else {
            tree_->addTopLevelItem(subnet_items[i]);
        }
    }

    for (const model::Node& n : m.nodes) {
        auto* item = new QTreeWidgetItem;
        item->setText(0, QString::fromStdString(n.name));
        item->setText(1, QString::fromStdString(n.node_model));
        tag(item, Selection::Kind::Node, n.name);
        QTreeWidgetItem* under = subnet_item(n.subnet);
        if (under != nullptr) {
            under->addChild(item);
        } else {
            tree_->addTopLevelItem(item);
        }
    }

    for (const model::Link& l : m.links) {
        auto* item = new QTreeWidgetItem(tree_);
        item->setText(0, QStringLiteral("%1: %2 - %3")
                             .arg(QString::fromStdString(l.name),
                                  QString::fromStdString(l.a), QString::fromStdString(l.b)));
        item->setText(1, QString::fromStdString(l.link_model));
        tag(item, Selection::Kind::Link, l.name);
    }
    tree_->expandAll();
    // The object column holds names of any length and a link's row is the longest thing in it;
    // left to Qt's default width it elides to "link_1: wkst...", which was visible the first
    // time the window was rendered.
    tree_->resizeColumnToContents(0);

    rebuilding_ = false;
    if (!keep.empty() && select(keep)) return;
    // What was selected is gone - it was just deleted, or the document was replaced.
    tree_->setCurrentItem(nullptr);
    on_current_changed();
}

bool OutlineEditor::select(const Selection& s) {
    for (QTreeWidgetItemIterator it(tree_); *it != nullptr; ++it) {
        if (selection_of(*it) == s) {
            tree_->setCurrentItem(*it);
            return true;
        }
    }
    return false;
}

void OutlineEditor::on_current_changed() {
    if (rebuilding_) return;
    const Selection s = selection_of(tree_->currentItem());
    delete_->setEnabled(s.kind == Selection::Kind::Node || s.kind == Selection::Kind::Link);
    report_selection(s);
}

void OutlineEditor::on_delete() {
    const Selection s = selection();
    if (s.kind == Selection::Kind::Node) {
        submit(std::make_unique<DeleteNode>(s.object));
    } else if (s.kind == Selection::Kind::Link) {
        submit(std::make_unique<DeleteLink>(s.object));
    }
    // No rebuild here: the host tells every editor that the document changed, this one included.
}

}  // namespace netlab::ui::frame
