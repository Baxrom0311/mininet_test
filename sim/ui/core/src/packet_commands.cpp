#include "netlab/ui/packet_commands.hpp"

#include <algorithm>
#include <limits>
#include <optional>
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
//
// A format graph is a GRAPH and not a tree: two fields of one header may carry the same
// sub-format, and a chain of such headers has 2^n paths through it while having only n formats
// in it. A walk that follows every path therefore costs exponential time on a model the loader
// accepts, so every format is visited at most once. `seen` also ends a cycle, which is a state
// an editor holds between two commands.
// The walk is iterative for the same reason it is memoised: the number of formats in a file is
// bounded only by the file's size, so a chain of them that is 100 000 long is a document the
// loader accepts, and one stack frame per link in that chain is not a stack this process has.
bool contains_format(const Model& m, const std::string& format, const std::string& target) {
    if (format == target) return true;
    const detail::ByName<model::PacketFormat> index(m.packet_formats);
    const std::size_t count = m.packet_formats.size();
    const std::size_t start = index.index_of(format);
    if (start == count) return false;
    std::vector<bool> seen(count, false);
    seen[start] = true;
    std::vector<std::size_t> stack{start};
    while (!stack.empty()) {
        const std::size_t i = stack.back();
        stack.pop_back();
        for (const model::PacketField& f : m.packet_formats[i].fields) {
            if (f.type != model::FieldType::Packet) continue;
            if (f.format_ref == target) return true;
            const std::size_t j = index.index_of(f.format_ref);
            if (j == count || seen[j]) continue;
            seen[j] = true;
            stack.push_back(j);
        }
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
        if (contains_format(m, f.format_ref, pf.name)) return EditError::WouldCycle;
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

// Saturating, because a format graph that shares its sub-formats can describe a width no integer
// holds (a chain of 64 headers each carrying the next twice is 2^64 bits), and a ruler that
// wrapped round to a small number would be worse than one that says "as big as this can say".
void add_bits(std::uint64_t* into, std::uint64_t more) {
    constexpr std::uint64_t kMax = std::numeric_limits<std::uint64_t>::max();
    *into = (*into > kMax - more) ? kMax : *into + more;
}

// The width of a format and of everything it carries.
//
// ONE VISIT PER FORMAT. A format graph is not a tree: a header may carry the same sub-format
// twice, and n headers chained that way have 2^n paths through them. Walking the paths was
// measured at 59 ms for 20 such headers and would be hours for 40 - on a model the loader and
// the validator both accept - so each format's width is computed once and remembered. The walk
// is also iterative: the number of formats is bounded only by the file's size, and one stack
// frame per format in a long chain is not a stack this process has.
//
// A cycle is reported rather than followed. The loader refuses one, but an editor holds one for
// the moment between the two commands that make and break it, and the ruler is drawn in between.
enum class Mark : std::uint8_t { Unknown = 0, Walking, Done };

// Works out the width of `start` and of every format it reaches, into `width`, skipping whatever
// `mark` already says is Done. The memo is a parameter rather than a local so that one walk can
// serve several roots - which is what `format_widths` is - without a second copy of this rule
// existing anywhere.
//
// The index is built ON FIRST USE, and that is a measurement rather than a nicety: building it is
// a stable_sort of every format in the document, and the walk consults it only to resolve a field
// of type `Packet`. Most headers carry no sub-format at all, so most calls resolve nothing -
// a document of 20000 formats was paying 25 ms of sort per notification of the packet editor for
// an answer that is the sum of one header's own fields (`sim/docs/ui-node.md` 7.4).
void walk_from(const Model& m, std::optional<detail::ByName<model::PacketFormat>>& index,
               std::size_t start, std::vector<Mark>& mark, std::vector<FormatWidth>& width) {
    const std::size_t count = m.packet_formats.size();
    if (start >= count || mark[start] != Mark::Unknown) return;
    struct Frame {
        std::size_t format;
        std::size_t field;
    };
    std::vector<Frame> stack{Frame{start, 0}};
    mark[start] = Mark::Walking;

    while (!stack.empty()) {
        const std::size_t i = stack.back().format;
        const model::PacketFormat& pf = m.packet_formats[i];
        if (stack.back().field >= pf.fields.size()) {
            // A format that reaches a cycle has NO FINITE SIZE, and that is the answer reported
            // rather than the partial sum the walk happened to accumulate. The partial sum is
            // not a property of the document: it is a property of where the walk STARTED. In
            // `a` carries `b` carries `a`, a walk rooted at `a` adds b's own bits to a's and a
            // walk rooted at `b` does the opposite, so `format_width(m, "a")` and
            // `format_widths(m)[a]` - which seeds the same memo from the first format of the
            // document - would disagree, and the ruler in the field editor would contradict the
            // boxes drawn under it. `cyclic` itself is order-independent (it means "reaches a
            // cycle", a property of the graph), so zeroing on it is too.
            if (width[i].cyclic) {
                width[i].bits = 0;
                width[i].variable = false;
            }
            mark[i] = Mark::Done;
            stack.pop_back();
            continue;
        }
        const model::PacketField& f = pf.fields[stack.back().field];
        if (f.type != model::FieldType::Packet) {
            if (f.type == model::FieldType::Bytes && f.bits == 0) {
                width[i].variable = true;  // the rest of the packet, whatever it turns out to be
            } else {
                add_bits(&width[i].bits, f.bits);
            }
            ++stack.back().field;
            continue;
        }
        if (!index.has_value()) index.emplace(m.packet_formats);
        const std::size_t j = index->index_of(f.format_ref);
        if (j != count && mark[j] == Mark::Unknown) {
            // Work the carried format out first and come back to this field. The cursor does NOT
            // advance, so the answer is added when we return; `stack` may reallocate here, which
            // is why nothing above it is held across the push.
            mark[j] = Mark::Walking;
            stack.push_back(Frame{j, 0});
            continue;
        }
        if (j == count) {
            // It names no format at all, which the validator complains about; it contributes
            // nothing rather than guessing a width.
        } else if (mark[j] == Mark::Done) {
            add_bits(&width[i].bits, width[j].bits);
            width[i].variable = width[i].variable || width[j].variable;
            width[i].cyclic = width[i].cyclic || width[j].cyclic;
        } else {
            width[i].cyclic = true;  // a back edge: this format is inside itself
        }
        ++stack.back().field;
    }
}

}  // namespace

FormatWidth format_width(const Model& m, const std::string& packet_format) {
    const std::size_t count = m.packet_formats.size();
    // A linear scan for the ONE format asked about, rather than the index: building the index
    // costs a sort of the whole list, and the walk may not need it at all. Same answer as
    // `detail::ByName` for a repeated name - both reach the first.
    const std::size_t start = index_of(m.packet_formats, packet_format);
    if (start == count) return FormatWidth{};  // a format that is not there has no width
    std::optional<detail::ByName<model::PacketFormat>> index;
    std::vector<Mark> mark(count, Mark::Unknown);
    std::vector<FormatWidth> width(count);
    walk_from(m, index, start, mark, width);
    return width[start];
}

std::vector<FormatWidth> format_widths(const Model& m) {
    const std::size_t count = m.packet_formats.size();
    std::optional<detail::ByName<model::PacketFormat>> index;
    std::vector<Mark> mark(count, Mark::Unknown);
    std::vector<FormatWidth> width(count);
    for (std::size_t i = 0; i < count; ++i) walk_from(m, index, i, mark, width);
    return width;
}

}  // namespace netlab::ui
