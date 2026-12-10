#pragma once
// Constants, enumerations and descriptors of the ATM layer (sim/docs/atm.md sections 2 and 3).
//
// Written from ITU-T I.361 (cell), I.363.5 (AAL5), ATM Forum TM 4.0 (traffic management) and
// from the *behaviour* of the reference library's ATM suite, never from its text or code.
#include <cstdint>
#include <string_view>

#include "netlab/core/time.hpp"

namespace netlab::atm {

// ---- cell geometry ---------------------------------------------------------------------------
// The charged size of a cell is 53 octets and the 5-octet header is part of it, so every
// cell-rate statistic and every link load the module produces counts 424 bits per cell. The
// reference charges exactly the same (atm.md fact F1).
inline constexpr std::uint64_t kCellHeaderBits = 40;   // 5 octets: GFC/VPI/VCI/PT/CLP + HEC
inline constexpr std::uint64_t kCellPayloadBits = 384; // 48 octets
inline constexpr std::uint64_t kCellBits = kCellHeaderBits + kCellPayloadBits;  // 424
inline constexpr std::uint32_t kCellOctets = 53;
inline constexpr std::uint32_t kCellPayloadOctets = 48;

// ---- AAL5 ------------------------------------------------------------------------------------
// CPCS-PDU trailer: CPCS-UU (1) + CPI (1) + Length (2) + CRC-32 (4).
inline constexpr std::uint32_t kAal5TrailerOctets = 8;
inline constexpr std::uint32_t kAal5MaxSduOctets = 65535;  // the 16-bit Length field

// ---- header fields ---------------------------------------------------------------------------
inline constexpr std::uint32_t kVpiBits = 8;    // UNI; NNI has 12, which this module does not model
inline constexpr std::uint32_t kVciBits = 16;
inline constexpr std::uint32_t kMaxVpi = (1u << kVpiBits) - 1;
inline constexpr std::uint32_t kMaxVci = (1u << kVciBits) - 1;

// Reserved VCIs of ITU-T I.361 / ATM Forum UNI. Only the two this module acts on are named.
inline constexpr std::uint32_t kVciUnassigned = 0;
inline constexpr std::uint32_t kVciMetaSignalling = 1;
inline constexpr std::uint32_t kVciSignalling = 5;  // UNI signalling (Q.2931)
inline constexpr std::uint32_t kVciIlmi = 16;
inline constexpr std::uint32_t kFirstUserVci = 32;  // VCI 0..31 are reserved by the standard

// Cell loss priority. CLP=0 is the high-priority (non-taggable) cell; tagging sets CLP=1.
enum class Clp : std::uint8_t { High = 0, Low = 1 };

// Payload type, as it is carried in the 3-bit PT field of a user cell.
//
// For an AAL5 user cell PT = (congestion ? 0b010 : 0b000) | (last_cell ? 1 : 0), where bit 0 is
// the ATM-user-to-ATM-user indication (AUU) that AAL5 overloads as "end of PDU" and bit 1 is
// EFCI. PT = 0b100..0b111 is OAM/RM/management; this module uses 0b110 for an RM cell and
// treats 0b100 and 0b101 as OAM.
//
// The reference does NOT keep the standard 3-bit encoding: it stores a wider integer in the PT
// member of its cell-header structure and marks the first, middle and last cell of a PDU with
// three distinct values rather than with the AUU bit alone (atm.md fact F6). We keep the
// standard encoding, which is observably the same for AAL5 delineation (the last cell is the one
// with bit 0 set) and differs only in that we do not distinguish "start" from "continuation".
inline constexpr std::uint32_t kPtAuuBit = 0x1;   // AAL5: last cell of the CPCS-PDU
inline constexpr std::uint32_t kPtEfciBit = 0x2;  // explicit forward congestion indication
inline constexpr std::uint32_t kPtOamBit = 0x4;   // 0b1xx: not user data

inline constexpr std::uint32_t kPtUserData = 0x0;        // 000: user cell, no congestion, not last
inline constexpr std::uint32_t kPtUserDataLast = 0x1;    // 001: user cell, last of the PDU
inline constexpr std::uint32_t kPtUserCongested = 0x2;   // 010: user cell, EFCI set
inline constexpr std::uint32_t kPtUserCongestedLast = 0x3;
inline constexpr std::uint32_t kPtOamSegment = 0x4;  // 100
inline constexpr std::uint32_t kPtOamEndToEnd = 0x5; // 101
inline constexpr std::uint32_t kPtResourceMgmt = 0x6;  // 110: RM cell (ABR)

inline constexpr bool pt_is_user(std::uint32_t pt) { return (pt & kPtOamBit) == 0; }
inline constexpr bool pt_is_last(std::uint32_t pt) { return pt_is_user(pt) && (pt & kPtAuuBit) != 0; }
inline constexpr bool pt_is_congested(std::uint32_t pt) { return pt_is_user(pt) && (pt & kPtEfciBit) != 0; }
inline constexpr std::uint32_t pt_set_efci(std::uint32_t pt) {
    return pt_is_user(pt) ? (pt | kPtEfciBit) : pt;
}

// ---- service categories ----------------------------------------------------------------------
// The order is the reference's QoS-class order, because its per-class statistic name tables are
// indexed by it and ours must agree (atm.md fact F4): CBR, rt-VBR, nrt-VBR, ABR, UBR.
enum class ServiceCategory : std::uint8_t { Cbr = 0, RtVbr = 1, NrtVbr = 2, Abr = 3, Ubr = 4 };
inline constexpr std::size_t kServiceCategoryCount = 5;

std::string_view to_string(ServiceCategory c);
// Short tag used inside statistic names: "CBR", "RT_VBR", "NRT_VBR", "ABR", "UBR".
std::string_view stat_tag(ServiceCategory c);

// True for the two categories with a delay bound, which the scheduler serves first.
inline constexpr bool is_real_time(ServiceCategory c) {
    return c == ServiceCategory::Cbr || c == ServiceCategory::RtVbr;
}

// ---- traffic descriptor ----------------------------------------------------------------------
// Rates are in cells per second; tolerances in seconds; MBS in cells. A rate of 0 means the
// parameter is not part of the contract (UBR has no PCR to police, nrt-VBR has no CDVT of its
// own, and so on) and the bucket that would use it is skipped.
struct TrafficDescriptor {
    double pcr = 0;      // peak cell rate, CLP=0+1 aggregate
    double pcr0 = 0;     // peak cell rate, CLP=0 only (0 = same as pcr)
    double scr = 0;      // sustainable cell rate, CLP=0+1
    double scr0 = 0;     // sustainable cell rate, CLP=0
    double mcr = 0;      // minimum cell rate (ABR)
    std::uint32_t mbs = 0;   // maximum burst size, cells, CLP=0+1
    std::uint32_t mbs0 = 0;  // maximum burst size, cells, CLP=0
    double cdvt = 0;     // cell delay variation tolerance, seconds

    double effective_pcr0() const { return pcr0 > 0 ? pcr0 : pcr; }
    double effective_scr0() const { return scr0 > 0 ? scr0 : scr; }
    std::uint32_t effective_mbs0() const { return mbs0 > 0 ? mbs0 : mbs; }
};

// ---- a cell as a plain value ------------------------------------------------------------------
// The header the switch reads and rewrites. The three `input_*` members are not part of the
// standard header: they record where the cell arrived, which is what a switch needs after it has
// already overwritten VPI/VCI. The reference keeps exactly the same three (atm.md fact F2), and
// like the reference they add nothing to the charged size.
struct CellHeader {
    std::uint32_t gfc = 0;
    std::uint32_t vpi = 0;
    std::uint32_t vci = 0;
    std::uint32_t pt = kPtUserData;
    Clp clp = Clp::High;
    std::int32_t port = -1;        // output port the switch chose
    std::int32_t input_vpi = -1;
    std::int32_t input_vci = -1;
    std::int32_t input_port = -1;
};

}  // namespace netlab::atm
