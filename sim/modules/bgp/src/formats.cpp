#include "netlab/bgp/formats.hpp"

#include <atomic>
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
FieldDef narrow_real(std::string name, unsigned bits) { return FieldDef{std::move(name), FieldKind::Double, bits}; }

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

std::atomic<std::size_t>& live_payloads() {
    static std::atomic<std::size_t> n{0};
    return n;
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
        d.fields.push_back(FieldDef::uint_(std::string(fields::kNlrInformation), 0));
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

UpdatePayload* update_payload_create() {
    live_payloads().fetch_add(1, std::memory_order_relaxed);
    return new UpdatePayload();
}

UpdatePayload* update_payload_clone(const UpdatePayload& p) {
    live_payloads().fetch_add(1, std::memory_order_relaxed);
    return new UpdatePayload(p);
}

void update_payload_destroy(UpdatePayload* p) {
    if (p == nullptr) return;
    live_payloads().fetch_sub(1, std::memory_order_relaxed);
    delete p;
}

std::size_t update_payload_live_count() { return live_payloads().load(std::memory_order_relaxed); }

KpStatus update_payload_attach(packet::Packet& pk, UpdatePayload* p) {
    return op_pk_nfd_set_ptr(pk, fields::kNlrInformation, p);
}

UpdatePayload* update_payload_of(const packet::Packet& pk) {
    if (!pk.valid() || !pk.format() || pk.format()->name() != BGPC_UPDATE_PACKET) return nullptr;
    const auto p = op_pk_nfd_get_ptr(pk, fields::kNlrInformation);
    if (!p) return nullptr;
    return static_cast<UpdatePayload*>(*p);
}

UpdatePayload* update_payload_take(packet::Packet& pk) {
    UpdatePayload* p = update_payload_of(pk);
    if (p != nullptr) (void)op_pk_nfd_set_ptr(pk, fields::kNlrInformation, nullptr);
    return p;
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
    UpdatePayload* payload = update_payload_create();
    payload->withdrawn_routes = std::move(withdrawn_in_pkt);
    payload->nlr_information = std::move(nlri_in_pkt);
    payload->path_attributes = std::move(in_pkt);
    if (auto r = update_payload_attach(*pk, payload); !r) {
        update_payload_destroy(payload);
        return kp_fail(r.error());
    }
    if (auto r = op_pk_total_size_set(*pk, kUpdateFixedBits + bulk); !r) {
        update_payload_destroy(update_payload_take(*pk));
        return kp_fail(r.error());
    }
    return pk;
}

void message_destroy(packet::Packet& pk) {
    if (!pk.valid()) return;
    update_payload_destroy(update_payload_take(pk));
    (void)op_pk_destroy(pk);
}

KpResult<packet::Packet> update_packet_copy(const packet::Packet& pk) {
    auto copy = op_pk_copy(pk);
    if (!copy) return copy;
    const UpdatePayload* src = update_payload_of(pk);
    // The copy shares the source's pointer; replace it with a deep copy so the two packets own
    // separate payloads, the way the reference's copy procedure does.
    UpdatePayload* dup = src != nullptr ? update_payload_clone(*src) : nullptr;
    if (auto r = op_pk_nfd_set_ptr(*copy, fields::kNlrInformation, dup); !r) {
        update_payload_destroy(dup);
        return kp_fail(r.error());
    }
    return copy;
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
