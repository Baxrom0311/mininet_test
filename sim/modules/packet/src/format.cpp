#include "netlab/packet/format.hpp"

#include <format>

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
        // A declared default has to be of the field's own kind. FieldDefault's alternative order
        // matches the first four of FieldKind, so the test is an index comparison; Bytes and
        // Packet cannot carry one, which is why the alternatives stop at String.
        if (fd.initial && fd.initial->index() != static_cast<std::size_t>(fd.kind))
            return bad("the declared default is not of the field's kind");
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
                // `inherited`: the field is charged whatever packet it holds, so the enclosing
                // packet has no fixed width. `Declared`: the field is charged its declared width
                // whatever it holds, which may be zero -- `ip/ip_dgram_v4.pk.m` declares `data`
                // that way. Neither is serializable, because a nested packet is not a bit field.
                if (fd.packet_size == PacketFieldSize::Inherited && fd.bits != 0)
                    return bad("inherited packet field has no declared width");
                if (fd.packet_size == PacketFieldSize::Inherited) variable = true;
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

namespace {
const char* kind_name(FieldKind k) {
    switch (k) {
        case FieldKind::UInt: return "unsigned";
        case FieldKind::Int: return "signed";
        case FieldKind::Double: return "double";
        case FieldKind::String: return "string";
        case FieldKind::Bytes: return "bytes";
        case FieldKind::Packet: return "packet";
    }
    return "unknown";
}
}  // namespace

std::optional<std::string> definition_disagreement(const FormatDef& a, const Format& b) {
    if (a.name != b.name()) return std::format("one is named '{}' and the other '{}'", a.name, b.name());
    const auto& bf = b.fields();
    for (std::size_t i = 0; i < a.fields.size() && i < bf.size(); ++i) {
        if (a.fields[i].name != bf[i].name)
            return std::format("field {} is '{}' in one and '{}' in the other", i + 1, a.fields[i].name, bf[i].name);
        if (a.fields[i].kind != bf[i].kind)
            return std::format("field '{}' is {} in one and {} in the other", a.fields[i].name,
                               kind_name(a.fields[i].kind), kind_name(bf[i].kind));
        if (a.fields[i].bits != bf[i].bits)
            return std::format("field '{}' is {} bits wide in one and {} in the other", a.fields[i].name,
                               a.fields[i].bits, bf[i].bits);
    }
    if (a.fields.size() != bf.size()) {
        const bool a_longer = a.fields.size() > bf.size();
        const auto& extra = a_longer ? a.fields[bf.size()] : bf[a.fields.size()];
        return std::format("one has {} fields and the other {}; '{}' is only in the {} one", a.fields.size(),
                           bf.size(), extra.name, a_longer ? "first" : "second");
    }
    return std::nullopt;
}

Result<std::shared_ptr<const Format>> FormatRegistry::add_shared(FormatDef def) {
    if (auto existing = find(def.name)) {
        if (auto why = definition_disagreement(def, *existing))
            return fail(Errc::conflicting_format,
                        "format '" + def.name + "' is already registered with a different definition: " + *why);
        return existing;
    }
    return add(std::move(def));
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
