// Editing a packet format: the field list, in order, with the widths that make up the header.
//
// The widths are not free. The loader's validator fixes them per field type, and it does so
// because the packet module's encoder depends on them:
//   Integer  1..64 bits
//   Float    32 or 64 bits
//   Bytes    a multiple of 8, up to 2^24 (0 means "variable length")
//   Packet   0 bits, and a `format_ref` naming the format it carries
// A command that let a user build a 37-bit float would be an edit whose only effect is a
// document that cannot be saved, so each of these is refused with `EditError::ValueInvalid`
// rather than left for the validator to find.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "netlab/ui/command.hpp"

namespace netlab::ui {

// Appended, because a field's position is its position in the header: inserting one in the
// middle moves every field after it, which is a different header and a different packet on the
// wire. `ReorderField` is how a field is moved deliberately.
class AddField final : public Command {
public:
    AddField(std::string packet_format, model::PacketField field);
    // The common case: a named integer field of `bits` bits.
    static AddField integer(std::string packet_format, std::string name, std::uint32_t bits);

    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

private:
    std::string pf_;
    model::PacketField field_;
};

class DeleteField final : public Command {
public:
    DeleteField(std::string packet_format, std::string field);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

private:
    std::string pf_, field_;
    model::PacketField removed_;
    std::size_t index_ = 0;
};

class SetFieldWidth final : public Command {
public:
    SetFieldWidth(std::string packet_format, std::string field, std::uint32_t bits);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

private:
    std::string pf_, field_;
    std::uint32_t bits_ = 0;
    std::uint32_t old_bits_ = 0;
};

// A type change carries the new width with it, and that is deliberate: there is no width that is
// legal for every type, so a command that changed the type alone would have to either refuse
// most of the changes a user wants or invent a width behind their back. The `format_ref` comes
// along for the same reason - a `Packet` field without one is invalid, and a non-packet field
// with one is too.
//
// A `Packet` field whose `format_ref` would make a format contain itself, directly or through
// other formats, is `EditError::WouldCycle`: such a format has no finite size and the validator
// reports it as "contains itself".
class SetFieldType final : public Command {
public:
    SetFieldType(std::string packet_format, std::string field, model::FieldType type,
                 std::uint32_t bits, std::string format_ref = {});
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

private:
    std::string pf_, field_;
    model::FieldType type_{};
    std::uint32_t bits_ = 0;
    std::string format_ref_;
    model::PacketField old_;
    std::size_t index_ = 0;
};

// Moves a field to another position in the header. `to` is the position the field ends up at,
// and the move is its own inverse.
class ReorderField final : public Command {
public:
    ReorderField(std::string packet_format, std::size_t from, std::size_t to);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

private:
    std::string pf_;
    std::size_t from_ = 0, to_ = 0;
};

// The width of a format in bits: the sum of its fields, with a `Packet` field counted as the
// width of the format it carries. The field editor's ruler is drawn from this, and the reason
// the ruler exists at all is that a user who can see that their header is 37 bits will not ship
// a header that is 37 bits.
//
// `variable` comes back true when any field in the format (or in one it carries) is a
// variable-length `Bytes` field, in which case `bits` is the fixed part only. A format that
// contains itself - which the validator refuses, but which an editor can hold mid-edit - stops
// the walk and sets `cyclic`; such a format has no finite size, so `bits` is 0 and `variable`
// is false, which is the only answer that does not depend on which format the walk started at.
struct FormatWidth {
    std::uint64_t bits = 0;
    bool variable = false;
    bool cyclic = false;
    bool operator==(const FormatWidth&) const = default;
};
FormatWidth format_width(const model::Model& m, const std::string& packet_format);

// The width of EVERY format of the document, parallel to `Model::packet_formats`, in ONE pass
// over the format graph.
//
// It exists because a view that draws the fields of one format needs the width of each format
// that format CARRIES, and `format_width` is a walk: asking it per field is that walk per field,
// which on a header of 500 carried formats in a document of 500 formats is a quarter of a
// million format visits for one repaint. Sharing the memo across the roots makes it one visit
// per format. The answer for any one format is exactly what `format_width` gives for it - the
// same code decides it - which is why there is no second width rule anywhere.
std::vector<FormatWidth> format_widths(const model::Model& m);

}  // namespace netlab::ui
