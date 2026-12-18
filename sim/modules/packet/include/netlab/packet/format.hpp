#pragma once
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "netlab/packet/error.hpp"

namespace netlab::packet {

// Order matches the alternative order of Value (value.hpp).
enum class FieldKind : unsigned { UInt = 0, Int = 1, Double = 2, String = 3, Bytes = 4, Packet = 5 };

// How much a nested-packet field contributes to the enclosing packet's size. The reference's
// format files record this per field as the literal token `inherited` or as a number:
// `tcp/tcp_seg_v2.pk.m` and `ethernet/ethernet_v2.pk.m` both declare `data` as
// `packet, inherited`, while `ip/ip_dgram_v4.pk.m` declares `data` as `packet, 0` and lets
// `op_pk_bulk_size_set` carry the payload's size instead (`ip/ip_encap_v4.pr.c:494-549` says so in
// as many words). `Declared` with a non-zero width is the third state the reference files allow.
// Meaningful only for FieldKind::Packet. Finding K4.
enum class PacketFieldSize : unsigned { Inherited = 0, Declared = 1 };

// The value a field starts at, as the reference's format files declare it. Deliberately narrower
// than Value: it carries no nested packet and no byte string, because the reference declares only
// integer, real, string and OPC_NIL defaults, and because Value would make this header depend on
// Packet. Alternative order matches the first four of FieldKind.
using FieldDefault = std::variant<std::uint64_t, std::int64_t, double, std::string>;

struct FieldDef {
    std::string name;
    FieldKind kind = FieldKind::UInt;
    // Size in bits. UInt/Int: 1..64, or 0 for a pseudo field that holds a value of unrestricted
    // range but adds nothing to the packet's size (such a format is not serializable), which is
    // how the application-layer packet formats of the reference library declare their fields.
    // Double: 64. String/Bytes: multiple of 8, 0 = variable length
    // (size follows the stored value; such fields are not serializable). Packet: 0 unless
    // `packet_size` is `Declared`, in which case `bits` is the declared contribution and may be
    // zero; not serializable either way.
    unsigned bits = 0;

    // The value the field holds before anything writes it. The reference's format files declare
    // one per attribute or field -- `strings -n 1 ip/ip_encap_req_v4.ic.m` renders them as
    // `@@@<name>@<type>@<default>@<flag>@`, and that file declares `TTL@integer@32` and
    // `out_intf_index@integer@-50`. Until 2026-12-18 this slot did not exist, every attribute
    // started at the kind's zero, and because tcp/src/conn.cpp sets only the five attributes the
    // reference's TCP sets, every TCP datagram was sent with a TTL of zero and forced out of
    // interface 0 with no route lookup (finding K1).
    //
    // Empty means "this format declares no default", which is still the kind's zero. An *empty*
    // declared default in the reference file is a third state -- the attribute exists but has no
    // value until written, and the get fails -- that this slot cannot express; that is finding K2,
    // and it needs a per-field written flag, which is also what K3 needs.
    std::optional<FieldDefault> initial;
    // Whether the field starts SET. The reference's format files declare this per field, as a
    // `set` or `unset` token after the size: 778 `set` and 475 `unset` across `*/*.pk.m`. It is
    // genuinely independent of the value -- `tcp/tcp_seg_v2.pk.m` declares `Window Scaling Option`
    // as `integer, 32, unset, NONE` while `fc/fc_node_mac_frame.pk.m` declares a field `set` with
    // no default at all. A field that declares a default starts set, because the default IS its
    // value; `h323/h225_ras_pkt.pk.m` shows exactly that pairing (`32, -1, set`). See finding K3
    // and `netlab/packet/record.hpp`.
    bool initially_set = false;
    // Only for FieldKind::Packet; see PacketFieldSize. Declared last so that the positional
    // aggregate initialisations elsewhere keep their meaning.
    PacketFieldSize packet_size = PacketFieldSize::Inherited;

    static FieldDef uint_(std::string n, unsigned bits, std::optional<std::uint64_t> init = {}) {
        FieldDef d{std::move(n), FieldKind::UInt, bits, {}};
        if (init) {
            d.initial = FieldDefault{std::in_place_index<0>, *init};
            d.initially_set = true;
        }
        return d;
    }
    static FieldDef int_(std::string n, unsigned bits, std::optional<std::int64_t> init = {}) {
        FieldDef d{std::move(n), FieldKind::Int, bits, {}};
        if (init) {
            d.initial = FieldDefault{std::in_place_index<1>, *init};
            d.initially_set = true;
        }
        return d;
    }
    static FieldDef real(std::string n, std::optional<double> init = {}) {
        FieldDef d{std::move(n), FieldKind::Double, 64, {}};
        if (init) {
            d.initial = FieldDefault{std::in_place_index<2>, *init};
            d.initially_set = true;
        }
        return d;
    }
    static FieldDef string(std::string n, unsigned bits = 0, std::optional<std::string> init = {}) {
        FieldDef d{std::move(n), FieldKind::String, bits, {}};
        if (init) {
            d.initial = FieldDefault{std::in_place_index<3>, std::move(*init)};
            d.initially_set = true;
        }
        return d;
    }
    static FieldDef bytes(std::string n, unsigned bits = 0) {
        FieldDef d{std::move(n), FieldKind::Bytes, bits, {}};
        return d;
    }
    // A nested-packet field whose size follows the packet it holds (the reference's `inherited`).
    static FieldDef packet(std::string n) { return {std::move(n), FieldKind::Packet, 0, {}}; }
    // A nested-packet field of a declared size, which the enclosing packet is charged whatever it
    // holds -- including the reference's zero-sized `data`, which charges nothing and leaves the
    // payload's size to `op_pk_bulk_size_set`. Finding K4.
    static FieldDef packet_sized(std::string n, unsigned bits) {
        FieldDef d{std::move(n), FieldKind::Packet, bits, {}};
        d.packet_size = PacketFieldSize::Declared;
        return d;
    }
};

// Plain value type: a format definition before validation. Usable by other modules as data.
struct FormatDef {
    std::string name;
    std::vector<FieldDef> fields;
};

// Validated, immutable format. Shared via shared_ptr<const Format>.
class Format {
public:
    static Result<std::shared_ptr<const Format>> make(FormatDef def);

    const std::string& name() const { return def_.name; }
    const std::vector<FieldDef>& fields() const { return def_.fields; }
    std::optional<std::size_t> index_of(std::string_view field) const;
    // True if every field has a fixed width and a bit-packable kind.
    bool serializable() const { return serializable_; }
    // Total declared bits when no field is variable; nullopt otherwise.
    std::optional<std::uint64_t> fixed_bits() const { return fixed_bits_; }

private:
    Format() = default;
    FormatDef def_;
    std::map<std::string, std::size_t, std::less<>> index_;
    bool serializable_ = false;
    std::optional<std::uint64_t> fixed_bits_;
};

// Why two definitions of the same format name differ, as a sentence naming the first field that
// disagrees; nullopt when they describe the same format. Field order is part of the definition:
// two formats that list the same fields in a different order pack differently, so they are not
// the same format.
std::optional<std::string> definition_disagreement(const FormatDef& a, const Format& b);

// Value-type registry (not global). Iteration order = registration order (deterministic).
class FormatRegistry {
public:
    Result<std::shared_ptr<const Format>> add(FormatDef def);
    // For a format that more than one module of a stack declares, such as the ICIs between a
    // transport and the network layer: registers it if the name is free, returns the registered
    // format if the name is taken by an identical definition, and fails with
    // `Errc::conflicting_format` if the name is taken by a different one.
    //
    // This exists because the alternative -- "if someone already registered that name, say
    // nothing and use theirs" -- is silent and wrong whenever the two definitions disagree: the
    // yielding module then writes fields that the registered format does not have, every write
    // fails, and the receiver reads a field that was never set. A destination address lost that
    // way is indistinguishable from one never written.
    Result<std::shared_ptr<const Format>> add_shared(FormatDef def);
    std::shared_ptr<const Format> find(std::string_view name) const;
    const std::vector<std::shared_ptr<const Format>>& all() const { return formats_; }

private:
    std::vector<std::shared_ptr<const Format>> formats_;
    std::map<std::string, std::size_t, std::less<>> by_name_;
};

}  // namespace netlab::packet
