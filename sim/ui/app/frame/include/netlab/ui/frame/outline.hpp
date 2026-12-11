// A worked example of the editor interface, and the reason there is something to run before any
// real editor exists: the document's objects as a tree, with the subnet containment the model
// already carries, a selection that drives the inspector, and one action that submits a command.
//
// It is NOT the project editor. The project editor is a canvas (sim/docs/spec-ui.md 4.1) and is
// someone else's directory. This is 200 lines whose only job is to be the shortest complete
// answer to "what does an editor have to do", so read it beside editor.hpp.
#pragma once

#include <QString>
#include <string>
#include <vector>

#include "netlab/ui/frame/editor.hpp"

class QAction;
class QTreeWidget;
class QTreeWidgetItem;

namespace netlab::ui::frame {

class OutlineEditor final : public Editor {
    Q_OBJECT

public:
    explicit OutlineEditor(DocumentHost& host, QWidget* parent = nullptr);

    QString tab_title() const override { return QStringLiteral("Outline"); }
    void document_changed(ChangeScope scope) override;
    QList<QAction*> menu_actions() const override;

    // Selects the object by name, as a test or a later "go to object" would. False if there is
    // no row for it.
    bool select(const Selection& s);
    QAction* delete_action() const { return delete_; }

    // How deep the subnet containment is mirrored. Beyond it a subnet is shown at the top level
    // instead of inside its parent, which keeps the depth of the TREE bounded whatever the
    // document does: nothing in the `.nlm` format or in `model::validate` limits how deep
    // subnets nest, and QTreeView lays an expanded tree out by recursing once per level, so a
    // valid four-megabyte file with a hundred thousand nested subnets overflows the stack. No
    // object is dropped from the view - only its indentation is.
    static constexpr int kMaxDepth = 64;

private:
    void rebuild();
    void capture_shape();
    // True when something the outline actually SHOWS has moved. An attribute edit, a drag and a
    // scenario change all leave it false, and those are the edits a user makes thousands of.
    bool shape_changed() const;
    void on_current_changed();
    void on_delete();

    QTreeWidget* tree_ = nullptr;
    QAction* delete_ = nullptr;
    // True while the tree is being rebuilt, so that the selection changes Qt emits as items are
    // destroyed are not reported as the user having selected nothing.
    bool rebuilding_ = false;
    // Every string the current tree was built from, flattened in the order the model is walked.
    // Comparing against it is a string compare per shown field; rebuilding is a teardown and a
    // rebuild of one item per object, which on a 2000-node project is two orders of magnitude
    // more expensive.
    std::vector<std::string> shape_;
};

}  // namespace netlab::ui::frame
