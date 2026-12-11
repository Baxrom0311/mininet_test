#pragma once
// The 802.11 packet formats and the air-time arithmetic that charges them.
//
// Two formats, as the reference has: `wlan_mac` for data and management frames and
// `wlan_control` for RTS, CTS and ACK. The field set and the frame-type codes are MEASURED
// (sim/docs/wireless.md section 9, facts 8 and 9); the field *widths* are declared individually
// here, summing to the same 186-bit MAC header the reference declares as one structure field,
// because the house rule is that a format declares its widths and the charged size follows
// from them.
#include <cstdint>
#include <string_view>

#include "netlab/core/time.hpp"
#include "netlab/packet/format.hpp"
#include "netlab/packet/packet.hpp"
#include "netlab/wireless/constants.hpp"

namespace netlab::wireless {

namespace fmt_name {
inline constexpr std::string_view kWlanMac = "wlan_mac";
inline constexpr std::string_view kWlanControl = "wlan_control";
}  // namespace fmt_name

namespace ici_name {
// MEASURED (fact 11): the reference's own two interface control information formats.
inline constexpr std::string_view kWlanMacRequest = "wlan_mac_request";
inline constexpr std::string_view kWlanMacInd = "wlan_mac_ind";
// The indication format the existing ip / arp modules read, and the request format they write.
// The MAC accepts either request and delivers with eth_mac_ind, so the existing stack runs over
// 802.11 unchanged (sim/docs/wireless.md section 7.2).
inline constexpr std::string_view kEthMacInd = "eth_mac_ind";
inline constexpr std::string_view kIpMacReq = "ip_mac_req";
}  // namespace ici_name

// MEASURED frame-type codes. Only the subset a DCF-only b/g model needs is listed; the values
// are the reference's own.
enum class FrameType : std::int32_t {
    Beacon = 0x08,
    Action = 0x0D,
    Rts = 0x1B,
    Cts = 0x1C,
    Ack = 0x1D,
    Data = 0x20,
    None = 0xFF,
};
std::string_view to_string(FrameType t);
bool is_control(FrameType t);
bool is_management(FrameType t);

// MEASURED management-frame bits of the reference's association signalling.
inline constexpr std::int32_t kAssociationBit = 0x01;

// Field names of `wlan_mac`.
namespace fd {
inline constexpr std::string_view kPlcp = "PLCP_Preamble_and_Header";
inline constexpr std::string_view kType = "Type";
// The MAC header, declared field by field (10 + 16 + 48 + 48 + 48 + 16 = 186 bits).
inline constexpr std::string_view kProtocolVersion = "protocol_version";
inline constexpr std::string_view kToDs = "toDS";
inline constexpr std::string_view kFromDs = "fromDS";
inline constexpr std::string_view kMoreFrag = "more_frag";
inline constexpr std::string_view kRetry = "retry";
inline constexpr std::string_view kPwrMgt = "pwr_mgt";
inline constexpr std::string_view kMoreData = "more_data";
inline constexpr std::string_view kWep = "wep";
inline constexpr std::string_view kOrder = "order";
inline constexpr std::string_view kDuration = "duration";
inline constexpr std::string_view kAddress1 = "address_1";
inline constexpr std::string_view kAddress2 = "address_2";
inline constexpr std::string_view kAddress3 = "address_3";
inline constexpr std::string_view kSequenceControl = "sequence_control";
inline constexpr std::string_view kFrameBody = "Frame Body";
inline constexpr std::string_view kFcs = "FCS";
// MEASURED (fact 32): `Accept` is the field the ecc pipeline stage writes - the reference's own
// documentation of it is "enabled by the pipeline stage when the received frame is an erroneous
// frame" - and the MAC reads it to decide whether the reception was decodable. It is NOT a
// general-purpose flag: the association bit has its own field below.
inline constexpr std::string_view kAccept = "Accept";
inline constexpr std::string_view kDataPacketId = "Data Packet ID";
// Beacon body fields (the subset an infrastructure BSS needs).
inline constexpr std::string_view kBeaconTimestamp = "timestamp";
inline constexpr std::string_view kBeaconInterval = "beacon_intv";
// Our own bookkeeping fields, declared with width 0 so they are free: they carry what the
// reference keeps in its own simulation-only structure members.
inline constexpr std::string_view kMsduId = "msdu_id";
inline constexpr std::string_view kMsduBits = "msdu_bits";
inline constexpr std::string_view kArrivalTime = "arrival_time";
inline constexpr std::string_view kAirBits = "air_bits";
// The higher layer's protocol number, carried from the sending MAC's request ICI to the
// receiving MAC's indication. Width 0, so it costs nothing: the reference carries its own
// simulation-only values (`Tx Data Rate`, `PHY Info`) in 0-bit fields the same way, and keeps
// the protocol number in the per-MSDU queue entry rather than in a standard header field.
inline constexpr std::string_view kProtocolType = "protocol_type";
// The address of the station the MSDU came FROM, which is not address_2 on the second hop of a
// relay: there address_2 is the access point. The reference keeps it as `origination_address` in
// its own per-MSDU queue entry; this module keeps it in the frame, in a 0-bit field, because
// address_3 is already spoken for by the final destination.
inline constexpr std::string_view kOriginAddr = "origin_addr";
// The association bit (0x01) of a minimal association exchange. Its own field, because
// `Accept` belongs to the ecc stage.
inline constexpr std::string_view kAssociation = "association";
}  // namespace fd

// Field names of `wlan_control`.
namespace cfd {
inline constexpr std::string_view kPlcp = "PLCP_Preamble_and_Header";
inline constexpr std::string_view kType = "Type";
inline constexpr std::string_view kRetry = "retry";
inline constexpr std::string_view kDuration = "duration";
inline constexpr std::string_view kRxAddr = "rx_addr";
inline constexpr std::string_view kTxAddr = "tx_addr";
inline constexpr std::string_view kFcs = "FCS";
inline constexpr std::string_view kAirBits = "air_bits";
// MEASURED (fact 32): the control format carries an `Accept` field too, for the same reason.
inline constexpr std::string_view kAccept = "Accept";
}  // namespace cfd

// MAC header bits of a data/management frame, FCS and the 6-bit Type field included: 224, which
// is the reference's own MPDU header constant.
inline constexpr std::uint64_t kDataHeaderBits = 6 + 186 + 32;
static_assert(kDataHeaderBits == kMpduHeaderBits);

packet::FormatDef wlan_mac_format();
packet::FormatDef wlan_control_format();
packet::FormatDef wlan_mac_request_format();
packet::FormatDef wlan_mac_ind_format();
packet::FormatDef eth_mac_ind_format();
// Registers both (idempotent).
void register_formats(packet::FormatRegistry& reg);

// ---- air time and the charged size -----------------------------------------------------------
// The medium charges a transmission `size_bits / tx channel data rate`. A frame's real air time
// is the PLCP preamble plus its MAC bits at *its own* rate plus, on 802.11g, the signal
// extension, and control frames go out at the lowest mandatory rate while data goes at the
// operational rate. So the MAC charges each frame the number of bits that, at the transmitter
// channel's rate, takes exactly that long.
//
// MEASURED (fact 10): this is the reference's own trick. Its PLCP field is 57 bits because 57
// bits at 1 Mbit/s is the 57 us infra-red preamble, and it adds the difference between the real
// preamble expressed in bits at the frame's rate and those 57 bits as bulk size - its own
// documentation gives 11 * 192 - 57 = 2055 bits for a long-preamble DSSS frame at 11 Mbit/s.
// We charge the whole frame the same way instead of only the preamble, which also gets a
// control frame sent at 1 Mbit/s right on an 11 Mbit/s channel.

// Bits that take `t` to transmit at `channel_rate_bps` (round half up, exact for integral rates).
std::uint64_t bits_for_air_time(SimTime t, double channel_rate_bps);

// Air time of a frame of `mac_bits` MAC bits sent at `frame_rate_bps` on `phy`.
SimTime air_time(const PhyParams& phy, std::uint64_t mac_bits, double frame_rate_bps, bool control);

// Sets the frame's charged size so that `size_bits / channel_rate` equals its air time, and
// records the result in the frame's `air_bits` field.
//
// The abstract size REPLACES this layer's whole record size, nested `Frame Body` included
// (`Record::size_bits` counts a Packet-kind field as the nested packet's size, and
// `Packet::own_size_bits` returns the abstract size instead of the record's whenever one is
// set). So the charged total is what goes in, with nothing subtracted for the body: an earlier
// `payload_bits` parameter here invited exactly that subtraction and would have undercharged
// every data frame by the size of its MSDU.
void charge_air_time(packet::Packet& pk, const PhyParams& phy, std::uint64_t mac_bits,
                     double frame_rate_bps, double channel_rate_bps, bool control);

}  // namespace netlab::wireless
