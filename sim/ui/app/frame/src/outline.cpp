#include "netlab/ui/frame/outline.hpp"

#include <QAction>
#include <QKeySequence>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>
#include <QVariant>
#include <cstdint>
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
    if (scope == ChangeScope::Reloaded) {
        // A different document. A name that happens to match is not the same object - and after
        // File > Open on a file the user has open already, EVERY name matches. The frame has
        // just dropped the inspector's target for exactly that reason, so a row left highlighted
        // here would leave the two disagreeing; worse, `report_selection` only emits on a
        // change, so clicking that row again would not bring the sheet back.
        clear_selection();
        shape_.clear();
        rebuild();
        return;
    }
    // `Edited` is one command on the same model, so the cheap question can be asked first: did
    // any of the strings this view puts on screen move? Most edits a user makes - every
    // attribute, every drag, every scenario change - answer no, and a view that rebuilds anyway
    // makes the cost of one edit the cost of the whole document. Measured on 2000 nodes and
    // 4000 links: 49 ms to rebuild, 0.6 ms to find out that there is nothing to rebuild.
    if (!shape_changed()) return;
    rebuild();
}

void OutlineEditor::capture_shape() {
    const model::Model& m = model();
    shape_.clear();
    shape_.reserve(m.subnets.size() * 2 + m.nodes.size() * 3 + m.links.size() * 4);
    for (const model::Subnet& s : m.subnets) {
        shape_.push_back(s.name);
        shape_.push_back(s.parent);
    }
    for (const model::Node& n : m.nodes) {
        shape_.push_back(n.name);
        shape_.push_back(n.node_model);
        shape_.push_back(n.subnet);
    }
    for (const model::Link& l : m.links) {
        shape_.push_back(l.name);
        shape_.push_back(l.link_model);
        shape_.push_back(l.a);
        shape_.push_back(l.b);
    }
}

bool OutlineEditor::shape_changed() const {
    const model::Model& m = model();
    if (shape_.size() != m.subnets.size() * 2 + m.nodes.size() * 3 + m.links.size() * 4) {
        return true;
    }
    std::size_t i = 0;
    // Exact strings, not a hash: a hash collision here would leave the view showing an object
    // the document no longer holds, which is the one failure a rebuild exists to prevent.
    const auto differs = [this, &i](const std::string& s) { return shape_[i++] != s; };
    for (const model::Subnet& s : m.subnets) {
        if (differs(s.name) || differs(s.parent)) return true;
    }
    for (const model::Node& n : m.nodes) {
        if (differs(n.name) || differs(n.node_model) || differs(n.subnet)) return true;
    }
    for (const model::Link& l : m.links) {
        if (differs(l.name) || differs(l.link_model) || differs(l.a) || differs(l.b)) return true;
    }
    return false;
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
    struct Entry {
        QTreeWidgetItem* item;
        std::size_t index;  // the subnet's position, for the depth walk below
    };
    std::unordered_map<std::string_view, Entry> by_subnet;
    by_subnet.reserve(m.subnets.size() * 2);
    for (std::size_t i = 0; i < m.subnets.size(); ++i) {
        by_subnet.emplace(std::string_view(m.subnets[i].name), Entry{subnet_items[i], i});
    }
    auto subnet_item = [&by_subnet](const std::string& name) -> QTreeWidgetItem* {
        if (name.empty()) return nullptr;
        const auto it = by_subnet.find(std::string_view(name));
        return it == by_subnet.end() ? nullptr : it->second.item;
    };

    // How deep each subnet sits, resolved by walking its parent chain once, with the
    // three-colour marking the model validator uses for the same question. Two answers mean "do
    // not nest this one":
    //
    //   * the chain revisits a subnet, which is a cyclic document. The containment this view
    //     mirrors would then be a cycle in the ITEM graph, and `QTreeWidgetItem::addChild` never
    //     returns once the graph it is given closes one - verified against Qt 6.10.2 with two
    //     bare items and no NetLab code - so a cyclic document would spin the editor for ever
    //     rather than merely look wrong.
    //   * the chain is deeper than `kMaxDepth`, because QTreeView lays an expanded tree out by
    //     recursing once per level.
    //
    // `model::validate` rejects a cyclic chain and `ui::Reparent` refuses to create one, so
    // neither can arrive from a file today; a document is nevertheless ALLOWED to be invalid
    // while it is being built (host.hpp), `ui::Document` accepts any `model::Model`, and a view
    // that hangs on one is a view that cannot be trusted with the next command set.
    //
    // Either way the subnet is shown at the top level - the status area is already saying the
    // document is invalid, and an object the user put in the document is never dropped.
    constexpr int kCyclic = -1;
    std::vector<int> depth(m.subnets.size(), kCyclic);
    {
        enum : std::uint8_t { kUnseen = 0, kOnWalk, kResolved };
        std::vector<std::uint8_t> state(m.subnets.size(), kUnseen);
        std::vector<std::size_t> walk;
        for (std::size_t i = 0; i < m.subnets.size(); ++i) {
            if (state[i] == kResolved) continue;
            walk.clear();
            std::size_t cur = i;
            int base = -1;  // the depth of the nearest ancestor already resolved
            bool cyclic = false;
            for (;;) {
                if (state[cur] == kResolved) {
                    base = depth[cur];
                    break;
                }
                if (state[cur] == kOnWalk) {
                    cyclic = true;
                    break;
                }
                state[cur] = kOnWalk;
                walk.push_back(cur);
                const std::string& parent = m.subnets[cur].parent;
                if (parent.empty()) break;  // top level, so depth 0
                const auto it = by_subnet.find(std::string_view(parent));
                // A subnet whose parent is missing is an invalid document; it is shown at the
                // top level rather than dropped.
                if (it == by_subnet.end()) break;
                cur = it->second.index;
            }
            if (cyclic) {
                // Everything on this walk is either in the cycle or leads into it. None of it is
                // nested: a document with a cycle has no containment to show.
                for (const std::size_t w : walk) state[w] = kResolved;
            } else {
                int d = base;
                for (auto it = walk.rbegin(); it != walk.rend(); ++it) {
                    depth[*it] = ++d;
                    state[*it] = kResolved;
                }
            }
        }
    }

    for (std::size_t i = 0; i < m.subnets.size(); ++i) {
        QTreeWidgetItem* under = nullptr;
        if (depth[i] >= 1 && depth[i] <= OutlineEditor::kMaxDepth) {
            under = subnet_item(m.subnets[i].parent);
        }
        // A subnet that is its own parent is caught as a cycle above; this is the belt to that
        // pair of braces, because `addChild` on itself is the one call that hangs hardest.
        if (under == subnet_items[i]) under = nullptr;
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

    capture_shape();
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
