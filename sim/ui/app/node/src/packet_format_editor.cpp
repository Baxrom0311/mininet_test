#include "netlab/ui/node/packet_format_editor.hpp"

#include <QAction>
#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QSignalBlocker>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>
#include <memory>
#include <optional>
#include <utility>

#include "netlab/ui/packet_commands.hpp"

namespace netlab::ui::node {
namespace {

constexpr model::FieldType kTypes[] = {model::FieldType::Integer, model::FieldType::Float,
                                       model::FieldType::Bytes, model::FieldType::Packet};

// The validator's own ceiling for a bytes field, which is also the widest any field may be.
constexpr std::uint32_t kMaxBytesFieldBits = 1u << 24;

// The width a type STARTS at when the user picks it, so the form is never showing a width that
// is refused for the type beside it. Not a guess at what they want - just a legal value.
std::uint32_t default_bits(model::FieldType t) {
    switch (t) {
        case model::FieldType::Integer: return 8;
        case model::FieldType::Float: return 32;
        case model::FieldType::Bytes: return 8;
        case model::FieldType::Packet: return 0;
    }
    return 0;
}

std::optional<std::uint32_t> parse_bits(const QString& text) {
    bool ok = false;
    const qlonglong n = text.trimmed().toLongLong(&ok);
    if (!ok || n < 0 || n > static_cast<qlonglong>(kMaxBytesFieldBits)) return std::nullopt;
    return static_cast<std::uint32_t>(n);
}

// Whether a list still has exactly the names a combo box was built from, without building a
// second list to compare against. See the same helper in node_editor.cpp and
// `sim/docs/ui-node.md` 7.2 for what the obvious version measured at.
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

void fill_combo(QComboBox* box, const std::vector<std::string>& names) {
    const QSignalBlocker block(box);
    const QString was = box->currentText();
    box->clear();
    for (const std::string& n : names) box->addItem(QString::fromStdString(n));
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

PacketFormatEditor::PacketFormatEditor(DocumentHost& host, QWidget* parent)
    : Editor(host, parent) {
    setObjectName(QStringLiteral("packet.editor"));

    add_field_ = new QAction(QStringLiteral("Add field"), this);
    add_field_->setObjectName(QStringLiteral("packet.add_field"));
    delete_field_ = new QAction(QStringLiteral("Delete field"), this);
    delete_field_->setObjectName(QStringLiteral("packet.delete_field"));
    apply_ = new QAction(QStringLiteral("Apply to field"), this);
    apply_->setObjectName(QStringLiteral("packet.apply"));
    move_up_ = new QAction(QStringLiteral("Move up"), this);
    move_up_->setObjectName(QStringLiteral("packet.move_up"));
    move_down_ = new QAction(QStringLiteral("Move down"), this);
    move_down_->setObjectName(QStringLiteral("packet.move_down"));

    stack_ = new FieldStack(host, this);
    status_ = new QLabel(this);
    status_->setObjectName(QStringLiteral("packet.status"));
    status_->setWordWrap(true);
    total_ = new QLabel(this);
    total_->setObjectName(QStringLiteral("packet.total"));
    total_->setWordWrap(true);

    format_box_ = new QComboBox(this);
    format_box_->setObjectName(QStringLiteral("packet.format"));

    field_caption_ = new QLabel(QStringLiteral("No field selected"), this);
    field_caption_->setObjectName(QStringLiteral("packet.field_name"));

    new_name_ = new QLineEdit(this);
    new_name_->setObjectName(QStringLiteral("packet.new_name"));
    new_name_->setPlaceholderText(QStringLiteral("a name, or leave empty for field_1"));
    new_type_ = new QComboBox(this);
    new_type_->setObjectName(QStringLiteral("packet.new_type"));
    new_bits_ = new QLineEdit(this);
    new_bits_->setObjectName(QStringLiteral("packet.new_bits"));
    new_ref_ = new QComboBox(this);
    new_ref_->setObjectName(QStringLiteral("packet.new_ref"));

    type_ = new QComboBox(this);
    type_->setObjectName(QStringLiteral("packet.type"));
    bits_ = new QLineEdit(this);
    bits_->setObjectName(QStringLiteral("packet.bits"));
    ref_ = new QComboBox(this);
    ref_->setObjectName(QStringLiteral("packet.ref"));
    for (const model::FieldType t : kTypes) {
        new_type_->addItem(QString::fromLatin1(ui::describe(t)), static_cast<int>(t));
        type_->addItem(QString::fromLatin1(ui::describe(t)), static_cast<int>(t));
    }
    new_bits_->setText(QString::number(default_bits(model::FieldType::Integer)));

    auto* side = new QVBoxLayout;
    auto* which = new QFormLayout;
    which->addRow(QStringLiteral("Packet format"), format_box_);
    side->addLayout(which);

    auto* new_group = new QGroupBox(QStringLiteral("New field"), this);
    auto* new_form = new QFormLayout(new_group);
    new_form->addRow(QStringLiteral("Name"), new_name_);
    new_form->addRow(QStringLiteral("Type"), new_type_);
    new_form->addRow(QStringLiteral("Bits"), new_bits_);
    new_form->addRow(QStringLiteral("Carries format"), new_ref_);
    new_form->addRow(button_for(add_field_));
    side->addWidget(new_group);

    auto* field_group = new QGroupBox(QStringLiteral("Selected field"), this);
    auto* field_form = new QFormLayout(field_group);
    field_form->addRow(field_caption_);
    field_form->addRow(QStringLiteral("Type"), type_);
    field_form->addRow(QStringLiteral("Bits"), bits_);
    field_form->addRow(QStringLiteral("Carries format"), ref_);
    field_form->addRow(button_for(apply_));
    auto* buttons = new QHBoxLayout;
    buttons->addWidget(button_for(move_up_));
    buttons->addWidget(button_for(move_down_));
    buttons->addWidget(button_for(delete_field_));
    field_form->addRow(buttons);
    side->addWidget(field_group);
    side->addStretch(1);

    auto* left = new QVBoxLayout;
    left->addWidget(total_);
    left->addWidget(stack_, 1);
    left->addWidget(status_);

    auto* columns = new QHBoxLayout(this);
    columns->addLayout(left, 3);
    columns->addLayout(side, 2);

    connect(format_box_, &QComboBox::currentIndexChanged, this,
            &PacketFormatEditor::on_format_chosen);
    connect(stack_, &FieldStack::selection_changed, this,
            &PacketFormatEditor::on_selection_changed);
    connect(stack_, &FieldStack::reorder_requested, this, &PacketFormatEditor::on_reorder);
    connect(stack_, &FieldStack::status_message, this, &PacketFormatEditor::say);
    connect(add_field_, &QAction::triggered, this, &PacketFormatEditor::on_add_field);
    connect(delete_field_, &QAction::triggered, this, &PacketFormatEditor::on_delete_field);
    connect(apply_, &QAction::triggered, this, &PacketFormatEditor::on_apply);
    connect(move_up_, &QAction::triggered, this, [this] { on_move(-1); });
    connect(move_down_, &QAction::triggered, this, [this] { on_move(1); });
    connect(new_type_, &QComboBox::currentIndexChanged, this,
            &PacketFormatEditor::on_new_type_chosen);
    connect(type_, &QComboBox::currentIndexChanged, this, &PacketFormatEditor::on_type_chosen);

    rebuild(true);
}

PacketFormatEditor::~PacketFormatEditor() = default;

QList<QAction*> PacketFormatEditor::menu_actions() const {
    return {add_field_, apply_, move_up_, move_down_, delete_field_};
}

QString PacketFormatEditor::status_text() const { return status_->text(); }
QString PacketFormatEditor::total_text() const { return total_->text(); }

std::string PacketFormatEditor::packet_format() const { return stack_->packet_format(); }

void PacketFormatEditor::open_packet_format(const std::string& name) {
    stack_->set_packet_format(name);
    sync_format_box();
    refresh_ref_boxes();
    refresh_field_panel();
    refresh_total();
    refresh_actions();
}

const model::PacketFormat* PacketFormatEditor::current() const {
    const std::string& name = stack_->packet_format();
    for (const model::PacketFormat& pf : model().packet_formats) {
        if (pf.name == name) return &pf;
    }
    return nullptr;
}

std::size_t PacketFormatEditor::namesakes(const std::string& field) const {
    const model::PacketFormat* pf = current();
    if (pf == nullptr) return 0;
    std::size_t n = 0;
    for (const model::PacketField& f : pf->fields) {
        if (f.name == field) ++n;
    }
    return n;
}

const model::PacketField* PacketFormatEditor::selected_field() const {
    const model::PacketFormat* pf = current();
    if (pf == nullptr || stack_->selected().empty()) return nullptr;
    for (const model::PacketField& f : pf->fields) {
        if (f.name == stack_->selected()) return &f;
    }
    return nullptr;
}

void PacketFormatEditor::document_changed(ChangeScope scope) {
    if (scope == ChangeScope::Metadata) return;
    rebuild(scope == ChangeScope::Reloaded);
}

void PacketFormatEditor::rebuild(bool reloaded) {
    if (reloaded) {
        stack_->document_reloaded();
        format_shape_.clear();
        say(QString());
    }
    refresh_format_box();
    if (current() == nullptr && !model().packet_formats.empty()) {
        stack_->set_packet_format(model().packet_formats.front().name);
    }
    stack_->rebuild();
    sync_format_box();
    refresh_ref_boxes();
    refresh_field_panel();
    refresh_total();
    refresh_actions();
}

void PacketFormatEditor::refresh_format_box() {
    if (same_names(model().packet_formats, format_shape_)) return;  // the cheap question first
    format_shape_ = names_of(model().packet_formats);
    const std::vector<std::string>& names = format_shape_;
    const bool was = updating_;
    updating_ = true;
    fill_combo(format_box_, names);
    // The two "carries format" combos list the same names, so they are refilled here and not
    // once per refresh: a document with a thousand formats in it would otherwise rebuild two
    // thousand-item combo boxes on every keystroke.
    fill_combo(new_ref_, names);
    fill_combo(ref_, names);
    updating_ = was;
}

void PacketFormatEditor::sync_format_box() {
    const bool was = updating_;
    updating_ = true;
    const int at = format_box_->findText(QString::fromStdString(stack_->packet_format()));
    if (at >= 0) format_box_->setCurrentIndex(at);
    updating_ = was;
}

void PacketFormatEditor::refresh_ref_boxes() {
    const bool was = updating_;
    updating_ = true;
    const bool new_is_packet =
        new_type_->currentData().toInt() == static_cast<int>(model::FieldType::Packet);
    new_ref_->setEnabled(new_is_packet);
    new_bits_->setEnabled(!new_is_packet);
    const bool is_packet = type_->currentData().toInt() == static_cast<int>(model::FieldType::Packet);
    ref_->setEnabled(is_packet && selected_field() != nullptr);
    bits_->setEnabled(!is_packet && selected_field() != nullptr);
    updating_ = was;
}

void PacketFormatEditor::refresh_field_panel() {
    const bool was = updating_;
    updating_ = true;
    const model::PacketField* f = selected_field();
    if (f == nullptr) {
        field_caption_->setText(QStringLiteral("No field selected"));
        type_->setEnabled(false);
        bits_->setEnabled(false);
        ref_->setEnabled(false);
        bits_->clear();
        updating_ = was;
        return;
    }
    const std::optional<std::size_t> at = stack_->selected_position();
    QString caption = QStringLiteral("%1 (field %2 of %3)")
                          .arg(QString::fromStdString(f->name))
                          .arg(at.has_value() ? *at + 1 : 0)
                          .arg(current() == nullptr ? 0 : current()->fields.size());
    // A field is addressed BY NAME - `DeleteField`, `SetFieldType` and `SetFieldWidth` all
    // search for one - and a document the validator refuses can carry two fields of one name.
    // Every one of those commands then finds the FIRST, so a click on the second selects the
    // first (which is what the stack highlights) and the second cannot be edited from here at
    // all. That is a limit, and a limit the user is told about beats a button that quietly
    // edits a field they were not pointing at.
    if (const std::size_t n = namesakes(f->name); n > 1) {
        caption += QStringLiteral(" — %1 fields of this format are called '%2', which a model "
                                  "file cannot carry; only the first can be edited here")
                       .arg(n)
                       .arg(QString::fromStdString(f->name));
    }
    type_->setEnabled(true);
    const int row = type_->findData(static_cast<int>(f->type));
    if (row >= 0) type_->setCurrentIndex(row);
    bits_->setText(QString::number(f->bits));
    // SET, not "set when found". `Apply to field` submits what this combo says, so a selection
    // left over from the previous field is an edit nobody asked for: a field carrying a format
    // the document has lost would otherwise read as carrying whichever format happened to be
    // selected, and one press of Apply - meaning "change nothing" - would point it there for
    // real. `findText` gives -1 for a name the list does not hold, which shows nothing.
    const int ref_row = ref_->findText(QString::fromStdString(f->format_ref));
    ref_->setCurrentIndex(ref_row);
    if (ref_row < 0 && !f->format_ref.empty()) {
        // The one case the stack also marks "no such format". Saying it here as well is what
        // keeps the empty combo from reading as "carries nothing".
        caption += QStringLiteral(" — carries '%1', which is not a format of this document")
                       .arg(QString::fromStdString(f->format_ref));
    }
    field_caption_->setText(caption);
    const bool is_packet = f->type == model::FieldType::Packet;
    bits_->setEnabled(!is_packet);
    ref_->setEnabled(is_packet);
    updating_ = was;
}

void PacketFormatEditor::refresh_total() {
    const model::PacketFormat* pf = current();
    if (pf == nullptr) {
        total_->setText(QStringLiteral("No packet format selected"));
        return;
    }
    const ui::FormatWidth w = stack_->layout().total;
    // All THREE things, always, because two of them change what the first one means. A number
    // on its own would be a lie for a variable-length format and meaningless for a cyclic one.
    QString text = QStringLiteral("%1: %2 bits").arg(QString::fromStdString(pf->name)).arg(w.bits);
    if (w.bits % 8 == 0 && !w.cyclic) {
        text += QStringLiteral(" (%1 bytes)").arg(w.bits / 8);
    } else if (!w.cyclic) {
        // The thing the ruler exists to show: a header that is not a whole number of bytes.
        text += QStringLiteral(" — not a whole number of bytes");
    }
    if (w.variable) {
        text += QStringLiteral(" · VARIABLE LENGTH: that is the fixed part only");
    }
    if (w.cyclic) {
        text += QStringLiteral(" · CONTAINS ITSELF: this format has no finite size and the "
                               "document cannot be saved until a field carrying it is changed");
    }
    total_->setText(text);
}

void PacketFormatEditor::refresh_actions() {
    const model::PacketFormat* pf = current();
    const model::PacketField* f = selected_field();
    const std::optional<std::size_t> at = stack_->selected_position();
    add_field_->setEnabled(pf != nullptr);
    delete_field_->setEnabled(f != nullptr);
    apply_->setEnabled(f != nullptr);
    move_up_->setEnabled(at.has_value() && *at > 0);
    move_down_->setEnabled(at.has_value() && pf != nullptr && *at + 1 < pf->fields.size());
}

void PacketFormatEditor::say(const QString& text) { status_->setText(text); }

// --- what the user did ---------------------------------------------------------------------

void PacketFormatEditor::on_format_chosen() {
    if (updating_) return;
    open_packet_format(format_box_->currentText().toStdString());
    say(QString());
}

void PacketFormatEditor::on_selection_changed() {
    refresh_field_panel();
    refresh_total();
    refresh_actions();
    Selection s;
    if (!stack_->selected().empty()) {
        s.kind = Selection::Kind::Field;
        s.object = stack_->selected();
        s.container = stack_->packet_format();
    }
    report_selection(s);
}

void PacketFormatEditor::on_new_type_chosen() {
    if (updating_) return;
    const auto type = static_cast<model::FieldType>(new_type_->currentData().toInt());
    const bool was = updating_;
    updating_ = true;
    new_bits_->setText(QString::number(default_bits(type)));
    updating_ = was;
    refresh_ref_boxes();
}

void PacketFormatEditor::on_type_chosen() {
    if (updating_) return;
    // Choosing a type here does NOT submit anything: a type change carries a width with it
    // (`ui::SetFieldType` says why), and the width the user wants is the next thing they type.
    // `Apply to field` is what submits. The form's width is moved to one that is legal for the
    // new type so that the button is never pressed on a combination the command refuses.
    const auto type = static_cast<model::FieldType>(type_->currentData().toInt());
    const model::PacketField* f = selected_field();
    const bool keep = f != nullptr && f->type == type;
    const bool was = updating_;
    updating_ = true;
    if (!keep) bits_->setText(QString::number(default_bits(type)));
    updating_ = was;
    refresh_ref_boxes();
}

void PacketFormatEditor::on_add_field() {
    const model::PacketFormat* pf = current();
    if (pf == nullptr) {
        say(QStringLiteral("Choose a packet format first."));
        return;
    }
    model::PacketField f;
    const QString typed = new_name_->text().trimmed();
    f.name = typed.isEmpty() ? fresh_field_name() : typed.toStdString();
    f.type = static_cast<model::FieldType>(new_type_->currentData().toInt());
    if (f.type == model::FieldType::Packet) {
        f.bits = 0;
        f.format_ref = new_ref_->currentText().toStdString();
    } else {
        const std::optional<std::uint32_t> bits = parse_bits(new_bits_->text());
        if (!bits.has_value()) {
            say(why_width_refused(f.type, new_bits_->text()));
            return;
        }
        f.bits = *bits;
    }
    const EditError e =
        submit(std::make_unique<ui::AddField>(stack_->packet_format(), f));
    if (e == EditError::Ok) {
        new_name_->clear();
        stack_->select(f.name);
        // A field is APPENDED, because a field's position is its position in the header:
        // inserting one in the middle is a different packet on the wire. `Move up` is how it
        // gets somewhere else, deliberately.
        say(QStringLiteral("Added %1 at the end of the header.")
                .arg(QString::fromStdString(f.name)));
        return;
    }
    switch (e) {
        case EditError::NameInUse:
            say(QStringLiteral("This format already has a field called '%1'.")
                    .arg(QString::fromStdString(f.name)));
            break;
        case EditError::NameInvalid:
            say(QStringLiteral("'%1' is not a name a model file can carry.")
                    .arg(QString::fromStdString(f.name)));
            break;
        case EditError::ValueInvalid:
            say(f.type == model::FieldType::Packet
                    ? QStringLiteral("A field that carries a packet needs a format to carry.")
                    : why_width_refused(f.type, new_bits_->text()));
            break;
        case EditError::WouldCycle:
            say(QStringLiteral("'%1' would make this format contain itself, which has no finite "
                               "size.")
                    .arg(new_ref_->currentText()));
            break;
        case EditError::NoSuchObject:
            say(QStringLiteral("This document has no packet format called '%1'.")
                    .arg(new_ref_->currentText()));
            break;
        default:
            say(QStringLiteral("Could not add the field: %1.")
                    .arg(QString::fromLatin1(ui::describe(e))));
            break;
    }
}

void PacketFormatEditor::on_delete_field() {
    const model::PacketField* f = selected_field();
    if (f == nullptr) {
        say(QStringLiteral("Select a field first."));
        return;
    }
    const std::string name = f->name;
    const EditError e = submit(std::make_unique<ui::DeleteField>(stack_->packet_format(), name));
    say(e == EditError::Ok
            ? QStringLiteral("Deleted %1. Every field after it moved up one, which is a "
                             "different header on the wire.")
                  .arg(QString::fromStdString(name))
            : QStringLiteral("Could not delete %1: %2.")
                  .arg(QString::fromStdString(name), QString::fromLatin1(ui::describe(e))));
}

void PacketFormatEditor::on_apply() {
    const model::PacketField* f = selected_field();
    if (f == nullptr) {
        say(QStringLiteral("Select a field first."));
        return;
    }
    const model::PacketField before = *f;  // the command is about to move the model under it
    const auto type = static_cast<model::FieldType>(type_->currentData().toInt());
    const std::string ref =
        type == model::FieldType::Packet ? ref_->currentText().toStdString() : std::string();
    if (type == model::FieldType::Packet && ref.empty()) {
        // Nothing is named, so there is nothing to submit - and the one way to get here with a
        // field that already IS a packet field is a `format_ref` the document does not hold.
        // Submitting the empty name would be refused anyway; saying which name is missing is
        // what the user can act on.
        say(before.type == model::FieldType::Packet && !before.format_ref.empty()
                ? QStringLiteral("%1 carries '%2', which is not a format of this document. "
                                 "Choose the format it should carry.")
                      .arg(QString::fromStdString(before.name),
                           QString::fromStdString(before.format_ref))
                : QStringLiteral("A field that carries a packet needs a format to carry."));
        refresh_field_panel();
        return;
    }
    std::uint32_t bits = 0;
    if (type != model::FieldType::Packet) {
        const std::optional<std::uint32_t> typed = parse_bits(bits_->text());
        if (!typed.has_value()) {
            say(why_width_refused(type, bits_->text()));
            refresh_field_panel();
            return;
        }
        bits = *typed;
    }

    // Two commands, and which one this is matters: `SetFieldType` carries a width and a
    // `format_ref` with it because no width is legal for every type, while `SetFieldWidth`
    // alone is what a user changing 8 bits to 16 is doing, and it says so in the undo menu.
    EditError e = EditError::NothingToDo;
    if (type != before.type || ref != before.format_ref) {
        e = submit(std::make_unique<ui::SetFieldType>(stack_->packet_format(), before.name, type,
                                                      bits, ref));
    } else if (bits != before.bits) {
        e = submit(std::make_unique<ui::SetFieldWidth>(stack_->packet_format(), before.name, bits));
    } else {
        say(QStringLiteral("%1 is already a %2 of %3 bits.")
                .arg(QString::fromStdString(before.name),
                     QString::fromLatin1(ui::describe(type)))
                .arg(bits));
        return;
    }
    if (e == EditError::Ok) {
        say(type == model::FieldType::Packet
                ? QStringLiteral("%1 now carries the format '%2'.")
                      .arg(QString::fromStdString(before.name), QString::fromStdString(ref))
                : QStringLiteral("%1 is now a %2 of %3 bits.")
                      .arg(QString::fromStdString(before.name),
                           QString::fromLatin1(ui::describe(type)))
                      .arg(bits));
        return;
    }
    switch (e) {
        case EditError::ValueInvalid:
            say(type == model::FieldType::Packet
                    ? QStringLiteral("A field that carries a packet needs a format to carry.")
                    : why_width_refused(type, bits_->text()));
            break;
        case EditError::WouldCycle:
            say(QStringLiteral("'%1' would make '%2' contain itself, which has no finite size.")
                    .arg(ref_->currentText(), QString::fromStdString(stack_->packet_format())));
            break;
        case EditError::NoSuchObject:
            say(QStringLiteral("This document has no packet format called '%1'.")
                    .arg(ref_->currentText()));
            break;
        default:
            say(QStringLiteral("Could not change %1: %2.")
                    .arg(QString::fromStdString(before.name),
                         QString::fromLatin1(ui::describe(e))));
            break;
    }
    // The form is showing a type the document does not hold; put it back.
    refresh_field_panel();
}

void PacketFormatEditor::on_move(int delta) {
    const std::optional<std::size_t> at = stack_->selected_position();
    const model::PacketFormat* pf = current();
    if (!at.has_value() || pf == nullptr) {
        say(QStringLiteral("Select a field first."));
        return;
    }
    const std::ptrdiff_t to = static_cast<std::ptrdiff_t>(*at) + delta;
    if (to < 0 || to >= static_cast<std::ptrdiff_t>(pf->fields.size())) return;
    on_reorder(*at, static_cast<std::size_t>(to));
}

void PacketFormatEditor::on_reorder(std::size_t from, std::size_t to) {
    const model::PacketFormat* pf = current();
    if (pf == nullptr) return;
    const EditError e =
        submit(std::make_unique<ui::ReorderField>(stack_->packet_format(), from, to));
    if (e == EditError::Ok) {
        say(QStringLiteral("Moved field %1 to position %2. The header on the wire changed.")
                .arg(from + 1)
                .arg(to + 1));
        return;
    }
    say(QStringLiteral("Could not move that field: %1.")
            .arg(QString::fromLatin1(ui::describe(e))));
}

QString PacketFormatEditor::why_width_refused(model::FieldType type, const QString& typed) const {
    switch (type) {
        case model::FieldType::Integer:
            return QStringLiteral("An integer field is 1 to 64 bits wide; '%1' is not.").arg(typed);
        case model::FieldType::Float:
            return QStringLiteral("A float field is 32 or 64 bits wide; '%1' is not.").arg(typed);
        case model::FieldType::Bytes:
            return QStringLiteral("A bytes field is a whole number of bytes - a multiple of 8, up "
                                  "to %1 bits - and 0 means 'the rest of the packet'. '%2' is not.")
                .arg(kMaxBytesFieldBits)
                .arg(typed);
        case model::FieldType::Packet:
            return QStringLiteral("A field that carries a packet has no width of its own: its "
                                  "width is the width of the format it carries.");
    }
    return QStringLiteral("'%1' is not a width this field can have.").arg(typed);
}

std::string PacketFormatEditor::fresh_field_name() const {
    const model::PacketFormat* pf = current();
    if (pf == nullptr) return "field_1";
    std::vector<std::string> taken = names_of(pf->fields);
    std::sort(taken.begin(), taken.end());
    for (std::size_t i = 1;; ++i) {
        const std::string candidate = "field_" + std::to_string(i);
        if (!std::binary_search(taken.begin(), taken.end(), candidate)) return candidate;
    }
}

}  // namespace netlab::ui::node
