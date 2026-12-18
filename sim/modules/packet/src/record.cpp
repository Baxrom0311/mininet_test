#include "netlab/packet/record.hpp"

#include "netlab/packet/packet.hpp"

namespace netlab::packet {

Record::Record(std::shared_ptr<const Format> fmt, std::pmr::memory_resource* res)
    : fmt_(std::move(fmt)), values_(res), set_(res) {
    if (!fmt_) return;
    values_.reserve(fmt_->fields().size());
    set_.reserve(fmt_->fields().size());
    for (const auto& f : fmt_->fields()) {
        values_.push_back(initial_value(f));
        // The format's own `set`/`unset` token, not a guess from the value (finding K3).
        set_.push_back(f.initially_set ? 1 : 0);
    }
}

Result<std::size_t> Record::locate(std::string_view f, FieldKind want) const {
    if (!fmt_) return fail(Errc::unknown_field, "no format: field '" + std::string(f) + "'");
    auto idx = fmt_->index_of(f);
    if (!idx) return fail(Errc::unknown_field, "unknown field '" + std::string(f) + "' in " + fmt_->name());
    if (fmt_->fields()[*idx].kind != want)
        return fail(Errc::type_mismatch, "field '" + std::string(f) + "' has a different kind");
    return *idx;
}

Status Record::set_at(std::size_t i, Value v) {
    if (!fmt_ || i >= values_.size()) return fail(Errc::unknown_field, "field index out of range");
    const FieldDef& fd = fmt_->fields()[i];
    if (v.index() != static_cast<std::size_t>(fd.kind))
        return fail(Errc::type_mismatch, "value kind does not match field '" + fd.name + "'");
    auto range = [&] { return fail(Errc::out_of_range, "value does not fit field '" + fd.name + "'"); };
    switch (fd.kind) {
        // A zero-width integer is a pseudo field: it holds modelling data, not wire bits, so no
        // range applies to it.
        case FieldKind::UInt:
            if (fd.bits != 0 && fd.bits < 64 && (std::get<0>(v) >> fd.bits) != 0) return range();
            break;
        case FieldKind::Int: {
            auto x = std::get<1>(v);
            if (fd.bits != 0 && fd.bits < 64) {
                auto lim = std::int64_t{1} << (fd.bits - 1);
                if (x < -lim || x >= lim) return range();
            }
            break;
        }
        case FieldKind::String:
            if (fd.bits && std::get<3>(v).size() * 8 > fd.bits) return range();
            break;
        case FieldKind::Bytes:
            if (fd.bits && std::get<4>(v).size() * 8 > fd.bits) return range();
            break;
        case FieldKind::Packet:
            // A null nested packet is the field's unset state (its default); storing it clears
            // the field, which get_packet then reports as unset.
            break;
        default: break;
    }
    values_[i] = std::move(v);
    // Any successful set raises the flag, whatever the value was -- a legal zero included.
    if (i < set_.size()) set_[i] = 1;
    return {};
}

#define NETLAB_SET(NAME, KIND, IDX, T)                                    \
    Status Record::NAME(std::string_view f, T v) {                        \
        auto i = locate(f, FieldKind::KIND);                              \
        if (!i) return std::unexpected(i.error());                        \
        return set_at(*i, Value{std::in_place_index<IDX>, std::move(v)}); \
    }
NETLAB_SET(set_uint, UInt, 0, std::uint64_t)
NETLAB_SET(set_int, Int, 1, std::int64_t)
NETLAB_SET(set_double, Double, 2, double)
NETLAB_SET(set_string, String, 3, std::string)
NETLAB_SET(set_bytes, Bytes, 4, Bytes)
#undef NETLAB_SET

Status Record::set_packet(std::string_view f, const Packet& v) {
    auto i = locate(f, FieldKind::Packet);
    if (!i) return std::unexpected(i.error());
    return set_at(*i, Value{std::in_place_index<5>, nested(v)});
}

#define NETLAB_GET(NAME, KIND, IDX, T)             \
    Result<T> Record::NAME(std::string_view f) const { \
        auto i = locate(f, FieldKind::KIND);       \
        if (!i) return std::unexpected(i.error()); \
        return std::get<IDX>(values_[*i]);         \
    }
NETLAB_GET(get_uint, UInt, 0, std::uint64_t)
NETLAB_GET(get_int, Int, 1, std::int64_t)
NETLAB_GET(get_double, Double, 2, double)
NETLAB_GET(get_string, String, 3, std::string)
NETLAB_GET(get_bytes, Bytes, 4, Bytes)
#undef NETLAB_GET

Result<std::size_t> Record::bytes_size(std::string_view f) const {
    auto i = locate(f, FieldKind::Bytes);
    if (!i) return std::unexpected(i.error());
    return std::get<4>(values_[*i]).size();
}

Result<Packet> Record::get_packet(std::string_view f) const {
    auto i = locate(f, FieldKind::Packet);
    if (!i) return std::unexpected(i.error());
    const auto& p = std::get<5>(values_[*i]);
    if (!p) return fail(Errc::invalid_argument, "nested packet field is unset");
    return *p;
}

std::uint64_t Record::size_bits() const {
    if (!fmt_) return 0;
    std::uint64_t total = 0;
    for (std::size_t i = 0; i < values_.size(); ++i) {
        const FieldDef& fd = fmt_->fields()[i];
        switch (fd.kind) {
            case FieldKind::String:
                total += fd.bits ? fd.bits : std::get<3>(values_[i]).size() * 8;
                break;
            case FieldKind::Bytes:
                total += fd.bits ? fd.bits : std::get<4>(values_[i]).size() * 8;
                break;
            case FieldKind::Packet: {
                // A field declaring its own size is charged that size whether or not it holds a
                // packet, which is how the reference's zero-sized `data` fields charge nothing;
                // an `inherited` field is charged the packet it holds. Finding K4.
                if (fd.packet_size == PacketFieldSize::Declared) {
                    total += fd.bits;
                    break;
                }
                const auto& p = std::get<5>(values_[i]);
                total += p ? p->size_bits() : 0;
                break;
            }
            default: total += fd.bits;
        }
    }
    return total;
}

}  // namespace netlab::packet
