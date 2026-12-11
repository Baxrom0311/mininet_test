// AAL5: the padding arithmetic against hand-computed numbers, segmentation, the length check and
// reassembly behaviour when a cell is lost.
#include <catch2/catch_test_macros.hpp>

#include "atmfix.hpp"

using namespace netlab;
using namespace netlab::atm;
using netlab::atm::test::Fixture;

TEST_CASE("the padding arithmetic, computed by hand") {
    // sdu -> sdu+8 -> rounded up to a multiple of 48 -> cells, pad
    struct Case {
        std::uint32_t sdu, pdu, pad, cells;
    };
    // The awkward lengths the module document names, worked out on paper:
    //   0  ->   8 ->  48 (pad 40), 1 cell
    //   1  ->   9 ->  48 (pad 39), 1 cell
    //  40  ->  48 ->  48 (pad  0), 1 cell   <- the only SDU that needs no padding in one cell
    //  47  ->  55 ->  96 (pad 41), 2 cells
    //  48  ->  56 ->  96 (pad 40), 2 cells
    //  49  ->  57 ->  96 (pad 39), 2 cells
    //  96  -> 104 -> 144 (pad 40), 3 cells
    const Case cases[] = {
        {0, 48, 40, 1},   {1, 48, 39, 1},   {39, 48, 1, 1},    {40, 48, 0, 1},   {41, 96, 47, 2},
        {47, 96, 41, 2},  {48, 96, 40, 2},  {49, 96, 39, 2},   {88, 96, 0, 2},   {89, 144, 47, 3},
        {96, 144, 40, 3}, {136, 144, 0, 3}, {1500, 1536, 28, 32},
    };
    for (const Case& c : cases) {
        const Aal5Sizing z = aal5_sizing(c.sdu);
        CHECK(z.sdu_octets == c.sdu);
        CHECK(z.pdu_octets == c.pdu);
        CHECK(z.pad_octets == c.pad);
        CHECK(z.cells == c.cells);
        // The invariants the arithmetic must satisfy whatever the length.
        CHECK(z.pdu_octets % 48 == 0);
        CHECK(z.pad_octets < 48);
        CHECK(z.sdu_octets + 8 + z.pad_octets == z.pdu_octets);
    }
}

TEST_CASE("the padding arithmetic holds for every length up to three cells") {
    for (std::uint32_t n = 0; n <= 200; ++n) {
        const Aal5Sizing z = aal5_sizing(n);
        CHECK(z.pdu_octets >= n + 8);
        CHECK(z.pdu_octets - (n + 8) < 48);
        CHECK(z.pdu_octets % 48 == 0);
        CHECK(z.cells * 48 == z.pdu_octets);
        // The length check must accept the right cell count and reject every other one.
        CHECK(aal5_length_consistent(n, z.cells));
        if (z.cells > 1) CHECK_FALSE(aal5_length_consistent(n, z.cells - 1));
        CHECK_FALSE(aal5_length_consistent(n, z.cells + 1));
    }
}

TEST_CASE("the PDU's charged size is the padded total and the length field is the SDU") {
    Fixture f;
    for (std::uint32_t n : {0u, 1u, 40u, 47u, 48u, 49u, 96u, 1500u}) {
        Aal5Sizing z;
        packet::Packet pdu = aal5_build_pdu(f.ids, f.now, f.pdu_fmt(), f.sdu(n), {}, &z);
        REQUIRE(pdu.valid());
        CHECK(pdu.size_bits() == std::uint64_t{z.pdu_octets} * 8);
        CHECK(pdu.get_uint(aal5_fd::length).value() == n);
        CHECK(pdu.get_uint(aal5_fd::uu).value() == 0);
        CHECK(pdu.get_uint(aal5_fd::cpi).value() == 0);
    }
}

TEST_CASE("an SDU larger than the 16-bit length field is refused") {
    Fixture f;
    CHECK(aal5_build_pdu(f.ids, f.now, f.pdu_fmt(), f.sdu(65535), {}).valid());
    // 65536 octets cannot be described by the Length field.
    packet::Packet too_big = packet::Packet::abstract(f.ids, f.now, std::uint64_t{65536} * 8);
    CHECK_FALSE(aal5_build_pdu(f.ids, f.now, f.pdu_fmt(), too_big, {}).valid());
}

TEST_CASE("segmentation produces the right number of cells and marks only the last one") {
    Fixture f;
    for (std::uint32_t n : {0u, 1u, 40u, 47u, 48u, 49u, 96u}) {
        const Aal5Sizing z = aal5_sizing(n);
        packet::Packet pdu = aal5_build_pdu(f.ids, f.now, f.pdu_fmt(), f.sdu(n), {});
        auto cells = aal5_segment(f.ids, f.now, f.cell_fmt(), pdu, 4, 100);
        REQUIRE(cells.size() == z.cells);
        std::uint64_t bits = 0;
        for (std::size_t i = 0; i < cells.size(); ++i) {
            auto h = read_cell(cells[i]);
            REQUIRE(h.has_value());
            CHECK(h->vpi == 4);
            CHECK(h->vci == 100);
            CHECK(pt_is_last(h->pt) == (i + 1 == cells.size()));
            bits += cells[i].size_bits();
        }
        // The line carries 53 octets per cell, header included.
        CHECK(bits == z.cells * kCellBits);
    }
}

TEST_CASE("reassembly delivers the SDU and reports the cell count") {
    Fixture f;
    Aal5Reassembler r;
    for (std::uint32_t n : {0u, 1u, 40u, 47u, 48u, 49u, 96u, 1500u}) {
        const Aal5Sizing z = aal5_sizing(n);
        packet::Packet pdu = aal5_build_pdu(f.ids, f.now, f.pdu_fmt(), f.sdu(n), {});
        auto cells = aal5_segment(f.ids, f.now, f.cell_fmt(), pdu, 4, 100);
        ReassemblyResult last;
        for (std::size_t i = 0; i < cells.size(); ++i) {
            last = r.accept(cells[i], f.now);
            if (i + 1 < cells.size()) CHECK(last.outcome == ReassemblyOutcome::Pending);
        }
        REQUIRE(last.outcome == ReassemblyOutcome::Delivered);
        CHECK(last.cells == z.cells);
        CHECK(last.length == n);
        REQUIRE(last.sdu.has_value());
        CHECK(last.sdu->size_bits() == std::uint64_t{n} * 8);
    }
    CHECK(r.delivered() == 8);
    CHECK(r.length_errors() == 0);
}

TEST_CASE("losing one cell of a PDU drops the whole PDU") {
    Fixture f;
    // A three-cell PDU: 96 octets of SDU.
    packet::Packet pdu = aal5_build_pdu(f.ids, f.now, f.pdu_fmt(), f.sdu(96), {});
    auto cells = aal5_segment(f.ids, f.now, f.cell_fmt(), pdu, 4, 100);
    REQUIRE(cells.size() == 3);

    SECTION("a middle cell is lost") {
        Aal5Reassembler r;
        CHECK(r.accept(cells[0], f.now).outcome == ReassemblyOutcome::Pending);
        // cells[1] never arrives.
        auto res = r.accept(cells[2], f.now);
        CHECK(res.outcome == ReassemblyOutcome::LengthError);
        CHECK_FALSE(res.sdu.has_value());
        CHECK(r.delivered() == 0);
        CHECK(r.length_errors() == 1);
        CHECK(r.cells_discarded() == 2);
    }

    SECTION("the first cell is lost") {
        Aal5Reassembler r;
        CHECK(r.accept(cells[1], f.now).outcome == ReassemblyOutcome::Pending);
        CHECK(r.accept(cells[2], f.now).outcome == ReassemblyOutcome::LengthError);
    }

    SECTION("the last cell is lost, so the next PDU goes with it") {
        Aal5Reassembler r;
        CHECK(r.accept(cells[0], f.now).outcome == ReassemblyOutcome::Pending);
        CHECK(r.accept(cells[1], f.now).outcome == ReassemblyOutcome::Pending);
        // cells[2], which carries the AUU bit, is lost. The next PDU's cells join the open run.
        packet::Packet pdu2 = aal5_build_pdu(f.ids, f.now, f.pdu_fmt(), f.sdu(96), {});
        auto cells2 = aal5_segment(f.ids, f.now, f.cell_fmt(), pdu2, 4, 100);
        CHECK(r.accept(cells2[0], f.now).outcome == ReassemblyOutcome::Pending);
        CHECK(r.accept(cells2[1], f.now).outcome == ReassemblyOutcome::Pending);
        auto res = r.accept(cells2[2], f.now);
        // Five cells for a PDU that needs three: the second PDU is lost too, which is what real
        // AAL5 does and what makes a single cell loss cost two frames.
        CHECK(res.outcome == ReassemblyOutcome::LengthError);
        CHECK(res.cells == 5);
        CHECK(r.delivered() == 0);
    }

    SECTION("losing the only cell of a one-cell PDU costs nothing else") {
        Aal5Reassembler r;
        packet::Packet small = aal5_build_pdu(f.ids, f.now, f.pdu_fmt(), f.sdu(10), {});
        auto one = aal5_segment(f.ids, f.now, f.cell_fmt(), small, 4, 100);
        REQUIRE(one.size() == 1);
        // `one[0]` is lost. The next PDU reassembles normally.
        for (std::size_t i = 0; i < cells.size(); ++i) {
            auto res = r.accept(cells[i], f.now);
            if (i + 1 == cells.size()) CHECK(res.outcome == ReassemblyOutcome::Delivered);
        }
        CHECK(r.delivered() == 1);
    }
}

TEST_CASE("the reassembly timer discards a partial PDU that stops growing") {
    Fixture f;
    Aal5Reassembler r(SimTime::from_seconds(600.0));
    CHECK(r.timeout().seconds() == 600.0);

    packet::Packet pdu = aal5_build_pdu(f.ids, f.now, f.pdu_fmt(), f.sdu(96), {});
    auto cells = aal5_segment(f.ids, f.now, f.cell_fmt(), pdu, 4, 100);
    CHECK(r.accept(cells[0], SimTime::from_seconds(1.0)).outcome == ReassemblyOutcome::Pending);
    CHECK(r.partial_cells() == 1);
    // Just inside the timeout: the run survives.
    CHECK(r.accept(cells[1], SimTime::from_seconds(600.5)).outcome == ReassemblyOutcome::Pending);
    CHECK(r.timeouts() == 0);
    CHECK(r.partial_cells() == 2);
    // More than 600 s of silence: the partial run is gone before the new cell is taken in, so
    // the new cell starts a fresh run of one.
    CHECK(r.accept(cells[2], SimTime::from_seconds(1300.0)).outcome == ReassemblyOutcome::LengthError);
    CHECK(r.timeouts() == 1);
}

TEST_CASE("an OAM or RM cell is not fed into reassembly") {
    Fixture f;
    Aal5Reassembler r;
    CellHeader h;
    h.vpi = 4;
    h.vci = 100;
    h.pt = kPtOamEndToEnd;
    packet::Packet oam = make_cell(f.ids, f.now, f.cell_fmt(), h, {});
    CHECK(r.accept(oam, f.now).outcome == ReassemblyOutcome::NotUserCell);
    CHECK(r.partial_cells() == 0);
}

TEST_CASE("a real CRC-32 is carried and checked when the SDU has octets") {
    Fixture f;
    auto bf = test::byte_payload_format(f.reg, "atm_test_payload_16", 16);
    REQUIRE(bf != nullptr);
    packet::Packet sdu = packet::Packet::create(f.ids, f.now, bf);
    packet::Bytes data(16, std::byte{0xA5});
    REQUIRE(sdu.set_bytes("data", data).has_value());
    CHECK(sdu.size_bits() == 128);

    packet::Packet pdu = aal5_build_pdu(f.ids, f.now, f.pdu_fmt(), sdu, {});
    REQUIRE(pdu.valid());
    CHECK(pdu.get_uint(aal5_fd::length).value() == 16);
    // A CRC really was computed: it is not the "no octets" zero.
    CHECK(pdu.get_uint(aal5_fd::crc).value() != 0);
    auto ok = aal5_crc_ok(pdu);
    REQUIRE(ok.has_value());
    CHECK(*ok);

    SECTION("corrupting one octet of the payload fails the check and drops the PDU") {
        packet::Packet bad = pdu;
        auto inner = bad.get_packet(aal5_fd::payload);
        REQUIRE(inner.has_value());
        data[7] = std::byte{0x5A};
        REQUIRE(inner->set_bytes("data", data).has_value());
        REQUIRE(bad.set_packet(aal5_fd::payload, *inner).has_value());
        auto bad_ok = aal5_crc_ok(bad);
        REQUIRE(bad_ok.has_value());
        CHECK_FALSE(*bad_ok);

        Aal5Reassembler r;
        auto cells = aal5_segment(f.ids, f.now, f.cell_fmt(), bad, 4, 100);
        REQUIRE(cells.size() == 1);
        auto res = r.accept(cells[0], f.now);
        CHECK(res.outcome == ReassemblyOutcome::CrcError);
        CHECK(r.crc_errors() == 1);
    }
}

TEST_CASE("an abstract SDU carries no CRC, exactly as in the reference") {
    Fixture f;
    packet::Packet pdu = aal5_build_pdu(f.ids, f.now, f.pdu_fmt(), f.sdu(100), {});
    REQUIRE(pdu.valid());
    CHECK(pdu.get_uint(aal5_fd::crc).value() == 0);
    // No CRC was computed, so the receiver does not pretend to check one.
    CHECK_FALSE(aal5_crc_ok(pdu).has_value());
}

TEST_CASE("CPCS-UU and CPI are carried end to end") {
    Fixture f;
    Aal5SendOptions opt;
    opt.cpcs_uu = 0xAB;
    opt.cpi = 0x07;
    packet::Packet pdu = aal5_build_pdu(f.ids, f.now, f.pdu_fmt(), f.sdu(60), opt);
    REQUIRE(pdu.valid());
    CHECK(pdu.get_uint(aal5_fd::uu).value() == 0xAB);
    CHECK(pdu.get_uint(aal5_fd::cpi).value() == 0x07);
    // 60 + 8 = 68 -> 96 octets, two cells.
    CHECK(pdu.size_bits() == 96 * 8);
}
