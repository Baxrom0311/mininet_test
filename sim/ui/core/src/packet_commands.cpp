#include "netlab/ui/packet_commands.hpp"

#include <algorithm>
#include <utility>
#include <vector>

#include "edit_detail.hpp"

namespace netlab::ui {
namespace {

using model::Model;
using detail::check_name;
using detail::find_by_name;
using detail::index_of;

constexpr std::uint32_t kMaxBytesFieldBits = 1u << 24;

// The validator's width rules, in one place so that every command here refuses the same thing.
EditError check_width(model::FieldType type, std::uint32_t bits) {
    switch (type) {
        case model::FieldType::Integer:
            return (bits >= 1 && bits <= 64) ? EditError::Ok : EditError::ValueInvalid;
        case model::FieldType::Float:
            return (bits == 32 || bits == 64) ? EditError::Ok : EditError::ValueInvalid;
        case model::FieldType::Bytes:
            return (bits % 8 == 0 && bits <= kMaxBytesFieldBits) ? EditError::Ok
                                                                 : EditError::ValueInvalid;
        case model::FieldType::Packet:
            return bits == 0 ? EditError::Ok : EditError::ValueInvalid;
    }
    return EditError::KindInvalid;
}

// True when `format` holds, directly or through the formats it carries, a field of type Packet
// naming `target`. Used to refuse a containment cycle before it is written: such a format has no
// finite size, and the validator reports it as a format that contains itself.
bool contains_format(const Model& m, const std::string& format, const std::string& target,
                     std::size_t depth) {
    if (depth > m.packet_formats.size()) return true;  // already a cycle, whatever it names
    if (format == target) return true;
    const model::PacketFormat* pf = find_by_name(m.packet_formats, format);
    if (pf == nullptr) return false;
    for (const model::PacketField& f : pf->fields) {
        if (f.type != model::FieldType::Packet) continue;
        if (contains_format(m, f.format_ref, target, depth + 1)) return true;
    }
    return false;
}

// The kind of value a field of this type may carry as its default, as the validator spells it.
model::ValueKind default_kind_for(model::FieldType t) {
    switch (t) {
        case model::FieldType::Integer: return model::ValueKind::Int;
        case model::FieldType::Float: return model::ValueKind::Double;
        case model::FieldType::Bytes: return model::ValueKind::String;
        case model::FieldType::Packet: break;
    }
    return model::ValueKind::Compound;  // a packet field cannot have a default at all
}

EditError check_field(const Model& m, const model::PacketFormat& pf, const model::PacketField& f) {
    if (EditError e = check_name(f.name); e != EditError::Ok) return e;
    if (static_cast<std::uint8_t>(f.type) > static_cast<std::uint8_t>(model::FieldType::Packet)) {
        return EditError::KindInvalid;
    }
    if (EditError e = check_width(f.type, f.bits); e != EditError::Ok) return e;
    if (f.type == model::FieldType::Packet) {
        if (f.format_ref.empty()) return EditError::ValueInvalid;
        if (find_by_name(m.packet_formats, f.format_ref) == nullptr) return EditError::NoSuchObject;
        // The field is about to live in `pf`, so a cycle is "does the carried format reach back
        // to this one".
        if (contains_format(m, f.format_ref, pf.name, 0)) return EditError::WouldCycle;
        if (f.has_default) return EditError::ValueInvalid;
    } else if (!f.format_ref.empty()) {
        return EditError::ValueInvalid;
    } else if (f.has_default && f.default_value.kind != default_kind_for(f.type)) {
        return EditError::ValueInvalid;
    }
    return EditError::Ok;
}

}  // namespace

// --- AddField ----------------------------------------------------------------------------

AddField::AddField(std::string packet_format, model::PacketField field)
    : pf_(std::move(packet_format)), field_(std::move(field)) {}

AddField AddField::integer(std::string packet_format, std::string name, std::uint32_t bits) {
    model::PacketField f;
    f.name = std::move(name);
    f.type = model::FieldType::Integer;
    f.bits = bits;
    return AddField(std::move(packet_format), std::move(f));
}

std::string AddField::describe() const { return "add field " + field_.name; }

EditError AddField::apply(Model& m) {
    model::PacketFormat* pf = find_by_name(m.packet_formats, pf_);
    if (pf == nullptr) return EditError::NoSuchObject;
    if (find_by_name(pf->fields, field_.name) != nullptr) return EditError::NameInUse;
    if (EditError e = check_field(m, *pf, field_); e != EditError::Ok) return e;
    pf->fields.push_back(field_);
    return EditError::Ok;
}

void AddField::revert(Model& m) {
    if (model::PacketFormat* pf = find_by_name(m.packet_formats, pf_); pf != nullptr) {
        pf->fields.pop_back();
    }
}

// --- DeleteField -------------------------------------------------------------------------

DeleteField::DeleteField(std::string packet_format, std::string field)
    : pf_(std::move(packet_format)), field_(std::move(field)) {}

std::string DeleteField::describe() const { return "delete field " + field_; }

EditError DeleteField::apply(Model& m) {
    model::PacketFormat* pf = find_by_name(m.packet_formats, pf_);
    if (pf == nullptr) return EditError::NoSuchObject;
    const std::size_t idx = index_of(pf->fields, field_);
    if (idx == pf->fields.size()) return EditError::NoSuchObject;
    removed_ = pf->fields[idx];
    index_ = idx;
    pf->fields.erase(pf->fields.begin() + static_cast<std::ptrdiff_t>(idx));
    return EditError::Ok;
}

void DeleteField::revert(Model& m) {
    if (model::PacketFormat* pf = find_by_name(m.packet_formats, pf_); pf != nullptr) {
        pf->fields.insert(pf->fields.begin() + static_cast<std::ptrdiff_t>(index_), removed_);
    }
}

// --- SetFieldWidth -----------------------------------------------------------------------

SetFieldWidth::SetFieldWidth(std::string packet_format, std::string field, std::uint32_t bits)
    : pf_(std::move(packet_format)), field_(std::move(field)), bits_(bits) {}

std::string SetFieldWidth::describe() const {
    return "set " + field_ + " to " + std::to_string(bits_) + " bits";
}

EditError SetFieldWidth::apply(Model& m) {
    model::PacketFormat* pf = find_by_name(m.packet_formats, pf_);
    if (pf == nullptr) return EditError::NoSuchObject;
    model::PacketField* f = find_by_name(pf->fields, field_);
    if (f == nullptr) return EditError::NoSuchObject;
    if (EditError e = check_width(f->type, bits_); e != EditError::Ok) return e;
    old_bits_ = f->bits;
    f->bits = bits_;
    return EditError::Ok;
}

void SetFieldWidth::revert(Model& m) {
    model::PacketFormat* pf = find_by_name(m.packet_formats, pf_);
    if (pf == nullptr) return;
    if (model::PacketField* f = find_by_name(pf->fields, field_); f != nullptr) f->bits = old_bits_;
}

// --- SetFieldType ------------------------------------------------------------------------

SetFieldType::SetFieldType(std::string packet_format, std::string field, model::FieldType type,
                           std::uint32_t bits, std::string format_ref)
    : pf_(std::move(packet_format)), field_(std::move(field)), type_(type), bits_(bits),
      format_ref_(std::move(format_ref)) {}

std::string SetFieldType::describe() const { return "change the type of " + field_; }

EditError SetFieldType::apply(Model& m) {
    model::PacketFormat* pf = find_by_name(m.packet_formats, pf_);
    if (pf == nullptr) return EditError::NoSuchObject;
    const std::size_t idx = index_of(pf->fields, field_);
    if (idx == pf->fields.size()) return EditError::NoSuchObject;

    model::PacketField next = pf->fields[idx];
    next.type = type_;
    next.bits = bits_;
    next.format_ref = format_ref_;
    // A default value belongs to the old type: an integer default on a field that is now bytes
    // is what the validator calls a default of the wrong kind. Dropping it is the only choice
    // that leaves a valid field, and it comes back on revert with the rest of it.
    if (!next.has_default || next.default_value.kind != default_kind_for(type_)) {
        next.has_default = false;
        next.default_value = model::Value{};
    }
    if (EditError e = check_field(m, *pf, next); e != EditError::Ok) return e;
    old_ = pf->fields[idx];
    index_ = idx;
    pf->fields[idx] = std::move(next);
    return EditError::Ok;
}

void SetFieldType::revert(Model& m) {
    model::PacketFormat* pf = find_by_name(m.packet_formats, pf_);
    if (pf == nullptr || index_ >= pf->fields.size()) return;
    pf->fields[index_] = old_;
}

// --- ReorderField ------------------------------------------------------------------------

ReorderField::ReorderField(std::string packet_format, std::size_t from, std::size_t to)
    : pf_(std::move(packet_format)), from_(from), to_(to) {}

std::string ReorderField::describe() const {
    return "move field " + std::to_string(from_ + 1) + " to position " + std::to_string(to_ + 1);
}

EditError ReorderField::apply(Model& m) {
    model::PacketFormat* pf = find_by_name(m.packet_formats, pf_);
    if (pf == nullptr) return EditError::NoSuchObject;
    if (from_ >= pf->fields.size() || to_ >= pf->fields.size()) return EditError::IndexOutOfRange;
    if (from_ == to_) return EditError::Ok;
    model::PacketField moved = pf->fields[from_];
    pf->fields.erase(pf->fields.begin() + static_cast<std::ptrdiff_t>(from_));
    pf->fields.insert(pf->fields.begin() + static_cast<std::ptrdiff_t>(to_), std::move(moved));
    return EditError::Ok;
}

void ReorderField::revert(Model& m) {
    model::PacketFormat* pf = find_by_name(m.packet_formats, pf_);
    if (pf == nullptr) return;
    if (from_ == to_ || from_ >= pf->fields.size() || to_ >= pf->fields.size()) return;
    model::PacketField moved = pf->fields[to_];
    pf->fields.erase(pf->fields.begin() + static_cast<std::ptrdiff_t>(to_));
    pf->fields.insert(pf->fields.begin() + static_cast<std::ptrdiff_t>(from_), std::move(moved));
}

// --- format_width ------------------------------------------------------------------------

namespace {

FormatWidth width_of(const Model& m, const std::string& name, std::size_t depth) {
    FormatWidth w;
    if (depth > m.packet_formats.size()) {
        w.cyclic = true;
        return w;
    }
    const model::PacketFormat* pf = find_by_name(m.packet_formats, name);
    if (pf == nullptr) return w;
    for (const model::PacketField& f : pf->fields) {
        if (f.type == model::FieldType::Packet) {
            const FormatWidth inner = width_of(m, f.format_ref, depth + 1);
            w.bits += inner.bits;
            w.variable = w.variable || inner.variable;
            w.cyclic = w.cyclic || inner.cyclic;
            continue;
        }
        if (f.type == model::FieldType::Bytes && f.bits == 0) {
            w.variable = true;
            continue;
        }
        w.bits += f.bits;
    }
    return w;
}

}  // namespace

FormatWidth format_width(const Model& m, const std::string& packet_format) {
    return width_of(m, packet_format, 0);
}

}  // namespace netlab::ui
