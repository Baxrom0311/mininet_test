#include <catch2/catch_test_macros.hpp>

#include "netlab/packet/format.hpp"
#include "netlab/packet/record.hpp"

using namespace netlab::packet;

TEST_CASE("format validation") {
    CHECK_FALSE(Format::make({"", {}}));
    // Width 0 is legal: it declares a pseudo field (see the test at the end of this file).
    CHECK(Format::make({"x", {FieldDef::uint_("a", 0)}}).has_value());
    CHECK(Format::make({"x", {FieldDef::uint_("a", 65)}}).error().code == Errc::invalid_format);
    CHECK(Format::make({"x", {FieldDef::uint_("a", 3), FieldDef::int_("a", 3)}}).error().code == Errc::invalid_format);
    CHECK(Format::make({"x", {FieldDef::string("s", 12)}}).error().code == Errc::invalid_format);
    CHECK(Format::make({"x", {FieldDef::uint_("", 3)}}).error().code == Errc::invalid_format);
    auto ok = Format::make({"x", {FieldDef::uint_("a", 3), FieldDef::real("d"), FieldDef::bytes("b", 16)}});
    REQUIRE(ok);
    CHECK((*ok)->serializable());
    CHECK(*(*ok)->fixed_bits() == 3 + 64 + 16);
    CHECK(*(*ok)->index_of("d") == 1);
    CHECK_FALSE((*ok)->index_of("zz"));
}

TEST_CASE("variable and packet fields are not serializable") {
    auto v = Format::make({"v", {FieldDef::string("s")}});
    REQUIRE(v);
    CHECK_FALSE((*v)->serializable());
    CHECK_FALSE((*v)->fixed_bits());
    auto n = Format::make({"n", {FieldDef::packet("p")}});
    REQUIRE(n);
    CHECK_FALSE((*n)->serializable());
}

TEST_CASE("registry is ordered and rejects duplicates") {
    FormatRegistry reg;
    REQUIRE(reg.add({"b", {FieldDef::uint_("a", 1)}}));
    REQUIRE(reg.add({"a", {FieldDef::uint_("a", 1)}}));
    CHECK(reg.add({"a", {}}).error().code == Errc::duplicate_format);
    CHECK_FALSE(reg.add({"bad", {FieldDef::uint_("a", 65)}}));
    REQUIRE(reg.all().size() == 2);
    CHECK(reg.all()[0]->name() == "b");  // registration order, not alphabetical
    CHECK(reg.find("a") == reg.all()[1]);
    CHECK(reg.find("zzz") == nullptr);
}

TEST_CASE("zero-width integer fields are pseudo fields") {
    // Declared width 0: the field holds a value of unrestricted range, contributes nothing to
    // the size, and makes the format unserializable. A format of only such fields has a fixed
    // size of 0, which is what the application-layer formats of the reference library look like.
    auto f = Format::make(
        {"pseudo", {FieldDef::int_("command", 0), FieldDef::uint_("count", 0), FieldDef::uint_("flags", 4)}});
    REQUIRE(f);
    CHECK_FALSE((*f)->serializable());
    REQUIRE((*f)->fixed_bits());
    CHECK(*(*f)->fixed_bits() == 4);

    Record r(*f);
    CHECK(r.size_bits() == 4);  // only `flags` has a width
    REQUIRE(r.set_int("command", -1000000));
    REQUIRE(r.set_uint("count", ~std::uint64_t{0}));
    CHECK(*r.get_int("command") == -1000000);
    CHECK(*r.get_uint("count") == ~std::uint64_t{0});
    CHECK(r.size_bits() == 4);
    // Width-limited fields keep their range check.
    CHECK_FALSE(r.set_uint("flags", 16));
    REQUIRE(r.set_uint("flags", 15));
    CHECK(r.size_bits() == 4);

    auto all_pseudo = Format::make({"gna_like", {FieldDef::int_("command", 0), FieldDef::int_("count", 0)}});
    REQUIRE(all_pseudo);
    CHECK(*(*all_pseudo)->fixed_bits() == 0);
    CHECK_FALSE((*all_pseudo)->serializable());
}

TEST_CASE("a real field may be narrower than 64 bits, and then the format is not serializable") {
    // The reference library's BGP OPEN carries its hold time as a 16-bit floating-point field:
    // it occupies 16 bits of the packet and holds a real number (sim/docs/spec-bgp.md 7.3).
    auto f = Format::make({"narrow_real", {FieldDef::uint_("a", 8), FieldDef{"hold", FieldKind::Double, 16, {}}}});
    REQUIRE(f);
    CHECK_FALSE((*f)->serializable());
    REQUIRE((*f)->fixed_bits());
    CHECK(*(*f)->fixed_bits() == 24);

    Record r(*f);
    CHECK(r.size_bits() == 24);
    REQUIRE(r.set_double("hold", 90.5));
    CHECK(*r.get_double("hold") == 90.5);
    CHECK(r.size_bits() == 24);

    // 64 bits stays the serializable default, and a declared width of 0 still means 64.
    auto wide = Format::make({"wide_real", {FieldDef::real("d")}});
    REQUIRE(wide);
    CHECK((*wide)->serializable());
    CHECK(*(*wide)->fixed_bits() == 64);
    auto zero = Format::make({"zero_real", {FieldDef{"d", FieldKind::Double, 0, {}}}});
    REQUIRE(zero);
    CHECK(*(*zero)->fixed_bits() == 64);
    CHECK((*zero)->serializable());
    // Above 64 is still refused.
    CHECK(Format::make({"x", {FieldDef{"d", FieldKind::Double, 65, {}}}}).error().code == Errc::invalid_format);
}

// add_shared: the registration a module uses for a format that a peer module of the same stack
// also declares. Yielding to the registered definition is right only when the two agree.
TEST_CASE("add_shared accepts an identical declaration and refuses a different one", "[format]") {
    const auto def = [] {
        FormatDef d;
        d.name = "inet_encap_req";
        d.fields = {FieldDef::int_("connection_class", 0), FieldDef::string("dest_addr"),
                    FieldDef::int_("TTL", 0)};
        return d;
    };

    FormatRegistry reg;

    SECTION("a free name is registered") {
        auto first = reg.add_shared(def());
        REQUIRE(first);
        CHECK((*first)->fields().size() == 3);
    }

    SECTION("an identical declaration yields the registered format, not a second one") {
        auto first = reg.add_shared(def());
        REQUIRE(first);
        auto second = reg.add_shared(def());
        REQUIRE(second);
        CHECK(*second == *first);  // the same Format object
        CHECK(reg.all().size() == 1);
    }

    SECTION("a differing field kind is refused and the message names the field") {
        REQUIRE(reg.add_shared(def()));
        auto d = def();
        d.fields[1] = FieldDef::uint_("dest_addr", 32);
        auto r = reg.add_shared(std::move(d));
        REQUIRE_FALSE(r);
        CHECK(r.error().code == Errc::conflicting_format);
        CHECK(r.error().message.find("dest_addr") != std::string::npos);
        CHECK(r.error().message.find("string") != std::string::npos);
    }

    SECTION("a differing width is refused") {
        REQUIRE(reg.add_shared(def()));
        auto d = def();
        d.fields[2] = FieldDef::int_("TTL", 32);
        auto r = reg.add_shared(std::move(d));
        REQUIRE_FALSE(r);
        CHECK(r.error().code == Errc::conflicting_format);
        CHECK(r.error().message.find("TTL") != std::string::npos);
    }

    SECTION("a renamed field is refused, and its position is named") {
        REQUIRE(reg.add_shared(def()));
        auto d = def();
        d.fields[1] = FieldDef::string("destination_addr");
        auto r = reg.add_shared(std::move(d));
        REQUIRE_FALSE(r);
        CHECK(r.error().code == Errc::conflicting_format);
        CHECK(r.error().message.find("field 2") != std::string::npos);
    }

    SECTION("a missing field is refused, and the extra one is named") {
        REQUIRE(reg.add_shared(def()));
        auto d = def();
        d.fields.pop_back();
        auto r = reg.add_shared(std::move(d));
        REQUIRE_FALSE(r);
        CHECK(r.error().code == Errc::conflicting_format);
        CHECK(r.error().message.find("TTL") != std::string::npos);
    }

    SECTION("the same fields in a different order are a different format") {
        // Two formats listing the same fields in a different order pack to different bytes, so
        // the agreement has to be on order too.
        REQUIRE(reg.add_shared(def()));
        auto d = def();
        std::swap(d.fields[0], d.fields[2]);
        auto r = reg.add_shared(std::move(d));
        REQUIRE_FALSE(r);
        CHECK(r.error().code == Errc::conflicting_format);
    }

    SECTION("add() itself still refuses any duplicate, agreeing or not") {
        REQUIRE(reg.add(def()));
        auto r = reg.add(def());
        REQUIRE_FALSE(r);
        CHECK(r.error().code == Errc::duplicate_format);
    }
}

// ---- declared field defaults (finding K1) ------------------------------------------------------
//
// The reference's format files declare a default per field -- `strings -n 1
// ip/ip_encap_req_v4.ic.m` renders each attribute as `@@@<name>@<type>@<default>@<flag>@`, and that
// file says `TTL@integer@32` and `out_intf_index@integer@-50`. Until 2026-12-18 FieldDef could not
// express one and every field started at the kind's zero.

TEST_CASE("a field starts at its declared default", "[format][default]") {
    auto f = Format::make({"defaults",
                           {FieldDef::int_("ttl", 0, 32), FieldDef::int_("out_intf", 0, -50),
                            FieldDef::uint_("u", 16, 7u), FieldDef::real("r", 2.5),
                            FieldDef::string("s", 0, std::string("x")), FieldDef::int_("plain", 0)}});
    REQUIRE(f);
    Record r{*f};
    CHECK(r.get_int("ttl").value() == 32);
    CHECK(r.get_int("out_intf").value() == -50);
    CHECK(r.get_uint("u").value() == 7u);
    CHECK(r.get_double("r").value() == 2.5);
    CHECK(r.get_string("s").value() == "x");
    // A field with no declared default still reads as the kind's zero, which is what an
    // undefaulted reference field reads as.
    CHECK(r.get_int("plain").value() == 0);
}

TEST_CASE("a declared default is still overwritten by a write", "[format][default]") {
    auto f = Format::make({"d2", {FieldDef::int_("ttl", 0, 32)}});
    REQUIRE(f);
    Record r{*f};
    REQUIRE(r.set_int("ttl", 1));
    CHECK(r.get_int("ttl").value() == 1);
    // and a fresh record is back at the default, i.e. the default lives in the format
    Record fresh{*f};
    CHECK(fresh.get_int("ttl").value() == 32);
}

TEST_CASE("a default of the wrong kind is refused", "[format][default]") {
    FieldDef d{"x", FieldKind::Int, 0, {}};
    d.initial = FieldDefault{std::in_place_index<0>, std::uint64_t{5}};  // UInt default on an Int field
    auto f = Format::make({"bad", {d}});
    REQUIRE_FALSE(f);
    CHECK(f.error().code == Errc::invalid_format);
}
