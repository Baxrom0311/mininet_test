#include "netlab/bgp/formats.hpp"

#include <utility>
#include <variant>

#include "netlab/process/kp.hpp"

namespace netlab::bgp {

using namespace netlab::process;
using namespace netlab::process::kp;
using packet::FieldDef;
using packet::FieldKind;
using packet::FormatDef;

namespace {

// A real field of a declared width other than 64 bits: the reference's OPEN carries its hold
// time as a 16-bit floating-point field (7.3).
FieldDef narrow_real(std::string name, unsigned bits) { return FieldDef{std::move(name), FieldKind::Double, bits, {}}; }

// The three header fields of 7.1, in order. `Marker` is an `information` field: it occupies 128
// bits and is never read or written, so authentication-by-marker is not modelled.
void push_header(std::vector<FieldDef>& f) {
    f.push_back(FieldDef::bytes(std::string(fields::kMarker), 128));
    f.push_back(FieldDef::int_(std::string(fields::kLength), 16));
    f.push_back(FieldDef::int_(std::string(fields::kType), 8));
}

// The two unsigned OPEN fields go through the generic setter, because the KP layer's typed
// helpers are all signed.
KpStatus set_uint(packet::Packet& pk, std::string_view field, std::uint64_t v) {
    return op_pk_nfd_set(pk, field, packet::Value{std::in_place_index<0>, v});
}
KpResult<std::uint64_t> get_uint(const packet::Packet& pk, std::string_view field) {
    auto v = op_pk_nfd_get(pk, field);
    if (!v) return kp_fail(v.error());
    const std::uint64_t* u = std::get_if<0>(&*v);
    if (u == nullptr) return kp_fail(KpError::TypeMismatch);
    return *u;
}

}  // namespace

std::vector<FormatDef> format_defs() {
    std::vector<FormatDef> out;
    {
        FormatDef d;
        d.name = std::string(BGPC_KEEPALIVE_PACKET);
        push_header(d.fields);
        out.push_back(std::move(d));
    }
    {
        FormatDef d;
        d.name = std::string(BGPC_OPEN_PACKET);
        push_header(d.fields);
        d.fields.push_back(FieldDef::int_(std::string(fields::kVersion), 16));
        // `My Autonomous System` and `BGP Identifier` carry UNSIGNED quantities: an AS number up
        // to 65535 and a whole IPv4 address. The reference decodes both slots as "signed, big
        // endian", which cannot represent either value -- an AS above 32767 and any identifier
        // above 127.255.255.255 wrap there. We declare them unsigned at the same widths so the
        // value round-trips; nothing in either model ever reads these fields as negative
        // (sim/docs/bgp.md).
        d.fields.push_back(FieldDef::uint_(std::string(fields::kMyAutonomousSystem), 16));
        d.fields.push_back(narrow_real(std::string(fields::kHoldTime), 16));
        d.fields.push_back(FieldDef::uint_(std::string(fields::kBgpIdentifier), 32));
        // Both optional-parameter fields are 0 bits: optional parameters, and therefore
        // capability negotiation, are not modelled at all (18.1 row 4).
        d.fields.push_back(FieldDef::uint_(std::string(fields::kOptionalPrameterLength), 0));
        d.fields.push_back(FieldDef::uint_(std::string(fields::kOptionalParameters), 0));
        out.push_back(std::move(d));
    }
    {
        FormatDef d;
        d.name = std::string(BGPC_UPDATE_PACKET);
        push_header(d.fields);
        // The two length fields are decorative: the reference never writes or reads them.
        d.fields.push_back(FieldDef::int_(std::string(fields::kWithdrawnRteLength), 16));
        d.fields.push_back(FieldDef::uint_(std::string(fields::kWithdrawnRoutes), 0));
        d.fields.push_back(FieldDef::int_(std::string(fields::kPathAttrsLength), 16));
        d.fields.push_back(FieldDef::uint_(std::string(fields::kPathAttributes), 0));
        // Variable-length and owned by the packet: this is where the whole `UpdatePayload`
        // rides (see the header's note). It costs no modelled bits, because an UPDATE's size is
        // installed with op_pk_total_size_set from the formula of 7.4.2.
        d.fields.push_back(FieldDef::bytes(std::string(fields::kNlrInformation), 0));
        out.push_back(std::move(d));
    }
    {
        FormatDef d;
        d.name = std::string(BGPC_NOTIFICATION_PACKET);
        push_header(d.fields);
        d.fields.push_back(FieldDef::int_(std::string(fields::kErrorCode), 8));
        d.fields.push_back(FieldDef::int_(std::string(fields::kErrorSubcode), 8));
        // 19 octets, exactly one BGP header, never written.
        d.fields.push_back(FieldDef::bytes(std::string(fields::kData), 152));
        out.push_back(std::move(d));
    }
    return out;
}

packet::Status register_formats(packet::FormatRegistry& reg) {
    for (FormatDef& d : format_defs()) {
        if (reg.find(d.name) != nullptr) continue;
        if (auto r = reg.add(std::move(d)); !r) return std::unexpected(r.error());
    }
    return {};
}

// ---- the UPDATE payload -----------------------------------------------------------------------

namespace {

// The payload encoder. Fixed-width big-endian integers, counted sequences, one presence byte per
// optional: a format nobody outside this file reads, chosen so that the decoder cannot run past
// the end of the blob and so that a round trip is exact.
class PayloadWriter {
public:
    packet::Bytes take() { return std::move(out_); }

    void u8(std::uint8_t v) { out_.push_back(static_cast<std::byte>(v)); }
    void u32(std::uint32_t v) {
        for (int i = 3; i >= 0; --i) u8(static_cast<std::uint8_t>(v >> (8 * i)));
    }
    void u64(std::uint64_t v) {
        for (int i = 7; i >= 0; --i) u8(static_cast<std::uint8_t>(v >> (8 * i)));
    }
    void i32(std::int32_t v) { u32(static_cast<std::uint32_t>(v)); }
    void i64(std::int64_t v) { u64(static_cast<std::uint64_t>(v)); }
    void count(std::size_t n) { u32(static_cast<std::uint32_t>(n)); }

    void addr(const Addr& a) {
        u8(static_cast<std::uint8_t>(a.family));
        u8(a.is_valid ? 1 : 0);
        u32(a.v4.value());
        for (std::uint8_t b : a.v6.bytes()) u8(b);
    }
    void prefix(const MpPrefix& p) {
        u8(static_cast<std::uint8_t>(p.family));
        u32(p.v4.value());
        for (std::uint8_t b : p.v6.bytes()) u8(b);
        u32(p.mask_len);
        u64(p.route_distinguisher);
    }
    void prefixes(const std::vector<MpPrefix>& v) {
        count(v.size());
        for (const MpPrefix& p : v) prefix(p);
    }
    void attrs(const PathAttrs& a) {
        u8(static_cast<std::uint8_t>(a.origin));
        count(a.as_path_list.size());
        for (const PathSegment& seg : a.as_path_list) {
            u8(static_cast<std::uint8_t>(seg.segment_type));
            count(seg.segment_value_array.size());
            for (AsNumber as : seg.segment_value_array) i32(as);
        }
        i32(a.as_path_length);
        addr(a.next_hop);
        i64(a.multi_exit_disc);
        i64(a.local_pref);
        u32(a.originator_id.value());
        count(a.cluster_list.size());
        for (netaddr::Ipv4Address c : a.cluster_list) u32(c.value());
        count(a.community_set.size());
        for (CommunityNumber c : a.community_set) u64(c);
    }
    void nlri(const MpNlri& n) {
        i32(n.afi);
        i32(n.safi);
        addr(n.nhop_address);
        prefixes(n.prefixes);
    }
    template <typename T, typename Fn>
    void optional(const std::optional<T>& v, Fn&& write_one) {
        u8(v.has_value() ? 1 : 0);
        if (v) write_one(*v);
    }

private:
    packet::Bytes out_;
};

class PayloadReader {
public:
    explicit PayloadReader(std::span<const std::byte> in) : in_(in) {}

    bool ok() const { return ok_; }
    bool at_end() const { return pos_ == in_.size(); }

    std::uint8_t u8() {
        if (pos_ >= in_.size()) {
            ok_ = false;
            return 0;
        }
        return static_cast<std::uint8_t>(in_[pos_++]);
    }
    std::uint32_t u32() {
        std::uint32_t v = 0;
        for (int i = 0; i < 4; ++i) v = (v << 8) | u8();
        return v;
    }
    std::uint64_t u64() {
        std::uint64_t v = 0;
        for (int i = 0; i < 8; ++i) v = (v << 8) | u8();
        return v;
    }
    std::int32_t i32() { return static_cast<std::int32_t>(u32()); }
    std::int64_t i64() { return static_cast<std::int64_t>(u64()); }
    // A counted sequence whose length must still fit in what is left of the blob, so a corrupt
    // count cannot make the decoder allocate.
    std::size_t count(std::size_t min_bytes_each) {
        const std::size_t n = u32();
        if (!ok_ || (min_bytes_each != 0 && n > (in_.size() - pos_) / min_bytes_each)) {
            ok_ = false;
            return 0;
        }
        return n;
    }
    AddrFamily family() {
        const std::uint8_t v = u8();
        if (v >= BgpC_Addr_Family_Count) {
            ok_ = false;
            return AddrFamily::Ipv4;
        }
        return static_cast<AddrFamily>(v);
    }
    Addr addr() {
        Addr a;
        a.family = family();
        a.is_valid = u8() != 0;
        a.v4 = netaddr::Ipv4Address{u32()};
        netaddr::Ipv6Address::Bytes b{};
        for (std::uint8_t& x : b) x = u8();
        a.v6 = netaddr::Ipv6Address{b};
        return a;
    }
    MpPrefix prefix() {
        MpPrefix p;
        p.family = family();
        p.v4 = netaddr::Ipv4Address{u32()};
        netaddr::Ipv6Address::Bytes b{};
        for (std::uint8_t& x : b) x = u8();
        p.v6 = netaddr::Ipv6Address{b};
        p.mask_len = u32();
        p.route_distinguisher = u64();
        return p;
    }
    std::vector<MpPrefix> prefixes() {
        std::vector<MpPrefix> out;
        const std::size_t n = count(kPrefixBytes);
        out.reserve(n);
        for (std::size_t i = 0; i < n && ok_; ++i) out.push_back(prefix());
        return out;
    }
    PathAttrs attrs() {
        PathAttrs a;
        const std::uint8_t origin = u8();
        if (origin > static_cast<std::uint8_t>(PathOrigin::Incomplete)) ok_ = false;
        a.origin = ok_ ? static_cast<PathOrigin>(origin) : PathOrigin::Igp;
        const std::size_t nsegs = count(kSegmentBytes);
        a.as_path_list.reserve(nsegs);
        for (std::size_t i = 0; i < nsegs && ok_; ++i) {
            PathSegment seg;
            const std::uint8_t type = u8();
            if (type > static_cast<std::uint8_t>(PathSegType::AsConfedSequence)) ok_ = false;
            seg.segment_type = ok_ ? static_cast<PathSegType>(type) : PathSegType::AsSequence;
            const std::size_t n = count(4);
            seg.segment_value_array.reserve(n);
            for (std::size_t j = 0; j < n && ok_; ++j) seg.segment_value_array.push_back(i32());
            a.as_path_list.push_back(std::move(seg));
        }
        a.as_path_length = i32();
        a.next_hop = addr();
        a.multi_exit_disc = i64();
        a.local_pref = i64();
        a.originator_id = netaddr::Ipv4Address{u32()};
        const std::size_t nclusters = count(4);
        a.cluster_list.reserve(nclusters);
        for (std::size_t i = 0; i < nclusters && ok_; ++i) a.cluster_list.emplace_back(u32());
        const std::size_t ncomms = count(8);
        a.community_set.reserve(ncomms);
        for (std::size_t i = 0; i < ncomms && ok_; ++i) a.community_set.push_back(u64());
        return a;
    }
    MpNlri nlri() {
        MpNlri n;
        n.afi = i32();
        n.safi = i32();
        n.nhop_address = addr();
        n.prefixes = prefixes();
        return n;
    }
    template <typename T, typename Fn>
    std::optional<T> optional(Fn&& read_one) {
        const bool present = u8() != 0;
        if (!ok_ || !present) return std::nullopt;
        return read_one();
    }

private:
    // The smallest encoding of one element of each counted sequence, so `count` can reject a
    // length the rest of the blob cannot hold.
    static constexpr std::size_t kPrefixBytes = 1 + 4 + 16 + 4 + 8;
    static constexpr std::size_t kSegmentBytes = 1 + 4;

    std::span<const std::byte> in_;
    std::size_t pos_ = 0;
    bool ok_ = true;
};

}  // namespace

packet::Bytes update_payload_encode(const UpdatePayload& p) {
    PayloadWriter w;
    w.prefixes(p.withdrawn_routes);
    w.prefixes(p.nlr_information);
    w.optional(p.path_attributes, [&w](const PathAttrsInPkt& a) {
        w.optional(a.base, [&w](const PathAttrs& x) { w.attrs(x); });
        w.optional(a.mp_reach, [&w](const MpNlri& x) { w.nlri(x); });
        w.optional(a.mp_unreach, [&w](const MpNlri& x) { w.nlri(x); });
    });
    return w.take();
}

std::optional<UpdatePayload> update_payload_decode(std::span<const std::byte> blob) {
    PayloadReader r(blob);
    UpdatePayload p;
    p.withdrawn_routes = r.prefixes();
    p.nlr_information = r.prefixes();
    p.path_attributes = r.optional<PathAttrsInPkt>([&r] {
        PathAttrsInPkt a;
        a.base = r.optional<PathAttrs>([&r] { return r.attrs(); });
        a.mp_reach = r.optional<MpNlri>([&r] { return r.nlri(); });
        a.mp_unreach = r.optional<MpNlri>([&r] { return r.nlri(); });
        return a;
    });
    if (!r.ok() || !r.at_end()) return std::nullopt;
    return p;
}

KpStatus update_payload_attach(packet::Packet& pk, const UpdatePayload& p) {
    return op_pk_nfd_set(pk, fields::kNlrInformation,
                         packet::Value{std::in_place_index<4>, update_payload_encode(p)});
}

std::optional<UpdatePayload> update_payload_of(const packet::Packet& pk) {
    if (!pk.valid() || !pk.format() || pk.format()->name() != BGPC_UPDATE_PACKET) return std::nullopt;
    const auto v = op_pk_nfd_access(pk, fields::kNlrInformation);
    if (!v || v->index() != 4) return std::nullopt;
    const packet::Bytes& blob = std::get<4>(*v);
    if (blob.empty()) return std::nullopt;
    return update_payload_decode(blob);
}

// ---- message builders -------------------------------------------------------------------------

namespace {

KpResult<packet::Packet> create_typed(std::string_view format, PacketType type) {
    auto pk = op_pk_create_fmt(format);
    if (!pk) return pk;
    // The reference gets the type code from the format's own default value; our format layer has
    // no defaults, so the builder writes it. Nothing else ever touches the field.
    if (auto r = op_pk_nfd_set_int32(*pk, fields::kType, static_cast<std::int32_t>(type)); !r) {
        return kp_fail(r.error());
    }
    return pk;
}

}  // namespace

KpResult<packet::Packet> open_packet_create(AsNumber my_as, double hold_time, netaddr::Ipv4Address bgp_id) {
    auto pk = create_typed(BGPC_OPEN_PACKET, PacketType::Open);
    if (!pk) return pk;
    const auto as_bits = static_cast<std::uint64_t>(static_cast<std::uint16_t>(my_as));
    if (auto r = set_uint(*pk, fields::kMyAutonomousSystem, as_bits); !r) return kp_fail(r.error());
    if (auto r = op_pk_nfd_set_dbl(*pk, fields::kHoldTime, hold_time); !r) return kp_fail(r.error());
    if (auto r = set_uint(*pk, fields::kBgpIdentifier, bgp_id.value()); !r) return kp_fail(r.error());
    return pk;
}

KpResult<OpenFields> open_fields_of(const packet::Packet& pk) {
    OpenFields out;
    auto as = get_uint(pk, fields::kMyAutonomousSystem);
    if (!as) return kp_fail(as.error());
    out.my_as = static_cast<AsNumber>(*as);
    auto hold = op_pk_nfd_get_dbl(pk, fields::kHoldTime);
    if (!hold) return kp_fail(hold.error());
    out.hold_time = *hold;
    auto id = get_uint(pk, fields::kBgpIdentifier);
    if (!id) return kp_fail(id.error());
    out.bgp_id = netaddr::Ipv4Address{static_cast<std::uint32_t>(*id)};
    return out;
}

KpResult<ErrorCode> notification_error_of(const packet::Packet& pk) {
    auto v = op_pk_nfd_get_int32(pk, fields::kErrorCode);
    if (!v) return kp_fail(v.error());
    if (*v < 0 || *v > static_cast<std::int32_t>(ErrorCode::Cease)) return kp_fail(KpError::InvalidArgument);
    return static_cast<ErrorCode>(*v);
}

KpResult<packet::Packet> keepalive_packet_create() {
    return create_typed(BGPC_KEEPALIVE_PACKET, PacketType::KeepAlive);
}

KpResult<packet::Packet> notification_packet_create(ErrorCode code) {
    auto pk = create_typed(BGPC_NOTIFICATION_PACKET, PacketType::Notification);
    if (!pk) return pk;
    if (auto r = op_pk_nfd_set_int32(*pk, fields::kErrorCode, static_cast<std::int32_t>(code)); !r) {
        return kp_fail(r.error());
    }
    return pk;
}

KpResult<packet::Packet> update_packet_create(std::vector<MpPrefix> withdrawn, std::vector<MpPrefix> nlri,
                                              std::optional<PathAttrs> attrs, const Deviations& dev) {
    auto pk = create_typed(BGPC_UPDATE_PACKET, PacketType::Update);
    if (!pk) return pk;
    std::vector<MpPrefix> withdrawn_in_pkt;
    std::vector<MpPrefix> nlri_in_pkt;
    std::optional<PathAttrsInPkt> in_pkt =
        create_path_attrs_for_update(std::move(attrs), withdrawn, nlri, withdrawn_in_pkt, nlri_in_pkt);
    const std::uint64_t bulk =
        update_size_bits(withdrawn_in_pkt, nlri_in_pkt, in_pkt ? &*in_pkt : nullptr, dev);
    UpdatePayload payload;
    payload.withdrawn_routes = std::move(withdrawn_in_pkt);
    payload.nlr_information = std::move(nlri_in_pkt);
    payload.path_attributes = std::move(in_pkt);
    // The packet owns the encoded payload from here on, so no path out of this function -- and
    // no later destruction of the packet by anyone -- can lose it.
    if (auto r = update_payload_attach(*pk, payload); !r) return kp_fail(r.error());
    // 7.4.2: the modelled size is the formula's, never the length of the encoded payload.
    if (auto r = op_pk_total_size_set(*pk, kUpdateFixedBits + bulk); !r) return kp_fail(r.error());
    return pk;
}

void message_destroy(packet::Packet& pk) {
    if (!pk.valid()) return;
    // An UPDATE's payload is a field of the packet, so it goes with it.
    (void)op_pk_destroy(pk);
}

KpResult<packet::Packet> update_packet_copy(const packet::Packet& pk) {
    // The packet module copies a `Bytes` field by value, so the copy owns its own payload, the
    // way the reference's registered copy procedure makes it own its own structures.
    return op_pk_copy(pk);
}

KpResult<PacketType> packet_type_of(const packet::Packet& pk) {
    auto v = op_pk_nfd_get_int32(pk, fields::kType);
    if (!v) return kp_fail(v.error());
    switch (*v) {
        case 1: return PacketType::Open;
        case 2: return PacketType::KeepAlive;
        case 3: return PacketType::Update;
        case 4: return PacketType::Notification;
        default: return PacketType::None;
    }
}

}  // namespace netlab::bgp
