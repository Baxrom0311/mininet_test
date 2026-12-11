// Editing a packet format. The widths are the interesting part: every one of these refusals is
// a rule the loader's validator enforces, and the point of enforcing it here is that the user
// finds out while they are typing rather than when they try to save.
#include <catch2/catch_test_macros.hpp>

#include "netlab/model/io.hpp"
#include "netlab/ui/packet_commands.hpp"
#include "sample.hpp"

using namespace netlab;
using netlab::ui::EditError;
using netlab::ui::test::apply_revert_equal;
using netlab::ui::test::refused;
using netlab::ui::test::sample;

namespace {

const model::PacketFormat& format(const model::Model& m, const std::string& name) {
    for (const model::PacketFormat& pf : m.packet_formats) {
        if (pf.name == name) return pf;
    }
    FAIL("no such packet format");
    return m.packet_formats.front();
}

}  // namespace

TEST_CASE("a field is appended and taken back") {
    model::Model m = sample();
    ui::AddField add = ui::AddField::integer("ip_hdr", "protocol", 8);
    apply_revert_equal(m, add);
    REQUIRE(add.apply(m) == EditError::Ok);
    CHECK(format(m, "ip_hdr").fields.size() == 3);
    CHECK(format(m, "ip_hdr").fields.back().name == "protocol");
}

TEST_CASE("a field width has to be one the type can carry") {
    model::Model m = sample();
    SECTION("an integer of 0 bits") {
        ui::AddField add = ui::AddField::integer("ip_hdr", "x", 0);
        refused(m, add, EditError::ValueInvalid);
    }
    SECTION("an integer of 65 bits") {
        ui::AddField add = ui::AddField::integer("ip_hdr", "x", 65);
        refused(m, add, EditError::ValueInvalid);
    }
    SECTION("a float of 37 bits") {
        model::PacketField f;
        f.name = "x";
        f.type = model::FieldType::Float;
        f.bits = 37;
        ui::AddField add("ip_hdr", f);
        refused(m, add, EditError::ValueInvalid);
    }
    SECTION("a bytes field that is not a whole number of bytes") {
        model::PacketField f;
        f.name = "x";
        f.type = model::FieldType::Bytes;
        f.bits = 12;
        ui::AddField add("ip_hdr", f);
        refused(m, add, EditError::ValueInvalid);
    }
    SECTION("a packet field with a width of its own") {
        model::PacketField f;
        f.name = "x";
        f.type = model::FieldType::Packet;
        f.bits = 8;
        f.format_ref = "ip_hdr";
        ui::AddField add("frame", f);
        refused(m, add, EditError::ValueInvalid);
    }
    SECTION("and a float of 64 bits is fine") {
        model::PacketField f;
        f.name = "x";
        f.type = model::FieldType::Float;
        f.bits = 64;
        ui::AddField add("ip_hdr", f);
        apply_revert_equal(m, add);
    }
    SECTION("as is a variable-length bytes field") {
        model::PacketField f;
        f.name = "data";
        f.type = model::FieldType::Bytes;
        f.bits = 0;
        ui::AddField add("ip_hdr", f);
        apply_revert_equal(m, add);
    }
}

TEST_CASE("a packet field names a format, and may not make one contain itself") {
    model::Model m = sample();
    SECTION("the format has to exist") {
        model::PacketField f;
        f.name = "inner";
        f.type = model::FieldType::Packet;
        f.format_ref = "nope";
        ui::AddField add("ip_hdr", f);
        refused(m, add, EditError::NoSuchObject);
    }
    SECTION("a format may not carry itself") {
        model::PacketField f;
        f.name = "inner";
        f.type = model::FieldType::Packet;
        f.format_ref = "ip_hdr";
        ui::AddField add("ip_hdr", f);
        refused(m, add, EditError::WouldCycle);
    }
    SECTION("nor one that carries it: frame carries ip_hdr, so ip_hdr may not carry frame") {
        model::PacketField f;
        f.name = "inner";
        f.type = model::FieldType::Packet;
        f.format_ref = "frame";
        ui::AddField add("ip_hdr", f);
        refused(m, add, EditError::WouldCycle);
    }
    SECTION("a non-packet field may not name one") {
        model::PacketField f;
        f.name = "x";
        f.type = model::FieldType::Integer;
        f.bits = 8;
        f.format_ref = "ip_hdr";
        ui::AddField add("ip_hdr", f);
        refused(m, add, EditError::ValueInvalid);
    }
}

TEST_CASE("a field is deleted from the middle and comes back there") {
    model::Model m = sample();
    ui::DeleteField del("ip_hdr", "ttl");  // the first of two
    apply_revert_equal(m, del);
    REQUIRE(del.apply(m) == EditError::Ok);
    REQUIRE(format(m, "ip_hdr").fields.size() == 1);
    CHECK(format(m, "ip_hdr").fields.front().name == "src");
    del.revert(m);
    CHECK(format(m, "ip_hdr").fields.front().name == "ttl");
}

TEST_CASE("a width is changed and taken back") {
    model::Model m = sample();
    SECTION("to a legal one") {
        ui::SetFieldWidth set("ip_hdr", "ttl", 16);
        apply_revert_equal(m, set);
    }
    SECTION("to an illegal one") {
        ui::SetFieldWidth set("ip_hdr", "ttl", 100);
        refused(m, set, EditError::ValueInvalid);
    }
    SECTION("on a field that is not there") {
        ui::SetFieldWidth set("ip_hdr", "nope", 16);
        refused(m, set, EditError::NoSuchObject);
    }
}

TEST_CASE("a type change carries the new width with it") {
    model::Model m = sample();
    SECTION("integer to bytes") {
        ui::SetFieldType set("ip_hdr", "src", model::FieldType::Bytes, 48);
        apply_revert_equal(m, set);
        REQUIRE(set.apply(m) == EditError::Ok);
        CHECK(format(m, "ip_hdr").fields[1].type == model::FieldType::Bytes);
        CHECK(format(m, "ip_hdr").fields[1].bits == 48);
    }
    SECTION("with a width the new type cannot carry") {
        ui::SetFieldType set("ip_hdr", "src", model::FieldType::Float, 8);
        refused(m, set, EditError::ValueInvalid);
    }
    SECTION("to a packet field, which needs a format and no width") {
        ui::SetFieldType set("frame", "preamble", model::FieldType::Packet, 0, "ip_hdr");
        apply_revert_equal(m, set);
    }
    SECTION("to a packet field that would make a cycle") {
        ui::SetFieldType set("ip_hdr", "ttl", model::FieldType::Packet, 0, "frame");
        refused(m, set, EditError::WouldCycle);
    }
    SECTION("a default value that belongs to the old type is dropped, and comes back on revert") {
        model::PacketField f;
        f.name = "proto";
        f.type = model::FieldType::Integer;
        f.bits = 8;
        f.has_default = true;
        f.default_value = model::Value::integer(17);
        ui::AddField add("ip_hdr", f);
        REQUIRE(add.apply(m) == EditError::Ok);
        const model::Model with_default = m;

        ui::SetFieldType set("ip_hdr", "proto", model::FieldType::Bytes, 32);
        REQUIRE(set.apply(m) == EditError::Ok);
        CHECK_FALSE(format(m, "ip_hdr").fields.back().has_default);
        CHECK(model::validate(m).has_value());
        set.revert(m);
        REQUIRE(m == with_default);
    }
}

TEST_CASE("a field is moved in the header, and the move is its own inverse") {
    model::Model m = sample();
    ui::ReorderField move("ip_hdr", 0, 1);
    const model::Model before = m;
    REQUIRE(move.apply(m) == EditError::Ok);
    CHECK(format(m, "ip_hdr").fields[0].name == "src");
    CHECK(format(m, "ip_hdr").fields[1].name == "ttl");
    move.revert(m);
    REQUIRE(m == before);

    SECTION("past the end") {
        ui::ReorderField bad("ip_hdr", 0, 5);
        refused(m, bad, EditError::IndexOutOfRange);
    }
}

TEST_CASE("the width of a format is the sum of its fields, carried formats included") {
    model::Model m = sample();
    SECTION("a flat one") {
        const ui::FormatWidth w = ui::format_width(m, "ip_hdr");
        CHECK(w.bits == 40);  // 8 + 32
        CHECK_FALSE(w.variable);
        CHECK_FALSE(w.cyclic);
    }
    SECTION("one that carries another") {
        const ui::FormatWidth w = ui::format_width(m, "frame");
        CHECK(w.bits == 96);  // 56 + (8 + 32)
        CHECK_FALSE(w.variable);
    }
    SECTION("a variable-length field makes the width a fixed part plus the rest") {
        model::PacketField f;
        f.name = "data";
        f.type = model::FieldType::Bytes;
        f.bits = 0;
        ui::AddField add("ip_hdr", f);
        REQUIRE(add.apply(m) == EditError::Ok);
        const ui::FormatWidth w = ui::format_width(m, "frame");
        CHECK(w.bits == 96);
        CHECK(w.variable);
    }
    SECTION("a format that is not there has no width") {
        CHECK(ui::format_width(m, "nope") == ui::FormatWidth{});
    }
    SECTION("a cycle the editor is holding mid-edit stops the walk instead of running for ever") {
        // The loader refuses this, so it can only exist between two commands - but the ruler is
        // drawn on every keystroke, so it has to survive it.
        m.packet_formats.front().fields[1].format_ref = "frame";
        const ui::FormatWidth w = ui::format_width(m, "frame");
        CHECK(w.cyclic);
    }
}
