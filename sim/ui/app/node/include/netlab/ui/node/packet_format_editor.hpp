// The packet format editor: the shape of the packets that travel between nodes.
//
// One `model::PacketFormat` at a time - its fields as a stack of boxes whose width on screen is
// the field's width in bits - with the format's total width shown as the three things
// `ui::FormatWidth` reports and not as one number: how many bits of it are FIXED, whether it is
// VARIABLE length (so that number is the fixed part only), and whether it is CYCLIC, which is a
// format that contains itself. The validator refuses the last of those; this editor can be
// holding one between two commands and draws it rather than hanging on it.
//
// `FieldStack` owns the drawing and the pointer; this class owns which format is open, which
// commands a gesture turns into, and what the user is told when an edit is refused.
#pragma once

#include <QList>
#include <QString>
#include <cstddef>
#include <string>
#include <vector>

#include "netlab/ui/frame/editor.hpp"
#include "netlab/ui/node/field_stack.hpp"

class QAction;
class QComboBox;
class QLabel;
class QLineEdit;

namespace netlab::ui::node {

using frame::ChangeScope;
using frame::DocumentHost;
using frame::Editor;
using frame::Selection;

class PacketFormatEditor final : public Editor {
    Q_OBJECT

public:
    explicit PacketFormatEditor(DocumentHost& host, QWidget* parent = nullptr);
    ~PacketFormatEditor() override;

    QString tab_title() const override { return QStringLiteral("Packet"); }
    QString menu_title() const override { return QStringLiteral("Packet format"); }
    void document_changed(ChangeScope scope) override;
    QList<QAction*> menu_actions() const override;

    FieldStack* stack() const { return stack_; }

    std::string packet_format() const;
    void open_packet_format(const std::string& name);

    // --- what a test reads instead of looking at the window --------------------------------

    QString status_text() const;
    // The ruler's read-out: the three things `FormatWidth` says, as one line.
    QString total_text() const;

    QComboBox* format_box() const { return format_box_; }
    QLineEdit* new_name_field() const { return new_name_; }
    QComboBox* new_type_box() const { return new_type_; }
    QLineEdit* new_bits_field() const { return new_bits_; }
    QComboBox* new_ref_box() const { return new_ref_; }
    QComboBox* type_box() const { return type_; }
    QLineEdit* bits_field() const { return bits_; }
    QComboBox* ref_box() const { return ref_; }

    QAction* action_add_field() const { return add_field_; }
    QAction* action_delete_field() const { return delete_field_; }
    QAction* action_apply() const { return apply_; }
    QAction* action_move_up() const { return move_up_; }
    QAction* action_move_down() const { return move_down_; }

private:
    const model::PacketFormat* current() const;
    const model::PacketField* selected_field() const;
    // How many fields of the open format carry this name. More than one is a document
    // `model::validate` refuses, and every by-name command in `sim/ui/core` then addresses the
    // first of them - so the view has to say so rather than let a button act on a field the
    // user was not pointing at.
    std::size_t namesakes(const std::string& field) const;

    void rebuild(bool reloaded);
    void refresh_format_box();
    void sync_format_box();
    void refresh_ref_boxes();
    void refresh_field_panel();
    void refresh_total();
    void refresh_actions();
    void say(const QString& text);

    void on_format_chosen();
    void on_selection_changed();
    void on_add_field();
    void on_delete_field();
    void on_apply();
    void on_move(int delta);
    void on_reorder(std::size_t from, std::size_t to);
    void on_new_type_chosen();
    void on_type_chosen();

    // Why a width was refused, in the user's words. `ValueInvalid` covers four different rules
    // - one per field type - and "that value is not valid" is not something a user can act on.
    QString why_width_refused(model::FieldType type, const QString& typed) const;
    std::string fresh_field_name() const;

    FieldStack* stack_ = nullptr;
    QLabel* status_ = nullptr;
    QLabel* total_ = nullptr;
    QLabel* field_caption_ = nullptr;
    QComboBox* format_box_ = nullptr;
    QLineEdit* new_name_ = nullptr;
    QComboBox* new_type_ = nullptr;
    QLineEdit* new_bits_ = nullptr;
    QComboBox* new_ref_ = nullptr;
    QComboBox* type_ = nullptr;
    QLineEdit* bits_ = nullptr;
    QComboBox* ref_ = nullptr;

    QAction* add_field_ = nullptr;
    QAction* delete_field_ = nullptr;
    QAction* apply_ = nullptr;
    QAction* move_up_ = nullptr;
    QAction* move_down_ = nullptr;

    bool updating_ = false;
    std::vector<std::string> format_shape_;
};

}  // namespace netlab::ui::node
