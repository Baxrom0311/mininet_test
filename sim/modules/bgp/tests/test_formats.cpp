// spec-bgp.md section 7 and acceptance tests 5-8 and 13: the four packet formats.
//
// The KP-based builders run inside `in_process`, so the bodies below use CHECK and explicit
// guards rather than REQUIRE: a REQUIRE throws, and the throw would travel out through the
// kernel's event handler.
#include <catch2/catch_test_macros.hpp>

#include "bgpfix.hpp"

using namespace netlab::bgp;
using namespace netlab::bgp::testing;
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
    CHECK(bits(BGPC_KEEPALIVE_PACKET) == 152);
    CHECK(bits(BGPC_OPEN_PACKET) == 232);
    CHECK(bits(BGPC_NOTIFICATION_PACKET) == 320);
    CHECK(bits(BGPC_UPDATE_PACKET) == 184);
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

TEST_CASE("7.4 the UPDATE builder sets the total size and owns its payload") {
    in_process([] {
        const std::size_t before = update_payload_live_count();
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
        CHECK(pk->size_bits() == 384);
        CHECK(update_payload_live_count() == before + 1);
        UpdatePayload* p = update_payload_of(*pk);
        CHECK(p != nullptr);
        if (p != nullptr) {
            CHECK(p->nlr_information.size() == 1);
            CHECK(p->nlr_information.front() == mp("10.0.0.0/24"));
            CHECK(p->withdrawn_routes.empty());
            CHECK(p->path_attributes.has_value());
            if (p->path_attributes && p->path_attributes->base) {
                CHECK(p->path_attributes->base->as_path_length == 1);
            }
        }
        // A deep copy owns its own payload.
        if (auto copy = update_packet_copy(*pk); copy) {
            CHECK(update_payload_live_count() == before + 2);
            UpdatePayload* q = update_payload_of(*copy);
            CHECK(q != p);
            if (q != nullptr && p != nullptr) CHECK(q->nlr_information == p->nlr_information);
            message_destroy(*copy);
            CHECK(update_payload_live_count() == before + 1);
        } else {
            CHECK(false);
        }
        message_destroy(*pk);
        CHECK(update_payload_live_count() == before);
    });
}

TEST_CASE("20.13 test 77 a withdrawal-only UPDATE has no path attributes") {
    in_process([] {
        const std::size_t before = update_payload_live_count();
        auto pk = update_packet_create({mp("10.0.0.0/24"), mp("10.0.1.0/24")}, {}, std::nullopt, Deviations{});
        if (!pk) {
            CHECK(false);
            return;
        }
        CHECK(pk->size_bits() == 248);
        UpdatePayload* p = update_payload_of(*pk);
        CHECK(p != nullptr);
        if (p != nullptr) {
            CHECK(p->withdrawn_routes.size() == 2);
            CHECK(p->nlr_information.empty());
            CHECK_FALSE(p->path_attributes.has_value());
        }
        message_destroy(*pk);
        CHECK(update_payload_live_count() == before);
    });
}
