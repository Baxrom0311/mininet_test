// spec-bgp.md section 7 and acceptance tests 5-8 and 13: the four packet formats.
//
// The KP-based builders run inside `in_process`, so the bodies below use CHECK and explicit
// guards rather than REQUIRE: a REQUIRE throws, and the throw would travel out through the
// kernel's event handler.
#include <catch2/catch_test_macros.hpp>
#include <span>
#include <vector>

#include "bgpfix.hpp"

using namespace netlab::bgp;
using namespace netlab::bgp::testing;
using netlab::packet::Bytes;
using netlab::packet::FieldKind;

TEST_CASE("7.1 every format starts with Marker, Length, Type") {
    for (const auto& d : format_defs()) {
        REQUIRE(d.fields.size() >= 3);
        CHECK(d.fields[0].name == "Marker");
        CHECK(d.fields[0].bits == 128);
        CHECK(d.fields[1].name == "Length");
        CHECK(d.fields[1].kind == FieldKind::Int);
        CHECK(d.fields[1].bits == 16);
        CHECK(d.fields[2].name == "Type");
        CHECK(d.fields[2].kind == FieldKind::Int);
        CHECK(d.fields[2].bits == 8);
    }
}

TEST_CASE("20.2 tests 5-8 the charged sizes") {
    netlab::packet::FormatRegistry reg;
    REQUIRE(register_formats(reg));
    const auto bits = [&reg](std::string_view name) -> std::uint64_t {
        auto f = reg.find(name);
        if (!f || !f->fixed_bits()) return 0;
        return *f->fixed_bits();
    };
    // The declared width of every field, which for the UPDATE is its charged size: its three
    // `structure` fields are modelling slots of width 0, and the one that carries the encoded
    // payload (7.4) is variable-length, so the format is not fixed-width at all.
    const auto declared_bits = [&reg](std::string_view name) -> std::uint64_t {
        auto f = reg.find(name);
        if (!f) return 0;
        std::uint64_t total = 0;
        for (const auto& fd : f->fields()) total += fd.bits;
        return total;
    };
    CHECK(bits(BGPC_KEEPALIVE_PACKET) == 152);
    CHECK(bits(BGPC_OPEN_PACKET) == 232);
    CHECK(bits(BGPC_NOTIFICATION_PACKET) == 320);
    CHECK(declared_bits(BGPC_UPDATE_PACKET) == 184);
    CHECK(bits(BGPC_UPDATE_PACKET) == 0);  // not fixed-width: the payload field is variable
    CHECK(kKeepaliveBits == 152);
    CHECK(kOpenBits == 232);
    CHECK(kNotificationBits == 320);
    CHECK(kUpdateFixedBits == 184);
    // Registering twice is a no-op, not an error.
    CHECK(register_formats(reg));
}

TEST_CASE("7.3 the OPEN field list, with the model's own typo and no capability fields") {
    netlab::packet::FormatRegistry reg;
    REQUIRE(register_formats(reg));
    auto f = reg.find(BGPC_OPEN_PACKET);
    REQUIRE(f);
    REQUIRE(f->fields().size() == 9);
    CHECK(f->fields()[3].name == "Version");
    CHECK(f->fields()[3].bits == 16);
    CHECK(f->fields()[4].name == "My Autonomous System");
    CHECK(f->fields()[4].bits == 16);
    // Unsigned at the reference's width, so an AS above 32767 round-trips (7.3).
    CHECK(f->fields()[4].kind == FieldKind::UInt);
    CHECK(f->fields()[6].kind == FieldKind::UInt);
    CHECK(f->fields()[5].name == "Hold Time");
    CHECK(f->fields()[5].kind == FieldKind::Double);
    CHECK(f->fields()[5].bits == 16);
    CHECK(f->fields()[6].name == "BGP Identifier");
    CHECK(f->fields()[6].bits == 32);
    CHECK(f->fields()[7].name == "Optional Prameter Length");
    CHECK(f->fields()[7].bits == 0);
    CHECK(f->fields()[8].name == "Optional Parameters");
    CHECK(f->fields()[8].bits == 0);
    CHECK_FALSE(f->index_of("Capabilities"));
}

TEST_CASE("7.4 and 7.5 the UPDATE and NOTIFICATION field lists") {
    netlab::packet::FormatRegistry reg;
    REQUIRE(register_formats(reg));
    auto u = reg.find(BGPC_UPDATE_PACKET);
    REQUIRE(u);
    REQUIRE(u->fields().size() == 8);
    CHECK(u->fields()[3].name == "Withdrawn Rte Length");
    CHECK(u->fields()[3].bits == 16);
    CHECK(u->fields()[4].name == "Withdrawn Routes");
    CHECK(u->fields()[4].bits == 0);
    CHECK(u->fields()[5].name == "Path Attrs Length");
    CHECK(u->fields()[5].bits == 16);
    CHECK(u->fields()[6].name == "Path Attributes");
    CHECK(u->fields()[6].bits == 0);
    CHECK(u->fields()[7].name == "NLR Information");
    CHECK(u->fields()[7].bits == 0);

    auto n = reg.find(BGPC_NOTIFICATION_PACKET);
    REQUIRE(n);
    REQUIRE(n->fields().size() == 6);
    CHECK(n->fields()[3].name == "Error Code");
    CHECK(n->fields()[3].bits == 8);
    CHECK(n->fields()[4].name == "Error Subcode");
    CHECK(n->fields()[4].bits == 8);
    CHECK(n->fields()[5].name == "Data");
    CHECK(n->fields()[5].bits == 152);
}

TEST_CASE("20.2 test 13 the wire type codes, which are not the RFC's") {
    CHECK(static_cast<int>(PacketType::Open) == 1);
    CHECK(static_cast<int>(PacketType::KeepAlive) == 2);
    CHECK(static_cast<int>(PacketType::Update) == 3);
    CHECK(static_cast<int>(PacketType::Notification) == 4);

    in_process([] {
        using namespace netlab::process::kp;
        if (auto ka = keepalive_packet_create(); ka) {
            CHECK(packet_type_of(*ka).value_or(PacketType::None) == PacketType::KeepAlive);
            CHECK(ka->size_bits() == kKeepaliveBits);
            message_destroy(*ka);
        } else {
            CHECK(false);
        }
        // An AS number above 32767 and an identifier above 127.255.255.255 round-trip, which is
        // why those two fields are declared unsigned (7.3).
        if (auto op = open_packet_create(65001, 180.0, a4("200.1.2.3")); op) {
            CHECK(packet_type_of(*op).value_or(PacketType::None) == PacketType::Open);
            CHECK(op->size_bits() == kOpenBits);
            const auto f = open_fields_of(*op);
            CHECK(f.has_value());
            if (f) {
                CHECK(f->my_as == 65001);
                CHECK(f->hold_time == 180.0);
                CHECK(f->bgp_id == a4("200.1.2.3"));
            }
            // Version is never written.
            CHECK(op_pk_nfd_get_int32(*op, fields::kVersion).value_or(-1) == 0);
            message_destroy(*op);
        } else {
            CHECK(false);
        }
        if (auto nt = notification_packet_create(ErrorCode::HoldTimeExpiry); nt) {
            CHECK(packet_type_of(*nt).value_or(PacketType::None) == PacketType::Notification);
            CHECK(nt->size_bits() == kNotificationBits);
            CHECK(op_pk_nfd_get_int32(*nt, fields::kErrorCode).value_or(-1) == 3);
            CHECK(notification_error_of(*nt).value_or(ErrorCode::Cease) == ErrorCode::HoldTimeExpiry);
            // The subcode is never written, so it stays 0 (20.4 test 26).
            CHECK(op_pk_nfd_get_int32(*nt, fields::kErrorSubcode).value_or(-1) == 0);
            message_destroy(*nt);
        } else {
            CHECK(false);
        }
    });
}

TEST_CASE("7.4 the UPDATE builder sets the total size and the packet owns its payload") {
    in_process([] {
        PathAttrs a = default_path_attrs_create(PathOrigin::Igp);
        a.next_hop = nh("10.0.0.1");
        a.local_pref = BGPC_LOCAL_PREF_UNSET;
        local_as_add(a, 65001, PathSegType::AsSequence);
        auto pk = update_packet_create({}, {mp("10.0.0.0/24")}, a, Deviations::opnet_bug_compat());
        if (!pk) {
            CHECK(false);
            return;
        }
        CHECK(packet_type_of(*pk).value_or(PacketType::None) == PacketType::Update);
        // The modelled size is the formula's, not the length of the encoded payload.
        CHECK(pk->size_bits() == 384);
        const std::optional<UpdatePayload> p = update_payload_of(*pk);
        CHECK(p.has_value());
        if (!p) return;
        CHECK(p->nlr_information.size() == 1);
        CHECK(p->nlr_information.front() == mp("10.0.0.0/24"));
        CHECK(p->withdrawn_routes.empty());
        CHECK(p->path_attributes.has_value());
        if (p->path_attributes && p->path_attributes->base) {
            CHECK(p->path_attributes->base->as_path_length == 1);
            CHECK(p->path_attributes->base->next_hop == nh("10.0.0.1"));
        } else {
            CHECK(false);
        }
        // A copy carries an equal payload of its own, and destroying it leaves the original's
        // payload intact: the field is the packet's, so there is no shared ownership to lose.
        if (auto copy = update_packet_copy(*pk); copy) {
            const std::optional<UpdatePayload> q = update_payload_of(*copy);
            CHECK(q.has_value());
            if (q) CHECK(*q == *p);
            CHECK(copy->size_bits() == pk->size_bits());
            message_destroy(*copy);
        } else {
            CHECK(false);
        }
        CHECK(update_payload_of(*pk) == p);
        message_destroy(*pk);
    });
}

TEST_CASE("7.4 the payload round-trips through its encoding, every field populated") {
    UpdatePayload p;
    p.withdrawn_routes = {mp("10.0.0.0/24"), MpPrefix::vpnv4(p4("10.9.0.0/16"), 0x1122334455667788ull)};
    p.nlr_information = {mp("192.168.0.0/16"), MpPrefix::of_v6(*netaddr::Ipv6Prefix::parse("2001:db8::/32"))};
    PathAttrs a = default_path_attrs_create(PathOrigin::Egp);
    local_as_add(a, 65001, PathSegType::AsSequence);
    local_as_add(a, 65002, PathSegType::AsSequence);
    local_as_add(a, 64999, PathSegType::AsConfedSequence);
    a.next_hop = nh("10.0.0.1");
    a.multi_exit_disc = 1234;
    a.local_pref = 77;
    a.originator_id = a4("1.2.3.4");
    a.cluster_list = {a4("5.6.7.8"), a4("9.10.11.12")};
    a.community_set = {std_community(0xFFFFFF01u), 42};
    MpNlri reach;
    reach.afi = BGPC_AFI_IPV6;
    reach.safi = BGPC_SAFI_UNICAST;
    reach.nhop_address = Addr::v4_mapped(a4("10.0.0.1"));
    reach.prefixes = {MpPrefix::of_v6(*netaddr::Ipv6Prefix::parse("2001:db8::/32"))};
    MpNlri unreach;
    unreach.afi = BGPC_AFI_IPV4;
    unreach.safi = BGPC_SAFI_VPNV4;
    unreach.prefixes = {MpPrefix::vpnv4(p4("10.9.0.0/16"), 7)};
    p.path_attributes = PathAttrsInPkt{a, reach, unreach};

    const Bytes blob = update_payload_encode(p);
    const std::optional<UpdatePayload> back = update_payload_decode(blob);
    REQUIRE(back.has_value());
    CHECK(*back == p);
    // A truncated or over-long blob decodes to nothing rather than to garbage.
    CHECK_FALSE(update_payload_decode(std::span<const std::byte>(blob).first(blob.size() - 1)).has_value());
    Bytes longer = blob;
    longer.push_back(std::byte{0});
    CHECK_FALSE(update_payload_decode(longer).has_value());
    // The empty payload round-trips too.
    const UpdatePayload empty;
    REQUIRE(update_payload_decode(update_payload_encode(empty)).has_value());
    CHECK(*update_payload_decode(update_payload_encode(empty)) == empty);
}

// ---- RFC known-answer vectors -------------------------------------------------------------------
// Where the reference agrees with the standard the numbers below are the standard's; where it
// disagrees, the test pins BOTH, so the deviation table of spec 18 stays honest.

TEST_CASE("RFC 4271 known answers: the header and the OPEN are 19 and 29 octets") {
    // RFC 4271 section 4.1: Marker 16 octets, Length 2, Type 1 -> 19 octets.
    CHECK(kHeaderBits / 8 == 19);
    // RFC 4271 section 4.2: an OPEN with no optional parameters is 19 + 10 = 29 octets. The
    // reference gets there differently -- 2 octets of Version and nothing for the optional
    // parameter length instead of 1 and 1 -- so the totals coincide by accident (7.3).
    CHECK(kOpenBits / 8 == 29);
    // RFC 4271 section 4.4: a KEEPALIVE is the header alone.
    CHECK(kKeepaliveBits / 8 == 19);
    // RFC 4271 section 4.3: an UPDATE's fixed part is the header plus two 2-octet lengths = 23.
    CHECK(kUpdateFixedBits / 8 == 23);
    // RFC 4271 section 4.5: NOTIFICATION is the header plus 1 + 1 + data. The reference's data
    // field is a fixed 19 octets, so every NOTIFICATION is 40 octets (7.5).
    CHECK(kNotificationBits / 8 == 40);
    CHECK((kHeaderBits + 8 + 8 + 152) / 8 == 40);
}

TEST_CASE("RFC 4271 known answers: the message type codes the reference does NOT use") {
    // RFC 4271 section 4.1: OPEN 1, UPDATE 2, NOTIFICATION 3, KEEPALIVE 4.
    struct Row {
        PacketType ours;
        int rfc;
    };
    const std::vector<Row> rows = {
        {PacketType::Open, 1},
        {PacketType::Update, 2},
        {PacketType::Notification, 3},
        {PacketType::KeepAlive, 4},
    };
    int agree = 0;
    for (const Row& r : rows) {
        if (static_cast<int>(r.ours) == r.rfc) ++agree;
    }
    // Only OPEN agrees: UPDATE and KEEPALIVE are swapped and NOTIFICATION is 4 instead of 3.
    CHECK(agree == 1);
    CHECK(static_cast<int>(PacketType::Open) == 1);
    CHECK(static_cast<int>(PacketType::Update) == 3);
    CHECK(static_cast<int>(PacketType::KeepAlive) == 2);
    CHECK(static_cast<int>(PacketType::Notification) == 4);
}

TEST_CASE("RFC known answers: the AS-path segment codes and the well-known communities") {
    // RFC 4271 section 4.3: AS_SET 1, AS_SEQUENCE 2. RFC 5065: AS_CONFED_SEQUENCE 3,
    // AS_CONFED_SET 4. The reference's ordinals are its own enum, not the wire codes (2.5).
    CHECK(static_cast<int>(PathSegType::AsSet) == 0);
    CHECK(static_cast<int>(PathSegType::AsSequence) == 1);
    CHECK(static_cast<int>(PathSegType::AsConfedSet) == 2);
    CHECK(static_cast<int>(PathSegType::AsConfedSequence) == 3);

    // RFC 1997: NO_EXPORT 0xFFFFFF01, NO_ADVERTISE 0xFFFFFF02, NO_EXPORT_SUBCONFED 0xFFFFFF03,
    // and the "Internet" community 0.
    CHECK(BGPC_COMMUNITY_NO_EXPORT == 0xFFFFFF01u);
    CHECK(BGPC_COMMUNITY_NO_ADVERTISE == 0xFFFFFF02u);
    CHECK(BGPC_COMMUNITY_NO_EXPORT_SUBCONFED == 0xFFFFFF03u);
    CHECK(BGPC_COMMUNITY_INTERNET == 0u);
    // Stored with the 0xFFFF tag that marks a 32-bit community (8.5).
    CHECK(std_community_value(kNoExport) == BGPC_COMMUNITY_NO_EXPORT);
    CHECK(std_community_value(kNoAdvertise) == BGPC_COMMUNITY_NO_ADVERTISE);
    CHECK(std_community_value(kNoExportSubconfed) == BGPC_COMMUNITY_NO_EXPORT_SUBCONFED);

    // RFC 4271 section 4.3: ORIGIN is IGP 0, EGP 1, INCOMPLETE 2 -- here the reference and the
    // standard agree, and decision step 5 relies on the ordering.
    CHECK(static_cast<int>(PathOrigin::Igp) == 0);
    CHECK(static_cast<int>(PathOrigin::Egp) == 1);
    CHECK(static_cast<int>(PathOrigin::Incomplete) == 2);

    // RFC 4760 / 4364: the AFI and SAFI values the multiprotocol block carries.
    CHECK(BGPC_AFI_IPV4 == 1);
    CHECK(BGPC_AFI_IPV6 == 2);
    CHECK(BGPC_SAFI_UNICAST == 1);
    CHECK(BGPC_SAFI_VPNV4 == 128);
}

TEST_CASE("RFC 4271 known answers: the error codes the reference does NOT send") {
    // RFC 4271 section 4.5: 1 Message Header Error, 2 OPEN Message Error, 3 UPDATE Message
    // Error, 4 Hold Timer Expired, 5 Finite State Machine Error, 6 Cease. The reference's
    // ordinals are the RFC's 1..5 shifted down by one, and 5..8 are its own inventions (2.5).
    CHECK(static_cast<int>(ErrorCode::MessageHeader) == 0);
    CHECK(static_cast<int>(ErrorCode::OpenMessage) == 1);
    CHECK(static_cast<int>(ErrorCode::UpdateMessage) == 2);
    CHECK(static_cast<int>(ErrorCode::HoldTimeExpiry) == 3);
    CHECK(static_cast<int>(ErrorCode::Fsm) == 4);
    CHECK(static_cast<int>(ErrorCode::MaxRetries) == 5);
    CHECK(static_cast<int>(ErrorCode::TcpAbort) == 6);
    CHECK(static_cast<int>(ErrorCode::FastFallover) == 7);
    CHECK(static_cast<int>(ErrorCode::Cease) == 8);
    // RFC 4271's Cease is 6; the reference writes 8 on the wire (7.5.1).
    CHECK(static_cast<int>(ErrorCode::Cease) != 6);
    // And the RFC's reserved port.
    CHECK(BGPC_TCP_RESERVED_PORT == 179);
}

TEST_CASE("20.13 test 77 a withdrawal-only UPDATE has no path attributes") {
    in_process([] {
        auto pk = update_packet_create({mp("10.0.0.0/24"), mp("10.0.1.0/24")}, {}, std::nullopt, Deviations{});
        if (!pk) {
            CHECK(false);
            return;
        }
        CHECK(pk->size_bits() == 248);
        const std::optional<UpdatePayload> p = update_payload_of(*pk);
        CHECK(p.has_value());
        if (!p) return;
        CHECK(p->withdrawn_routes.size() == 2);
        CHECK(p->nlr_information.empty());
        CHECK_FALSE(p->path_attributes.has_value());
        message_destroy(*pk);
    });
}
