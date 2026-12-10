// The Q.922 Annex A address field: the bit packing, and the EA bits that say how long it is.
#include <catch2/catch_test_macros.hpp>

#include "netlab/framerelay/formats.hpp"
#include "netlab/framerelay/pvc.hpp"

using namespace netlab::framerelay;

namespace {

// The two octets, written out by hand from Q.922 Annex A rather than from our own encoder:
//   octet 1 = (DLCI >> 4) << 2 | C/R << 1 | 0
//   octet 2 = (DLCI & 0xF) << 4 | FECN << 3 | BECN << 2 | DE << 1 | 1
std::array<std::uint8_t, 2> by_hand(unsigned dlci, bool cr, bool fecn, bool becn, bool de) {
    const auto hi = static_cast<std::uint8_t>(((dlci >> 4) & 0x3Fu) << 2 | (cr ? 2u : 0u));
    const auto lo = static_cast<std::uint8_t>((dlci & 0xFu) << 4 | (fecn ? 8u : 0u) | (becn ? 4u : 0u) |
                                              (de ? 2u : 0u) | 1u);
    return {hi, lo};
}

}  // namespace

TEST_CASE("the address field is two octets with the DLCI split 6 + 4", "[framerelay][address]") {
    // 16 is the lowest user DLCI: 0b0000010000. High six bits 0b000001, low four 0b0000.
    const auto o = encode_address(AddressField{16, false, false, false, false});
    CHECK(o[0] == 0b0000'0100);  // 000001 | C/R=0 | EA=0
    CHECK(o[1] == 0b0000'0001);  // 0000 | F=0 B=0 D=0 | EA=1
    // A codec that packed the DLCI as one 10-bit run would put 16 entirely in the second octet.
    CHECK(o[0] != 0);
}

TEST_CASE("every DLCI round trips, and matches the by-hand layout", "[framerelay][address]") {
    for (unsigned d = 0; d <= static_cast<unsigned>(kDlciMax); ++d) {
        for (int bits = 0; bits < 16; ++bits) {
            const AddressField a{static_cast<std::uint16_t>(d), (bits & 1) != 0, (bits & 2) != 0, (bits & 4) != 0,
                                 (bits & 8) != 0};
            const auto o = encode_address(a);
            REQUIRE(o == by_hand(d, a.cr, a.fecn, a.becn, a.de));
            const auto back = decode_address(o);
            REQUIRE(back.has_value());
            CHECK(back->dlci == a.dlci);
            CHECK(back->cr == a.cr);
            CHECK(back->fecn == a.fecn);
            CHECK(back->becn == a.becn);
            CHECK(back->de == a.de);
        }
    }
}

TEST_CASE("the EA bits are 0 then 1, and nothing else decodes", "[framerelay][address]") {
    const auto o = encode_address(AddressField{100, true, true, true, true});
    CHECK((o[0] & 1u) == 0u);  // EA of the first octet: another octet follows
    CHECK((o[1] & 1u) == 1u);  // EA of the second: this is the last one

    AddressErrc err{};
    // EA = 1 in the first octet would be a one-octet address field; Annex A defines none.
    CHECK_FALSE(decode_address(std::array<std::uint8_t, 2>{0x05, 0x01}, &err).has_value());
    CHECK(err == AddressErrc::FirstEaSet);
    // EA = 0 in the second octet announces a 3- or 4-octet form. The reference's frame format
    // has no such form (fact F1), so we refuse it rather than silently reading two octets.
    CHECK_FALSE(decode_address(std::array<std::uint8_t, 2>{0x04, 0x00}, &err).has_value());
    CHECK(err == AddressErrc::SecondEaClear);
    // Fewer than two octets.
    CHECK_FALSE(decode_address(nullptr, 0, &err).has_value());
    CHECK(err == AddressErrc::Truncated);
    const std::uint8_t one = 0x04;
    CHECK_FALSE(decode_address(&one, 1, &err).has_value());
    CHECK(err == AddressErrc::Truncated);
}

TEST_CASE("a DLCI wider than ten bits is refused rather than truncated", "[framerelay][address]") {
    AddressErrc err{};
    CHECK_FALSE(encode_address_checked(AddressField{1024, false, false, false, false}, &err).has_value());
    CHECK(err == AddressErrc::DlciTooWide);
    CHECK(encode_address_checked(AddressField{1023, false, false, false, false}).has_value());
}

TEST_CASE("the field widths add up to the address field and the frame overhead", "[framerelay][address]") {
    CHECK(kAddressBits == 16);
    CHECK(kFrameOverheadBits == 72);
    CHECK(kSnapOverheadBits == 112);
    // The user range is Q.922's, not the 16..4096 the reference accepts (deviation FR-D1).
    CHECK(dlci_is_user(16));
    CHECK(dlci_is_user(1007));
    CHECK_FALSE(dlci_is_user(15));
    CHECK_FALSE(dlci_is_user(1008));
    CHECK_FALSE(dlci_is_user(kDlciLmi));
}
