#include <catch2/catch_test_macros.hpp>

#include "netlab/packet/format.hpp"

using namespace netlab::packet;

TEST_CASE("format validation") {
    CHECK_FALSE(Format::make({"", {}}));
    CHECK(Format::make({"x", {FieldDef::uint_("a", 0)}}).error().code == Errc::invalid_format);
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
    CHECK_FALSE(reg.add({"bad", {FieldDef::uint_("a", 0)}}));
    REQUIRE(reg.all().size() == 2);
    CHECK(reg.all()[0]->name() == "b");  // registration order, not alphabetical
    CHECK(reg.find("a") == reg.all()[1]);
    CHECK(reg.find("zzz") == nullptr);
}
