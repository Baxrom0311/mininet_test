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
    auto f = Format::make({"narrow_real", {FieldDef::uint_("a", 8), FieldDef{"hold", FieldKind::Double, 16}}});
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
    auto zero = Format::make({"zero_real", {FieldDef{"d", FieldKind::Double, 0}}});
    REQUIRE(zero);
    CHECK(*(*zero)->fixed_bits() == 64);
    CHECK((*zero)->serializable());
    // Above 64 is still refused.
    CHECK(Format::make({"x", {FieldDef{"d", FieldKind::Double, 65}}}).error().code == Errc::invalid_format);
}
