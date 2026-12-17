// The node model editor: what one node is made of.
//
// A node model is modules and the connections between them (`model::NodeModel`), and this is the
// editor for one of them at a time. `NodeDiagram` owns the drawing and the pointer; this class
// owns everything about the DOCUMENT that the frame does not - which node model is open, which
// commands a gesture turns into, the names new modules get, and what the user is told when an
// edit is refused.
//
// `sim/docs/ui-node.md` is the document for it; `sim/docs/ui-frame.md` sections 1 to 4 are the
// contract it is written against. The one thing worth knowing before reading further: there is
// no non-const `model::Model` reachable from here, so every line below that changes anything is
// a `ui::Command` submitted to the host, and a refused command is reported FROM ITS RETURN VALUE
// because the host announces nothing when it refuses.
#pragma once

#include <QList>
#include <QString>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "netlab/ui/frame/editor.hpp"
#include "netlab/ui/node/node_diagram.hpp"

class QAction;
class QComboBox;
class QLabel;
class QLineEdit;
class QSpinBox;
class QTableWidget;

namespace netlab::ui::node {

using frame::ChangeScope;
using frame::DocumentHost;
using frame::Editor;
using frame::Selection;

class NodeEditor final : public Editor {
    Q_OBJECT

public:
    explicit NodeEditor(DocumentHost& host, QWidget* parent = nullptr);
    ~NodeEditor() override;

    QString tab_title() const override { return QStringLiteral("Node"); }
    QString menu_title() const override { return QStringLiteral("Node model"); }
    void document_changed(ChangeScope scope) override;
    QList<QAction*> menu_actions() const override;

    NodeDiagram* diagram() const { return diagram_; }

    // Which node model is open, and a way to open another one. An empty name, or one the
    // document does not hold, shows an empty diagram rather than refusing: the combo box and
    // the document are allowed to disagree for the moment between two edits.
    std::string node_model() const;
    void open_node_model(const std::string& name);

    // A modal dialog cannot be answered by a test, so the one question this editor asks is a
    // function a test replaces - the shape `sim/docs/ui-frame.md` 5.1 fixed for the frame. The
    // default is a real `QInputDialog`. `std::nullopt` is the user cancelling.
    using NamePrompt = std::function<std::optional<QString>(const QString& current)>;
    void set_name_prompt(NamePrompt p) { name_prompt_ = std::move(p); }

    // --- what a test reads instead of looking at the window --------------------------------

    // The last thing the editor had to say: why an edit was refused, what a delete cost. Empty
    // when there is nothing to say. A label and never a dialog, for the reason the frame's
    // status area is one.
    QString status_text() const;

    QComboBox* node_model_box() const { return node_model_box_; }
    QComboBox* kind_box() const { return kind_box_; }
    QComboBox* process_box() const { return process_box_; }
    QLineEdit* new_name_field() const { return new_name_; }
    QComboBox* new_kind_box() const { return new_kind_; }
    QComboBox* new_process_box() const { return new_process_; }
    QTableWidget* attribute_table() const { return attrs_; }
    QLineEdit* attr_name_field() const { return attr_name_; }
    QComboBox* attr_type_box() const { return attr_type_; }
    QLineEdit* attr_value_field() const { return attr_value_; }
    QTableWidget* connection_table() const { return conns_; }
    QComboBox* conn_kind_box() const { return conn_kind_; }
    QComboBox* conn_src_box() const { return conn_src_; }
    QComboBox* conn_dst_box() const { return conn_dst_; }
    QSpinBox* src_index_box() const { return src_index_; }
    QSpinBox* dst_index_box() const { return dst_index_; }
    QLineEdit* src_stat_field() const { return src_stat_; }
    QLineEdit* dst_stat_field() const { return dst_stat_; }

    QAction* action_add_module() const { return add_module_; }
    QAction* action_delete_module() const { return delete_module_; }
    QAction* action_rename_module() const { return rename_module_; }
    QAction* action_add_attr() const { return add_attr_; }
    QAction* action_clear_attr() const { return clear_attr_; }
    QAction* action_connect() const { return connect_; }
    QAction* action_disconnect() const { return disconnect_; }
    QAction* action_arrange() const { return arrange_; }
    QAction* action_zoom_in() const { return zoom_in_; }
    QAction* action_zoom_out() const { return zoom_out_; }
    QAction* action_zoom_fit() const { return zoom_fit_; }

private:
    // --- reading the document (never writing it) -------------------------------------------

    const model::NodeModel* current() const;
    const model::Module* selected_module() const;
    // The connection the user has picked, or nothing.
    const model::Connection* selected_wire() const;
    // How many connections of the open node model carry this name. More than one is a document
    // `model::validate` refuses, and `ui::Disconnect` then addresses the first of them - so the
    // editor has to say which one it removed rather than let the user believe it was theirs.
    std::size_t connection_namesakes(const std::string& name) const;

    // --- rebuilding the view ---------------------------------------------------------------

    void rebuild(bool reloaded);
    // Each of these is cheap to call and asks the cheap question first: an edit that does not
    // change what a combo box is listing leaves the combo box alone. A node model's own edits
    // are thousands of times more common than adding a process model to the document, and
    // rebuilding a combo of every process model in a library on each of them is the cost the
    // run editor's review measured (`sim/docs/ui-run.md` 7.4).
    void refresh_node_model_box();
    void sync_node_model_box();
    void refresh_process_boxes();
    void refresh_module_panel();
    void refresh_attributes();
    void refresh_connections();
    // Moves the connection table's HIGHLIGHT to the diagram's pick and does nothing else. What
    // a selection change costs, as against `refresh_connections`, which rewrites every cell:
    // see its comment and `sim/docs/ui-node.md` 7.4.
    void follow_pick_in_connections();
    void refresh_actions();
    void say(const QString& text);

    // --- what the user did -----------------------------------------------------------------

    void on_node_model_chosen();
    void on_pick_changed();
    void on_kind_chosen();
    void on_process_chosen();
    void on_add_module();
    void on_delete_module();
    void on_rename_module(const QString& module);
    void on_attribute_edited(int row, int column);
    void on_add_attribute();
    void on_clear_attribute();
    void on_connect();
    void on_connect_dragged(const QString& src, const QString& dst);
    void on_disconnect();
    void on_arrange();
    void on_connection_row_chosen();
    void on_conn_kind_chosen();

    // The reason `SetModuleKind` refused, in the user's words. The command returns one of two
    // error values for four different situations, and "that kind cannot do what this module is
    // doing" is not an answer anybody can act on. This reads the model - which an editor may -
    // to say WHICH thing is in the way, and falls back to the command's own word when it cannot
    // tell. It is only ever used to elaborate on a refusal that has already happened.
    QString why_kind_refused(const model::Module& mod, model::ModuleKind kind) const;
    // A name no module of this node model has: `module_1`, `module_2`. The user renames it; what
    // matters is that adding twice does not collide.
    std::string fresh_module_name() const;
    std::string fresh_connection_name() const;

    NodeDiagram* diagram_ = nullptr;
    QLabel* status_ = nullptr;
    QLabel* module_caption_ = nullptr;
    QComboBox* node_model_box_ = nullptr;
    QComboBox* kind_box_ = nullptr;
    QComboBox* process_box_ = nullptr;
    QLineEdit* new_name_ = nullptr;
    QComboBox* new_kind_ = nullptr;
    QComboBox* new_process_ = nullptr;
    QTableWidget* attrs_ = nullptr;
    QLineEdit* attr_name_ = nullptr;
    QComboBox* attr_type_ = nullptr;
    QLineEdit* attr_value_ = nullptr;
    QTableWidget* conns_ = nullptr;
    QComboBox* conn_kind_ = nullptr;
    QComboBox* conn_src_ = nullptr;
    QComboBox* conn_dst_ = nullptr;
    QSpinBox* src_index_ = nullptr;
    QSpinBox* dst_index_ = nullptr;
    QLineEdit* src_stat_ = nullptr;
    QLineEdit* dst_stat_ = nullptr;

    QAction* add_module_ = nullptr;
    QAction* delete_module_ = nullptr;
    QAction* rename_module_ = nullptr;
    QAction* add_attr_ = nullptr;
    QAction* clear_attr_ = nullptr;
    QAction* connect_ = nullptr;
    QAction* disconnect_ = nullptr;
    QAction* arrange_ = nullptr;
    QAction* zoom_in_ = nullptr;
    QAction* zoom_out_ = nullptr;
    QAction* zoom_fit_ = nullptr;

    NamePrompt name_prompt_;
    // True while this editor is writing into its own widgets, so that a programmatic
    // `setCurrentIndex` does not look like the user choosing something and submit a command.
    bool updating_ = false;
    // What each combo box was built from, so the cheap question can be asked first.
    std::vector<std::string> node_model_shape_;
    std::vector<std::string> process_shape_;
    std::vector<std::string> module_shape_;
};

}  // namespace netlab::ui::node
