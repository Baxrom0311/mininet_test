#pragma once
// Numbers of the Frame Relay layer. Every value here was either read off the reference
// installation read-only (its frame format, its switch attribute records, its access-model
// source) or taken from ITU-T Q.922 Annex A / ANSI T1.606a / RFC 2427. sim/docs/framerelay.md
// section 3 says which, per value, and what was measured where.
#include <cstdint>

namespace netlab::framerelay {

// ---- the frame ---------------------------------------------------------------------------------
// Q.922 Annex A, 2-octet address form. The reference's frame format declares exactly these
// widths and nothing wider: it has no 3-octet and no 4-octet address form (fact F1).
inline constexpr unsigned kFlagBits = 8;     // opening and closing flag, 0x7E each
inline constexpr unsigned kDlciBits = 10;    // 2-octet address form
inline constexpr unsigned kCrBits = 1;       // command/response
inline constexpr unsigned kEaBits = 2;       // the two EA bits, one per address octet
inline constexpr unsigned kFecnBits = 1;
inline constexpr unsigned kBecnBits = 1;
inline constexpr unsigned kDeBits = 1;
inline constexpr unsigned kControlBits = 8;  // Q.922 UI control field
inline constexpr unsigned kPadBits = 8;      // RFC 2427 pad octet
inline constexpr unsigned kNlpidBits = 8;
inline constexpr unsigned kFcsBits = 16;     // 2-octet FCS (the FCS of ISO 3309)

// The address field proper: DLCI + C/R + EA + FECN + BECN + DE = 16 bits = 2 octets.
inline constexpr unsigned kAddressBits = kDlciBits + kCrBits + kEaBits + kFecnBits + kBecnBits + kDeBits;
static_assert(kAddressBits == 16);

// What a frame is charged for besides its payload, with NLPID encapsulation: both flags, the
// address field, the control field, the pad octet, the NLPID and the FCS. 72 bits = 9 octets.
inline constexpr std::uint64_t kFrameOverheadBits =
    2 * kFlagBits + kAddressBits + kControlBits + kPadBits + kNlpidBits + kFcsBits;
static_assert(kFrameOverheadBits == 72);

// SNAP encapsulation (RFC 2427 section 7.2): NLPID 0x80 followed by an OUI and a PID.
inline constexpr unsigned kSnapOuiBits = 24;
inline constexpr unsigned kSnapPidBits = 16;
inline constexpr std::uint64_t kSnapOverheadBits = kFrameOverheadBits + kSnapOuiBits + kSnapPidBits;
static_assert(kSnapOverheadBits == 112);

// Flag, control and pad values.
inline constexpr std::uint8_t kFlag = 0x7E;
inline constexpr std::uint8_t kControlUi = 0x03;  // unnumbered information, P/F = 0
inline constexpr std::uint8_t kPad = 0x00;

// NLPID values (RFC 2427 section 7, ISO/IEC TR 9577).
inline constexpr std::uint8_t kNlpidPad = 0x00;
inline constexpr std::uint8_t kNlpidQ933 = 0x08;
inline constexpr std::uint8_t kNlpidSnap = 0x80;
inline constexpr std::uint8_t kNlpidClnp = 0x81;
inline constexpr std::uint8_t kNlpidEsIs = 0x82;
inline constexpr std::uint8_t kNlpidIsIs = 0x83;
inline constexpr std::uint8_t kNlpidIpv6 = 0x8E;
inline constexpr std::uint8_t kNlpidIpv4 = 0xCC;

// SNAP: the IEEE "Ethernet" OUI and the EtherType PIDs used over it.
inline constexpr std::uint32_t kSnapOuiEther = 0x000000;
inline constexpr std::uint16_t kSnapPidIpv4 = 0x0800;
inline constexpr std::uint16_t kSnapPidArp = 0x0806;

// ---- DLCI --------------------------------------------------------------------------------------
// Q.922 Annex A reserves 0 (in-channel signalling), 1..15 and 1008..1022, and uses 1023 for
// local in-channel layer-2 management; 16..1007 is the user range. The reference accepts
// 16..4096 at configuration time because its field widths charge size but do not bound a value;
// ours enforces the declared 10-bit width, so 1008 and above are refused. Deviation FR-D1.
inline constexpr std::int32_t kDlciAutoAssign = -1;
inline constexpr std::int32_t kDlciUserMin = 16;
inline constexpr std::int32_t kDlciUserMax = 1007;
inline constexpr std::int32_t kDlciLmi = 1023;
inline constexpr std::int32_t kDlciMax = 1023;  // what 10 bits hold

// ---- the access device's frame-size limits -----------------------------------------------------
// `Maximum Frame Size`, octets, frame overhead included. 4032 is the reference's own default
// for the attribute; it ends the simulation for anything below 262 octets (the smallest maximum
// frame the network is required to carry) and warns above 4096 that a 16-bit FCS is weak there.
// This module refuses an oversize payload rather than segmenting it (deviation FR-D4).
inline constexpr std::int64_t kDefaultMaxFrameOctets = 4032;
inline constexpr std::int64_t kMinMaxFrameOctets = 262;
// How many PVC indices carry per-PVC statistics. The reference compiles in 1024.
inline constexpr std::int64_t kDefaultPvcStatisticLimit = 1024;

// ---- the switch's congestion thresholds --------------------------------------------------------
// Fractions of one output subqueue's buffer capacity. The six values and the capacity are the
// reference switch's own attribute defaults, read out of its attribute records (fact F6).
inline constexpr std::uint64_t kDefaultBufferCapacityBits = 1'024'000;
inline constexpr double kDefaultEnableCongestion = 0.7;
inline constexpr double kDefaultStartDiscardingDe = 0.8;
inline constexpr double kDefaultStartDiscardingAll = 0.9;
inline constexpr double kDefaultStopDiscardingAll = 0.7;
inline constexpr double kDefaultStopDiscardingDe = 0.6;
inline constexpr double kDefaultDisableCongestion = 0.5;

// ---- line rates of the shipped link types ------------------------------------------------------
// Confirmed on the reference installation in the VM (fact F8).
inline constexpr double kRateDs0 = 64'000.0;
inline constexpr double kRateT1 = 1'544'000.0;
inline constexpr double kRateE1 = 2'048'000.0;
inline constexpr double kRateE3 = 34'368'000.0;
inline constexpr double kRateT3 = 44'736'000.0;

// ---- interrupt codes ---------------------------------------------------------------------------
// Ours; nothing depends on them matching the reference's. Each base owns a block, and the block
// sizes bound how many PVCs and ports one module may have - a bound the models check and report
// rather than wrap around silently.
inline constexpr int kCodeMeasurementInterval = 99;  // the Tc timer of PVC k: base + k
inline constexpr int kMaxPvcsPerModule = 1024;
inline constexpr int kCodeServiceComplete = 2000;  // port p finished serialising: base + p
inline constexpr int kMaxPortsPerModule = 1024;

}  // namespace netlab::framerelay
