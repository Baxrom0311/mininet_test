// The attribute inspector: the one widget every editor needs and none should write twice.
//
// It is a property sheet driven entirely by `model::AttrDef`. The attribute's declared type
// decides the editor - a bool gets a check box, an enum gets its symbol list, a compound and a
// list get children, so the sheet is a tree - and an edit produces a `ui::SetAttr` command on
// the ROOT attribute carrying the whole new value, which is how a nested field can be edited
// through a command set that has one attribute command. Nothing here writes to the model.
//
// Which attributes an object has is not a question the inspector answers: a node's attributes
// are its node model's `attributes`, a link's are its link model's. Which of them can be EDITED
// is `model::validate`'s rule, not ours - an instance assignment is only legal for an attribute
// that is `promoted` and not `derived` (see `check_assignment` in the model module) - so the
// rest are shown read-only rather than offered and then refused.
#pragma once

#include <QString>
#include <QStringList>
#include <QWidget>
#include <cstddef>
#include <string>
#include <vector>

#include "netlab/model/model.hpp"
#include "netlab/ui/frame/host.hpp"
#include "netlab/ui/frame/selection.hpp"

class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace netlab::ui::frame {

// One hop from an attribute's value towards a nested one: a compound field by name, or a list
// element by position. A row of the sheet is a root attribute name plus a sequence of these,
// which is also what its textual path spells out: "routes[2].metric" is {index 2}, {"metric"}.
struct AttrStep {
    bool is_index = false;
    std::size_t index = 0;
    std::string field;
};

class AttributeInspector final : public QWidget {
    Q_OBJECT

public:
    explicit AttributeInspector(DocumentHost& host, QWidget* parent = nullptr);
    ~AttributeInspector() override;

    // What the sheet is showing. `Selection::Kind::Node` and `Link` have attribute interfaces in
    // this format; the inner kinds do not yet (see sim/docs/ui-frame.md, "not done").
    void set_target(const Selection& s);
    const Selection& target() const { return target_; }

    // Re-read the model. Called by the frame after every edit. When the set of rows has not
    // changed - which a value edit never does, because the schema decides the rows - the values
    // are updated in place and no widget is destroyed, so this is safe to call from inside an
    // editor widget's own signal.
    void refresh();

    // --- addressing a row ----------------------------------------------------------------
    //
    // A row's path is its attribute name followed by compound field names and list indices:
    // "window", "window.size", "routes[2].metric". These are the handles a test uses, and the
    // handle a later editor would use to jump to one attribute.

    QStringList rows() const;
    // The editing widget for a row: QCheckBox (bool), QComboBox (enum), QLineEdit (int, double,
    // string). Null when the row is a compound, a list, or read-only.
    QWidget* editor_for(const QString& path) const;

    // Lists change length, which no value editor can express. Both return false if the path is
    // not an editable list, if the index is out of range, or if the command was refused.
    bool append_list_item(const QString& path);
    bool remove_list_item(const QString& path, std::size_t index);

    // Objects reachable through the inspector: the add/remove buttons for the current row.
    QToolButton* add_item_button() const { return add_button_; }
    QToolButton* remove_item_button() const { return remove_button_; }
    // The path of the row the user is on, empty if none.
    QString current_path() const;

private:
    // Which root attribute a row belongs to, and where that attribute sat in the model's two
    // lists when the row was built. The positions are HINTS, checked against the name before
    // they are used and falling back to a scan when they miss: without them, reading one row's
    // value costs a scan of the whole attribute interface, so putting n rows on screen costs
    // n scans - quadratic, and measurably so (a node model with 4000 attributes took 2.5 s to
    // show and 1.2 s per refresh, which is per EDIT).
    struct RootRef {
        std::string name;
        std::size_t def_at = 0;   // position in the node/link model's `attributes`
        std::size_t attr_at = 0;  // position in the object's own `attrs`
    };

    struct Row {
        QString path;
        RootRef root;
        std::vector<AttrStep> steps;
        model::AttrDef def;      // the definition of THIS row's value, not of the root
        bool editable = false;   // promoted, not derived, and a leaf kind
        // Whether an instance assignment to this row's ROOT attribute is legal at all. It is the
        // root's `promoted`/`derived` pair and nothing else, because that is all
        // `model::validate`'s `check_assignment` reads - it never descends into a compound's
        // fields. A nested field's own flags therefore say nothing about what may be edited, and
        // this is the flag the list buttons have to go by.
        bool writable = false;
        bool is_list = false;
        // For a list row, how many elements the row's children were built from. Not the number
        // of child items: past the row limit those differ.
        std::size_t list_items = 0;
        QTreeWidgetItem* item = nullptr;
        QWidget* editor = nullptr;
    };

    void rebuild();
    void update_in_place();
    void sync_buttons();
    // True when the model no longer has the shape the rows were built from: a list grew or
    // shrank. The schema is checked separately, by comparing the definitions themselves.
    bool list_shape_changed() const;
    void build_rows(QTreeWidgetItem* parent, const QString& label, const QString& path,
                    const RootRef& root, std::vector<AttrStep> steps, const model::AttrDef& def,
                    bool editable, int depth);
    QWidget* make_editor(std::size_t row_index);
    // Submits a `ui::SetAttr` carrying the root attribute's whole value with this row's value
    // replaced by `leaf`. False when the model's shape does not admit the row's path, which
    // happens only for a document the validator has already rejected.
    bool write_row(const Row& row, const model::Value& leaf);
    void commit(std::size_t row_index);

    const Row* find_row(const QString& path) const;
    // The value this row currently shows, taken from the model, or from the schema's default
    // when the object carries no assignment for it.
    model::Value row_value(const Row& row) const;
    // The attribute list of the target object, null when there is no such object.
    const std::vector<model::NamedValue>* target_attrs() const;
    const std::vector<model::AttrDef>* target_defs() const;

    DocumentHost& host_;
    Selection target_;
    QTreeWidget* tree_ = nullptr;
    QToolButton* add_button_ = nullptr;
    QToolButton* remove_button_ = nullptr;
    std::vector<Row> rows_;
    // What the current rows were built from. A refresh that finds either of these changed has to
    // rebuild rather than write new values into the widgets of the old shape.
    Selection built_target_;
    std::vector<model::AttrDef> built_defs_;
    // Set while a widget's value is being written from the model, so that the signal it emits is
    // not mistaken for a user edit and sent back as a command.
    bool updating_ = false;
};

}  // namespace netlab::ui::frame
