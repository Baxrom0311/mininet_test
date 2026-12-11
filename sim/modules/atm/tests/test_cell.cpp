// The cell format: declared field widths, the charged size and the header round trip.
#include <catch2/catch_test_macros.hpp>

#include "atmfix.hpp"
#include "netlab/atm/crc32.hpp"

using namespace netlab;
using namespace netlab::atm;
using netlab::atm::test::Fixture;

TEST_CASE("the cell header is five octets and the standard field widths") {
    Fixture f;
    auto fmt = f.cell_fmt();
    REQUIRE(fmt != nullptr);

    // 4 + 8 + 16 + 3 + 1 + 8 = 40 bits. The HEC is part of the five octets.
    std::uint64_t header_bits = 0;
    for (const auto& fd : fmt->fields()) {
        if (fd.name == std::string(cell_fd::payload)) continue;
        header_bits += fd.bits;
    }
    CHECK(header_bits == kCellHeaderBits);
    CHECK(kCellHeaderBits == 40);

    auto width = [&](std::string_view n) {
        auto i = fmt->index_of(n);
        REQUIRE(i.has_value());
        return fmt->fields()[*i].bits;
    };
    CHECK(width(cell_fd::gfc) == 4);
    CHECK(width(cell_fd::vpi) == 8);
    CHECK(width(cell_fd::vci) == 16);
    CHECK(width(cell_fd::pt) == 3);
    CHECK(width(cell_fd::clp) == 1);
    CHECK(width(cell_fd::hec) == 8);
    // The four modelling fields carry information without being charged for it.
    CHECK(width(cell_fd::port) == 0);
    CHECK(width(cell_fd::input_vpi) == 0);
    CHECK(width(cell_fd::input_vci) == 0);
    CHECK(width(cell_fd::input_port) == 0);
}

TEST_CASE("a cell is charged 53 octets whatever it carries") {
    Fixture f;
    CellHeader h;
    h.vpi = 3;
    h.vci = 40;
    h.pt = kPtUserDataLast;
    h.clp = Clp::Low;

    SECTION("empty") {
        packet::Packet c = make_cell(f.ids, f.now, f.cell_fmt(), h, {});
        CHECK(c.size_bits() == kCellBits);
        CHECK(c.size_bits() == 424);
    }
    SECTION("carrying a PDU far larger than one cell") {
        packet::Packet pdu = aal5_build_pdu(f.ids, f.now, f.pdu_fmt(), f.sdu(1000), {});
        REQUIRE(pdu.valid());
        CHECK(pdu.size_bits() > kCellBits);
        packet::Packet c = make_cell(f.ids, f.now, f.cell_fmt(), h, pdu);
        CHECK(c.size_bits() == kCellBits);
    }
}

TEST_CASE("the header round trips through the packet") {
    Fixture f;
    CellHeader h;
    h.gfc = 0xF;
    h.vpi = 200;
    h.vci = 60000;
    h.pt = kPtUserCongestedLast;
    h.clp = Clp::Low;
    h.port = 7;
    h.input_vpi = 1;
    h.input_vci = 33;
    h.input_port = 2;

    packet::Packet c = make_cell(f.ids, f.now, f.cell_fmt(), h, {});
    auto back = read_cell(c);
    REQUIRE(back.has_value());
    CHECK(back->gfc == 0xF);
    CHECK(back->vpi == 200);
    CHECK(back->vci == 60000);
    CHECK(back->pt == kPtUserCongestedLast);
    CHECK(back->clp == Clp::Low);
    CHECK(back->port == 7);
    CHECK(back->input_vpi == 1);
    CHECK(back->input_vci == 33);
    CHECK(back->input_port == 2);
}

TEST_CASE("payload type predicates follow the standard encoding") {
    CHECK(pt_is_user(kPtUserData));
    CHECK(pt_is_user(kPtUserDataLast));
    CHECK(pt_is_user(kPtUserCongested));
    CHECK_FALSE(pt_is_user(kPtOamSegment));
    CHECK_FALSE(pt_is_user(kPtResourceMgmt));

    CHECK_FALSE(pt_is_last(kPtUserData));
    CHECK(pt_is_last(kPtUserDataLast));
    CHECK(pt_is_last(kPtUserCongestedLast));
    // An OAM cell has bit 0 set in 0b101 but is not an AAL5 end of packet.
    CHECK_FALSE(pt_is_last(kPtOamEndToEnd));

    CHECK_FALSE(pt_is_congested(kPtUserData));
    CHECK(pt_is_congested(kPtUserCongested));
    CHECK(pt_set_efci(kPtUserData) == kPtUserCongested);
    CHECK(pt_set_efci(kPtUserDataLast) == kPtUserCongestedLast);
    // EFCI marking never touches a management cell.
    CHECK(pt_set_efci(kPtOamSegment) == kPtOamSegment);
}

TEST_CASE("the AAL5 CRC-32 matches the published check value") {
    // CRC-32 of the nine octets "123456789" is 0xCBF43926 for the polynomial AAL5 uses.
    const char* s = "123456789";
    std::array<std::byte, 9> b{};
    for (std::size_t i = 0; i < 9; ++i) b[i] = static_cast<std::byte>(s[i]);
    CHECK(crc32(std::span<const std::byte>(b)) == 0xCBF43926u);

    // Empty input: the initial remainder complemented.
    CHECK(crc32(std::span<const std::byte>{}) == 0u);

    // One octet changing changes the CRC.
    b[4] = static_cast<std::byte>('X');
    CHECK(crc32(std::span<const std::byte>(b)) != 0xCBF43926u);
}

TEST_CASE("service category order matches the reference's statistic name tables") {
    CHECK(static_cast<int>(ServiceCategory::Cbr) == 0);
    CHECK(static_cast<int>(ServiceCategory::RtVbr) == 1);
    CHECK(static_cast<int>(ServiceCategory::NrtVbr) == 2);
    CHECK(static_cast<int>(ServiceCategory::Abr) == 3);
    CHECK(static_cast<int>(ServiceCategory::Ubr) == 4);
    CHECK(stat_tag(ServiceCategory::Cbr) == "CBR");
    CHECK(stat_tag(ServiceCategory::RtVbr) == "RT_VBR");
    CHECK(stat_tag(ServiceCategory::NrtVbr) == "NRT_VBR");
    CHECK(stat_tag(ServiceCategory::Abr) == "ABR");
    CHECK(stat_tag(ServiceCategory::Ubr) == "UBR");
}
