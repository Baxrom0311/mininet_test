#include "netlab/atm/aal5.hpp"

#include <array>
#include <span>

#include "netlab/atm/crc32.hpp"

namespace netlab::atm {

Aal5Sizing aal5_sizing(std::uint32_t sdu_octets) {
    Aal5Sizing s;
    s.sdu_octets = sdu_octets;
    const std::uint32_t data = sdu_octets + kAal5TrailerOctets;
    s.pdu_octets = (data % kCellPayloadOctets == 0) ? data : ((data / kCellPayloadOctets) + 1) * kCellPayloadOctets;
    s.pad_octets = s.pdu_octets - data;
    s.cells = s.pdu_octets / kCellPayloadOctets;
    return s;
}

bool aal5_length_consistent(std::uint32_t length_octets, std::uint32_t cells) {
    if (cells == 0) return false;
    const std::uint64_t run = std::uint64_t{cells} * kCellPayloadOctets;
    const std::uint64_t low = std::uint64_t{length_octets} + kAal5TrailerOctets;
    return run >= low && run < low + kCellPayloadOctets;
}

namespace {

// The octets a sender runs the CRC over: the SDU, the PAD (zeros) and the first four trailer
// octets (CPCS-UU, CPI, Length high, Length low). Returns false when the SDU has no octets.
bool crc_image(const packet::Packet& sdu, const Aal5Sizing& z, std::uint32_t uu, std::uint32_t cpi,
               std::uint32_t& out) {
    auto bytes = sdu.to_bytes();
    if (!bytes) return false;
    if (bytes->size() != z.sdu_octets) return false;
    std::uint32_t crc = crc32_update(kCrc32Init, std::span<const std::byte>(*bytes));
    const std::byte zero{0};
    for (std::uint32_t i = 0; i < z.pad_octets; ++i) crc = crc32_update(crc, std::span<const std::byte>(&zero, 1));
    const std::array<std::byte, 4> tail{
        static_cast<std::byte>(uu & 0xFFu), static_cast<std::byte>(cpi & 0xFFu),
        static_cast<std::byte>((z.sdu_octets >> 8) & 0xFFu), static_cast<std::byte>(z.sdu_octets & 0xFFu)};
    crc = crc32_update(crc, std::span<const std::byte>(tail));
    out = crc32_final(crc);
    return true;
}

bool is_pdu(const packet::Packet& pk) {
    return pk.valid() && pk.format() != nullptr && pk.format()->name() == fmt_name::aal5_cpcs_pdu;
}

}  // namespace

packet::Packet aal5_build_pdu(packet::PacketIdGenerator& ids, SimTime now,
                              const std::shared_ptr<const packet::Format>& pdu_fmt, packet::Packet sdu,
                              const Aal5SendOptions& opt, Aal5Sizing* sizing_out) {
    if (!sdu.valid() || pdu_fmt == nullptr) return {};
    const std::uint64_t sdu_bits = sdu.size_bits();
    if (sdu_bits % 8 != 0) return {};
    const std::uint64_t sdu_octets = sdu_bits / 8;
    if (sdu_octets > kAal5MaxSduOctets) return {};

    const Aal5Sizing z = aal5_sizing(static_cast<std::uint32_t>(sdu_octets));
    if (sizing_out != nullptr) *sizing_out = z;

    packet::Packet pdu = packet::Packet::create(ids, now, pdu_fmt);
    (void)pdu.set_uint(aal5_fd::uu, opt.cpcs_uu & 0xFFu);
    (void)pdu.set_uint(aal5_fd::cpi, opt.cpi & 0xFFu);
    (void)pdu.set_uint(aal5_fd::length, z.sdu_octets);
    std::uint32_t crc = 0;
    if (crc_image(sdu, z, opt.cpcs_uu & 0xFFu, opt.cpi & 0xFFu, crc)) (void)pdu.set_uint(aal5_fd::crc, crc);
    (void)pdu.set_packet(aal5_fd::payload, sdu);
    // The charged size is the padded total, exactly as the reference sets it.
    pdu.set_abstract_size(std::uint64_t{z.pdu_octets} * 8);
    return pdu;
}

std::vector<packet::Packet> aal5_segment(packet::PacketIdGenerator& ids, SimTime now,
                                         const std::shared_ptr<const packet::Format>& cell_fmt,
                                         const packet::Packet& pdu, std::uint32_t vpi, std::uint32_t vci,
                                         Clp clp) {
    std::vector<packet::Packet> cells;
    if (!is_pdu(pdu) || cell_fmt == nullptr) return cells;
    const std::uint64_t bits = pdu.size_bits();
    if (bits == 0 || bits % kCellPayloadBits != 0) return cells;
    const std::uint32_t n = static_cast<std::uint32_t>(bits / kCellPayloadBits);
    cells.reserve(n);
    for (std::uint32_t i = 0; i < n; ++i) {
        CellHeader h;
        h.vpi = vpi;
        h.vci = vci;
        h.clp = clp;
        // AAL5 marks the end of the PDU with the AUU bit of the payload type and nothing else.
        h.pt = (i + 1 == n) ? kPtUserDataLast : kPtUserData;
        cells.push_back(make_cell(ids, now, cell_fmt, h, pdu));
    }
    return cells;
}

std::optional<bool> aal5_crc_ok(const packet::Packet& pdu) {
    if (!is_pdu(pdu)) return std::nullopt;
    auto len = pdu.get_uint(aal5_fd::length);
    auto uu = pdu.get_uint(aal5_fd::uu);
    auto cpi = pdu.get_uint(aal5_fd::cpi);
    auto stored = pdu.get_uint(aal5_fd::crc);
    auto sdu = pdu.get_packet(aal5_fd::payload);
    if (!len || !uu || !cpi || !stored || !sdu || !sdu->valid()) return std::nullopt;
    const Aal5Sizing z = aal5_sizing(static_cast<std::uint32_t>(*len));
    std::uint32_t want = 0;
    if (!crc_image(*sdu, z, static_cast<std::uint32_t>(*uu), static_cast<std::uint32_t>(*cpi), want)) {
        return std::nullopt;  // no octets: no CRC was computed on the way out either
    }
    return want == static_cast<std::uint32_t>(*stored);
}

void Aal5Reassembler::reset() {
    cells_ = 0;
    pdu_.reset();
}

bool Aal5Reassembler::flush() {
    if (cells_ == 0) return false;
    cells_discarded_ += cells_;
    reset();
    return true;
}

ReassemblyResult Aal5Reassembler::accept(const packet::Packet& cell, SimTime now) {
    ReassemblyResult r;
    auto h = read_cell(cell);
    if (!h || !pt_is_user(h->pt)) {
        r.outcome = ReassemblyOutcome::NotUserCell;
        return r;
    }

    // Idle timer: a run that has not grown for longer than the timeout is gone before this cell
    // joins it.
    if (cells_ != 0 && timeout_ != SimTime::max() && now - last_ > timeout_) {
        cells_discarded_ += cells_;
        ++timeouts_;
        reset();
    }

    ++cells_;
    last_ = now;
    if (auto p = cell.get_packet(cell_fd::payload); p && p->valid()) pdu_ = std::move(*p);

    // A run can never legitimately be longer than the largest PDU AAL5 can carry. Cut it loose
    // rather than counting for ever when the closing cell has been lost.
    const std::uint32_t max_cells = aal5_sizing(kAal5MaxSduOctets).cells;
    if (cells_ > max_cells) {
        r.outcome = ReassemblyOutcome::OversizedDrop;
        r.cells = cells_;
        ++oversized_;
        cells_discarded_ += cells_;
        reset();
        return r;
    }

    if (!pt_is_last(h->pt)) {
        r.outcome = ReassemblyOutcome::Pending;
        return r;
    }

    // The run is closed. Check it.
    const std::uint32_t run = cells_;
    std::optional<packet::Packet> pdu = std::move(pdu_);
    reset();
    r.cells = run;

    if (!pdu || !is_pdu(*pdu)) {
        r.outcome = ReassemblyOutcome::LengthError;
        ++length_errors_;
        cells_discarded_ += run;
        return r;
    }
    const auto len = pdu->get_uint(aal5_fd::length);
    r.length = len ? static_cast<std::uint32_t>(*len) : 0;
    if (!len || !aal5_length_consistent(r.length, run)) {
        r.outcome = ReassemblyOutcome::LengthError;
        ++length_errors_;
        cells_discarded_ += run;
        return r;
    }
    if (auto ok = aal5_crc_ok(*pdu); ok.has_value() && !*ok) {
        r.outcome = ReassemblyOutcome::CrcError;
        ++crc_errors_;
        cells_discarded_ += run;
        return r;
    }
    auto sdu = pdu->get_packet(aal5_fd::payload);
    if (!sdu || !sdu->valid()) {
        r.outcome = ReassemblyOutcome::LengthError;
        ++length_errors_;
        cells_discarded_ += run;
        return r;
    }
    r.outcome = ReassemblyOutcome::Delivered;
    r.sdu = std::move(*sdu);
    ++delivered_;
    return r;
}

}  // namespace netlab::atm
