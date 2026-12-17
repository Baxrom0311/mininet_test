#pragma once
// Constants, enumerations and small helpers of the Ethernet layer.
// Every number is documented in sim/docs/spec-ethernet-arp.md (sections 5.1, 6.1, 10-12) and was
// taken from the behaviour of the studied installation, never from its text or code.
#include <cstdint>
#include <string_view>

#include "netlab/core/time.hpp"

namespace netlab::ethernet {

// ---- frame geometry (bits) ------------------------------------------------------------------
inline constexpr std::uint64_t kPreambleSize = 64;   // preamble + SFD
inline constexpr std::uint64_t kMinFrameSize = 512;  // without preamble
inline constexpr std::uint64_t kMinFrameTotal = kMinFrameSize + kPreambleSize;  // 576
inline constexpr std::uint64_t kGigabitMinFrameSize = 4096;  // carrier extension target
inline constexpr std::uint64_t kMaxDataSize = 12000;         // largest accepted payload
inline constexpr std::uint64_t kMinDataSize = 368;           // defined by the model, unused
inline constexpr std::uint64_t kMacHeaderSize = 208;         // preamble 64 + fields 144
inline constexpr std::uint64_t kTagSize = 32;                // 802.1Q tag
inline constexpr std::uint64_t kIfsSize = 96;                // interframe gap, bit times
// IEEE 802.3 clause 4.2.3.2.1 (Deference) times the interframe gap in TWO parts, declared in
// clause 4.2.7.2 as `interFrameSpacingPart1` and `interFrameSpacingPart2`. A carrier appearing
// during Part 1 is deferred to and the gap is timed again; a carrier appearing during Part 2 is
// not, and the station transmits at the end of the gap - 4.2.3.2.1 a) says so in its own body
// text, "transmission is initiated independent of the value of carrierSense". The collision that
// follows is the normal business of 4.2.3.2.4 (detection and enforcement) and 4.2.3.2.5 (backoff).
//
// Part 1's length is NOT fixed by the standard: 4.2.7.2 puts it "in the range of 0 to 2/3 of
// interFrameSpacing" and Part 2 is the remainder, so anything from 0 to 64 bit times conforms and
// zero is called out as permissible. A non-zero Part 1 is a *recommended optional* robustness
// measure against a carrier-sense glitch shortening a gap; it is informative, not required. Our
// default is 0, which is both inside the standard's range and what the studied installation's
// deference process does, so the whole 96 bit times are non-deferring. It is an attribute of the
// deference process, so a scenario can ask for any other conforming value.
inline constexpr std::uint64_t kIfsPart1Default = 0;  // bit times; 802.3 allows 0 .. 2*kIfsSize/3
inline constexpr std::uint64_t kIfsPart1Max = 2 * kIfsSize / 3;  // 64 bit times
inline constexpr std::uint64_t kJamSize = 32;                // bits sent after collision detection
inline constexpr std::uint64_t kBurstLengthBits = 65536;     // frame-burst timer, bit times

// ---- CSMA/CD --------------------------------------------------------------------------------
inline constexpr int kAttemptLimit = 16;  // attempts per frame
inline constexpr int kBackoffLimit = 10;  // attempts after which the window stops doubling

// ---- bit rates ------------------------------------------------------------------------------
inline constexpr double kRate10M = 1e7;
inline constexpr double kRate100M = 1e8;
inline constexpr double kRate1G = 1e9;
inline constexpr double kRate10G = 1e10;
bool valid_link_rate(double rate);

// Slot time in bit times: 512 everywhere, 4096 at 1 Gbps (802.3z carrier extension).
inline constexpr std::uint64_t slot_bits(double rate) { return rate == kRate1G ? 4096u : 512u; }

// Exact picosecond duration of `bits` at `rate` bit/s (shared with the transceiver timing).
SimTime bit_time(std::uint64_t bits, double rate);

// ---- reserved addresses ---------------------------------------------------------------------
// The model's addresses are integers; the negative values are reserved and can never collide
// with an assigned address.
inline constexpr std::int64_t kBroadcastAddr = -1;
inline constexpr std::int64_t kBridgeBroadcastAddr = -2;  // STP/RSTP BPDUs ("all bridges")
inline constexpr std::int64_t kSlowProtocolAddr = -3;     // LACP
inline constexpr std::int64_t kPvstMcastAddr = -4;
inline constexpr std::int64_t kUnspecifiedAddr = -99;
inline constexpr std::int64_t kAutoAssignAddr = -2;   // the `Address` attribute's "Auto Assigned"
inline constexpr std::int64_t kUninitAddr = -3;       // auto-address: uninitialised
inline constexpr std::int64_t kNoAddrAttr = -4;       // auto-address: no attribute

// 01:00:5E:00..7F:xx:xx (IPv4 multicast) or 33:33:xx:xx:xx:xx (IPv6 multicast).
inline constexpr bool is_multicast_addr(std::int64_t a) {
    return a >= 0 && (((a >> 23) == 131260) || ((a >> 32) == 0x3333));
}

// ---- protocol types ------------------------------------------------------------------------
inline constexpr int kProtoIp = 0x0800;
inline constexpr int kProtoArp = 0x0806;
inline constexpr int kProtoIpv6 = 0x86DD;
inline constexpr int kProtoStp = 1;   // model-internal: spanning tree
inline constexpr int kProtoLacp = 2;  // model-internal: link aggregation

// ---- MAC interrupt codes (self and remote) --------------------------------------------------
enum MacIntrptCode : int {
    kDeferenceOff = 0,
    kCollisionOn = 1,
    kJamOver = 2,
    kBackoffOver = 3,
    kIntframeGapOff = 4,
    kTxEnd = 5,
    kTxnStatusNotify = 6,
};

// ---- MAC transmission completion status ------------------------------------------------------
enum TxStatus : int { kStatusLateColl = 0, kStatusExcessColl = 1, kStatusOk = 2, kStatusRetransmit = 3 };

enum class OpMode : int { HalfDuplex = 0, FullDuplex = 1, NotConnected = 2 };

// How the MAC senses the medium.
enum class MediumKind : std::uint8_t {
    Direct,  // half-duplex point-to-point peer: own receiver statwire
    Hub,     // repeater hub: hub-driven shared state and remote interrupts
    Bus,     // coax bus: deference/collision statwires (ethcoax eth_mac_v2)
};

enum class BurstStatus : std::uint8_t { Off = 0, On = 1 };

// ---- stream indices of a point-to-point MAC --------------------------------------------------
// The node models of the studied library put the higher layer on stream 0 and the transceivers
// on stream 2: `ethernet_station_adv` wires `eth_mac_intf` stream 1 to MAC stream 0 and
// `hub_rx0` channel 0 to MAC stream 2, and `ethernet4_switch_adv` and `ethernet4_bridge_adv`
// wire `hub_rx_to_mac_00` as source 0 / destination 2 with `mac_0_to_hub_tx0` as source 2 /
// destination 0, the dispatch keeping stream 1. Read mechanically out of the reference's own
// model-recreation programs on 2026-12-18; `spec-ethernet-arp.md` section 2 had recorded stream
// 0 for the transceivers, which is what this project built until then.
//
// Nothing behavioural rests on these numbers. Both the MAC and the bridge find a transceiver
// stream by asking whether the module at its far end IS a transceiver
// (`out_stream_to_transceiver` in topology.cpp), never by index, which is exactly why the wrong
// numbers cost nothing and went unnoticed. They are corrected because a node model is part of
// what this project reproduces, and the `[node]` cases of `netlab_ethernet_tests`
// (tests/test_node_agreement.cpp) now hold the builder to them, device by device.
//
// The coax MAC (`eth_mac_v2`) is NOT covered by these: its streams are fixed at 0 for the bus
// transceivers and 1 for the higher layer, and it reads them by number.
inline constexpr int kMacHigherLayerStream = 0;
inline constexpr int kMacTransceiverStream = 2;

// ---- statwire indices of a MAC ---------------------------------------------------------------
inline constexpr int kTransmittingInstat = 0;
inline constexpr int kReceivingInstat = 1;
// ethcoax: deference (0), collision detect (1), transmitting (2)
inline constexpr int kBusDeferenceInstat = 0;
inline constexpr int kBusCollisionInstat = 1;
inline constexpr int kBusTransmittingInstat = 2;

// Tolerance of the model's time comparisons (1 ps, the clock's resolution).
inline constexpr double kPrecisionRecovery = 1e-12;

// ---- bridge / spanning tree ------------------------------------------------------------------
enum class PortState : int { Disabled = 0, Listening = 1, Learning = 2, Forwarding = 3, Blocking = 4 };
std::string_view to_string(PortState s);

enum class PortRole : int { Disabled = 0, Alternate = 1, Backup = 2, Designated = 3, Root = 4, Master = 5 };
std::string_view to_string(PortRole r);

enum class StpVersion : int { Stp = 0, Rstp = 2 };
enum class VlanScheme : int { None = 0, PortBased = 1 };
enum class TreeMode : int { Multiple = 0, Shared = 1, PerVlan = 2 };
enum class PortType : int { NotConfigured = -1, Access = 0, Trunk = 1, Hybrid = 2, Negotiation = 3 };
enum class FastStart : int { Disabled = 0, Enabled = 1, Default = 2 };
enum class LinkType : int { AutoDetect = 0, PointToPoint = 1, Shared = 2 };

inline constexpr std::int64_t kPortNotUsed = -1;
inline constexpr int kMinPathCost = 1;
inline constexpr int kMaxPathCost = 65535;
inline constexpr std::int64_t kCostLinkSpeedBased = -1;
inline constexpr double kBridgeHoldTime = 1.0;
inline constexpr double kMaxMsgAgeIncOverest = 1.0;
inline constexpr double kRstpPortMigrateTime = 3.0;
inline constexpr int kTxHoldCount = 3;
inline constexpr std::uint64_t kBpduSize = 280;      // configuration BPDU, bits
inline constexpr std::uint64_t kRstBpduSize = 288;   // + version1_length
inline constexpr std::uint64_t kTcnBpduSize = 32;
inline constexpr std::size_t kFdbBuckets = 109;
// The 16 "unknown OUI" bits an auto-addressed bridge sets in its bridge address.
inline constexpr std::int64_t kBridgeAddrPrefix = 0x0000FFFF00000000LL;

// BPDU types and RSTP flag bits.
inline constexpr int kBpduTypeConfig = 0x00;
inline constexpr int kBpduTypeRst = 0x02;
inline constexpr int kBpduTypeTcn = 0x80;
inline constexpr int kFlagTc = 0x01;
inline constexpr int kFlagProposal = 0x02;
inline constexpr int kFlagRoleMask = 0x0C;
inline constexpr int kFlagRoleAlternate = 0x04;
inline constexpr int kFlagRoleRoot = 0x08;
inline constexpr int kFlagRoleDesignated = 0x0C;
inline constexpr int kFlagLearning = 0x10;
inline constexpr int kFlagForwarding = 0x20;
inline constexpr int kFlagAgreement = 0x40;
inline constexpr int kFlagTca = 0x80;

// BPE interrupt codes: 0 = BPDU service completion, then the fixed timer codes, then the
// per-port timer banks (N = number of used ports).
inline constexpr int kBpduServiceCompletion = 0;
inline constexpr int kTimerHello = 1;
inline constexpr int kTimerTcn = 2;
inline constexpr int kTimerTopologyChange = 3;
inline constexpr int kTimerForwardDelayBase = 3;  // + port
inline constexpr int kRelayServiceCompletion = -1;

// Port path cost from the link rate (802.1D-1998 recommendations, then the power-of-5 formula).
int path_cost_for_rate(double rate_bps);

// Bridge / port identifier packing. The identifier is *unsigned*: the studied model keeps it in
// an unsigned 64-bit field, so the default priority 32768 (which sets bit 63) still compares
// above a configured priority of 4096, as 802.1D requires.
using BridgeId = std::uint64_t;
inline constexpr BridgeId make_bridge_id(int priority, std::int64_t address) {
    return (static_cast<BridgeId>(static_cast<std::uint32_t>(priority)) << 48) |
           (static_cast<BridgeId>(address) & 0x0000FFFFFFFFFFFFULL);
}
inline constexpr int make_port_id(int priority, int port_no) { return ((priority & 0xFF) << 8) | (port_no & 0xFF); }

}  // namespace netlab::ethernet
