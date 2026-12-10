// Identifiers and NET parsing (spec-isis.md section 3).
#include <catch2/catch_test_macros.hpp>

#include <set>
#include <vector>

#include "netlab/isis/id.hpp"

using namespace netlab::isis;

namespace {
Id id(std::string_view hex) { return *Id::from_hex(hex); }
}  // namespace

TEST_CASE("an identifier is bytes with a canonical hex rendering") {
    const Id a = id("1111.1111.1111");
    CHECK(a.len() == 6);
    CHECK(a.hex() == "111111111111");
    CHECK(a.dotted() == "1111.1111.1111");
    CHECK(id("aabbcc").hex() == "AABBCC");
    CHECK(id("").len() == 0);
    CHECK(!Id::from_hex("11223").has_value());   // odd number of digits
    CHECK(!Id::from_hex("11.2g").has_value());   // not a hex digit
    CHECK(!Id::from_hex(std::string(34, 'a')).has_value());  // longer than 16 bytes
}

TEST_CASE("compare over the shorter of two ids treats a prefix as equal (spec 3.1)") {
    const Id sys = id("111111111111");
    const Id lan = Id::lan_id(sys, 3);        // the LAN id an IS-Neighbours entry carries
    const Id psn = Id::lsp_id(sys, 3, 0);     // the pseudonode LSP id it has to find (spec 14.1)
    const Id lsp = Id::lsp_id(sys, 0, 0);     // the router's own LSP id
    CHECK(lan.len() == 7);
    CHECK(lsp.len() == 8);
    // kDefaultIdLen: compare only as far as the shorter id goes, so the 7-byte LAN id matches
    // the 8-byte pseudonode LSP id it is a prefix of.
    CHECK(Id::compare(lan, psn, kDefaultIdLen) == 0);
    CHECK(Id::compare(sys, lsp, kDefaultIdLen) == 0);
    CHECK(Id::compare(sys, psn, kDefaultIdLen) == 0);  // and so does the bare system id
    CHECK(Id::compare(lan, lsp, kDefaultIdLen) == 1);  // but a different circuit byte does not
    // An explicit length compares exactly that many bytes.
    CHECK(Id::compare(sys, lsp, 6) == 0);
    CHECK(Id::compare(lan, psn, 7) == 0);
    // A length longer than one of the ids sorts the shorter one first, as strncmp does.
    CHECK(Id::compare(sys, lsp, 8) == -1);
    CHECK(Id::compare(lsp, sys, 8) == 1);
}

TEST_CASE("compare_with_length orders the LSP database by length first (spec 11.1)") {
    const Id a = id("111111111111");        // 6 bytes
    const Id b = id("00000000000000");      // 7 bytes, numerically smaller
    CHECK(Id::compare_with_length(a, b) == -1);
    CHECK(Id::compare_with_length(b, a) == 1);
    CHECK(Id::compare_with_length(a, a) == 0);
    // Equal lengths fall through to the byte comparison, which is the hex-string order.
    CHECK(Id::compare_with_length(id("111111111111"), id("222222222222")) == -1);
    CHECK(Id::compare_with_length(id("AA"), id("0B")) == 1);
}

TEST_CASE("the DIS election's comparison is a byte-wise comparison of equal-length system ids") {
    CHECK(Id::compare(id("111111111111"), id("333333333333"), kDefaultIdLen) == -1);
    CHECK(Id::compare(id("333333333333"), id("222222222222"), kDefaultIdLen) == 1);
}

TEST_CASE("LAN, LSP and neighbour ids are built by appending bytes (spec 3.3)") {
    const Id sys = id("1111.1111.1111");
    CHECK(Id::lan_id(sys, 2).hex() == "11111111111102");
    CHECK(Id::lsp_id(sys, 0, 0).hex() == "1111111111110000");
    CHECK(Id::lsp_id(sys, 3, 0).hex() == "1111111111110300");
    CHECK(Id::nbr_id(sys).hex() == "11111111111100");
    CHECK(Id::lan_id(sys, 2).is_psn_id());
    CHECK(!Id::nbr_id(sys).is_psn_id());
    CHECK(Id::lsp_id(sys, 3, 0).is_psn_lsp_id());
    CHECK(!Id::lsp_id(sys, 0, 0).is_psn_lsp_id());
    CHECK(Id::lsp_id(sys, 3, 0).prefix(6) == sys);
}

TEST_CASE("two area lists share an area when any pair of ids matches as a prefix (spec 3.4)") {
    const std::vector<Id> a{id("490001"), id("490002")};
    const std::vector<Id> b{id("490003"), id("490002")};
    const std::vector<Id> c{id("490004")};
    CHECK(area_lists_compare(a, b));
    CHECK(!area_lists_compare(a, c));
    CHECK(!area_lists_compare({}, a));
    // The overlap test is `isis_id_compare(x, y, ISISC_DEFAULT_ID_LEN)`, i.e. a comparison over
    // the SHORTER of the two renderings, so an area id that is a prefix of another IS a match,
    // in both directions.
    CHECK(area_lists_compare({id("49")}, {id("490001")}));
    CHECK(area_lists_compare({id("490001")}, {id("49")}));
    // A genuinely different area of a different length still does not match.
    CHECK(!area_lists_compare({id("49")}, {id("4A0001")}));
    CHECK(!area_lists_compare({id("490001")}, {id("4A")}));
    // Equal lengths keep comparing byte for byte.
    CHECK(!area_lists_compare({id("490001")}, {id("490002")}));
}

TEST_CASE("NET parsing follows the model's rules exactly (spec 3.2)") {
    SECTION("the common form") {
        const auto r = net_parse("49.0001.1111.1111.1111.00", 6);
        REQUIRE(r.has_value());
        CHECK(r->area.hex() == "490001");
        CHECK(r->system.hex() == "111111111111");
    }
    SECTION("dots are purely cosmetic and any other non-hex character is an error") {
        const auto ok = net_parse("49000111111111111100", 6);
        REQUIRE(ok.has_value());
        CHECK(ok->area.hex() == "490001");
        CHECK(ok->system.hex() == "111111111111");
        CHECK(!net_parse("49.0001.1111.1111.1111.0 0", 6).has_value());
    }
    SECTION("the N-selector must be exactly 00") {
        CHECK(!net_parse("49.0001.1111.1111.1111.01", 6).has_value());
    }
    SECTION("the area is everything in front of the system id, with no NSAP structure required") {
        const auto r = net_parse("47.0023.0000.0001.1111.1111.1111.00", 6);
        REQUIRE(r.has_value());
        CHECK(r->area.hex() == "47002300000001");
        CHECK(r->area.len() == 7);
        CHECK(r->system.hex() == "111111111111");
    }
    SECTION("a one-byte area is the shortest legal form") {
        const auto r = net_parse("49.1111.1111.1111.00", 6);
        REQUIRE(r.has_value());
        CHECK(r->area.hex() == "49");
        CHECK(r->system.hex() == "111111111111");
    }
    SECTION("errors") {
        CHECK(net_parse("", 6).error() == NetError::BadNet);
        CHECK(net_parse("1111.1111.1111.00", 6).error() == NetError::BadNet);  // no area left
        CHECK(net_parse("49.0001.1111.1111.1111.00", 0).error() == NetError::InvalidSysIdLen);
        CHECK(net_parse("49.0001.1111.1111.1111.00", 17).error() == NetError::InvalidSysIdLen);
        CHECK(net_parse("49.0001.zz11.1111.1111.00", 6).error() == NetError::BadNet);
    }
    SECTION("an odd-length area part is left-padded with a zero, not rejected") {
        // `isis_id_set` prepends a '0' to an odd-length id string and the NET parser applies no
        // parity check of its own, so this is a NET the model runs IS-IS on (spec 3.2).
        const auto r = net_parse("4.0001.0000.0000.0001.00", 6);
        REQUIRE(r.has_value());
        CHECK(r->area.hex() == "040001");
        CHECK(r->area.len() == 3);
        CHECK(r->system.hex() == "000000000001");
        // Three hex digits of area pad the same way. (A single digit is still rejected, by the
        // minimum-length rule `net_len >= sys_id_str_len + 4`, not by any parity test.)
        const auto three = net_parse("400.1111.1111.1111.00", 6);
        REQUIRE(three.has_value());
        CHECK(three->area.hex() == "0400");
        CHECK(!net_parse("4.1111.1111.1111.00", 6).has_value());
        // The padding does not change an even-length area.
        const auto even = net_parse("49.0001.1111.1111.1111.00", 6);
        REQUIRE(even.has_value());
        CHECK(even->area.hex() == "490001");
    }
    SECTION("a non-default system id length") {
        const auto r = net_parse("49.0001.1111.2222.00", 4);
        REQUIRE(r.has_value());
        CHECK(r->system.hex() == "11112222");
        CHECK(r->area.hex() == "490001");
    }
}

TEST_CASE("the ordering operators are a strict weak ordering, even with an empty id (spec 3.1)") {
    const Id a = id("111111111111");
    const Id longer = id("11111111111100");
    const Id empty{};
    // The comparison FUNCTIONS keep the model's sentinel: 255 whenever either id is nil, which
    // every caller reads as "not equal" (correction 24.4).
    CHECK(Id::compare(a, longer, kDefaultIdLen) == 0);
    CHECK(Id::compare(empty, a, kDefaultIdLen) == Id::kIncomparable);
    CHECK(Id::compare(a, empty, 6) == Id::kIncomparable);
    CHECK(Id::compare_with_length(empty, a) == Id::kIncomparable);
    CHECK(Id::compare_with_length(empty, empty) == Id::kIncomparable);
    // The OPERATORS must not inherit that sentinel: 255 is neither `< 0` nor `== 0`, so an
    // empty id used to be incomparable-but-not-equivalent to every other one, and a sorted
    // container silently swallowed it.
    CHECK(empty == Id{});
    CHECK_FALSE(empty == a);
    CHECK(empty < a);
    CHECK_FALSE(a < empty);
    CHECK_FALSE(empty < empty);
    // A prefix is a DIFFERENT id for the operators, which compare the length first.
    CHECK_FALSE(a == longer);
    CHECK(a < longer);
    CHECK_FALSE(longer < a);
    // Three distinct ids are three distinct keys.
    std::set<Id> s{a, longer, empty};
    CHECK(s.size() == 3);
    // Irreflexivity, asymmetry and transitivity over the whole set.
    const std::vector<Id> all{empty, a, longer, id("11"), id("1111")};
    for (const Id& x : all) {
        CHECK_FALSE(x < x);
        for (const Id& y : all) {
            CHECK((x < y) + (y < x) + (x == y) == 1);
            for (const Id& z : all) {
                if (x < y && y < z) CHECK(x < z);
            }
        }
    }
}
