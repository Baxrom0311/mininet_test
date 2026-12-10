#include "netlab/packet/format.hpp"

namespace netlab::packet {

Result<std::shared_ptr<const Format>> Format::make(FormatDef def) {
    if (def.name.empty()) return fail(Errc::invalid_format, "format name is empty");
    auto f = std::shared_ptr<Format>(new Format());
    bool ser = true;
    bool variable = false;
    std::uint64_t total = 0;
    for (std::size_t i = 0; i < def.fields.size(); ++i) {
        auto& fd = def.fields[i];
        auto bad = [&](const char* why) {
            return fail(Errc::invalid_format, "format '" + def.name + "' field '" + fd.name + "': " + why);
        };
        if (fd.name.empty()) return bad("empty field name");
        if (!f->index_.emplace(fd.name, i).second) return bad("duplicate field name");
        switch (fd.kind) {
            case FieldKind::UInt:
            case FieldKind::Int:
                if (fd.bits > 64) return bad("integer width must be 0..64");
                // Width 0 is a pseudo field: it carries a value of unrestricted range but adds
                // nothing to the packet's size, the way the application-layer packet formats of
                // the reference library declare every field. Such a format is not serializable.
                if (fd.bits == 0) ser = false;
                break;
            case FieldKind::Double:
                if (fd.bits == 0) fd.bits = 64;
                if (fd.bits > 64) return bad("double width must be 1..64");
                // A narrower real field occupies its declared width in the packet but cannot
                // hold an IEEE-754 double, so the format is not serializable. The reference
                // library's BGP OPEN carries its hold time in such a field, 16 bits wide.
                if (fd.bits != 64) ser = false;
                break;
            case FieldKind::String:
            case FieldKind::Bytes:
                if (fd.bits % 8 != 0) return bad("string/bytes width must be a multiple of 8");
                if (fd.bits == 0) {
                    variable = true;
                    ser = false;
                }
                break;
            case FieldKind::Packet:
                if (fd.bits != 0) return bad("packet field has no declared width");
                variable = true;
                ser = false;
                break;
            default: return bad("unknown kind");
        }
        total += fd.bits;
    }
    f->def_ = std::move(def);
    f->serializable_ = ser;
    if (!variable) f->fixed_bits_ = total;
    return std::shared_ptr<const Format>(std::move(f));
}

std::optional<std::size_t> Format::index_of(std::string_view field) const {
    auto it = index_.find(field);
    if (it == index_.end()) return std::nullopt;
    return it->second;
}

Result<std::shared_ptr<const Format>> FormatRegistry::add(FormatDef def) {
    if (by_name_.contains(def.name)) return fail(Errc::duplicate_format, "format already registered: " + def.name);
    auto f = Format::make(std::move(def));
    if (!f) return f;
    by_name_.emplace((*f)->name(), formats_.size());
    formats_.push_back(*f);
    return f;
}

std::shared_ptr<const Format> FormatRegistry::find(std::string_view name) const {
    auto it = by_name_.find(name);
    return it == by_name_.end() ? nullptr : formats_[it->second];
}

}  // namespace netlab::packet
