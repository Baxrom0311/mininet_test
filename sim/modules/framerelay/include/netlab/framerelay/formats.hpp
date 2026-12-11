#pragma once
// The Frame Relay frame format and the Q.922 Annex A address-field codec.
//
// Two separate things live here, and keeping them apart matters:
//
//  * the *model* frame (`fr_frame`): one field per protocol field, with the width the standard
//    gives it, so the charged size of a frame is the sum of its declared field widths plus its
//    payload - exactly as the reference charges it. Field order in the format follows the
//    reference's declaration order, which is NOT the order of bits on the wire;
//  * the *wire* address field (`encode_address`/`decode_address`): the two octets Q.922 Annex A
//    actually puts on the line, with the DLCI split 6 + 4 across them and an EA bit at the end
//    of each. Nothing in the simulation needs those octets, but the bit packing is the one part
//    of this format that is easy to get subtly wrong, so it is written once and tested directly.
#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

#include "netlab/framerelay/constants.hpp"
#include "netlab/packet/format.hpp"
#include "netlab/packet/ici.hpp"
#include "netlab/packet/packet.hpp"

namespace netlab::framerelay {

namespace fmt_name {
inline constexpr std::string_view kFrFrame = "fr_frame";
// Lower-layer indication the access module attaches to a frame it hands up, and the request the
// IP layer's encapsulation ICI is translated into.
inline constexpr std::string_view kFrInd = "fr_ind";
inline constexpr std::string_view kFrReq = "fr_req";
}  // namespace fmt_name

// `fr_frame` field names. The three-letter bit names are the standard's own spelling.
namespace fr_fd {
inline constexpr std::string_view kBeginFlag = "begin_flag";
inline constexpr std::string_view kDlci = "DLCI";
inline constexpr std::string_view kCr = "C/R";
inline constexpr std::string_view kEa = "EA";
inline constexpr std::string_view kFecn = "FECN";
inline constexpr std::string_view kBecn = "BECN";
inline constexpr std::string_view kDe = "DE";
inline constexpr std::string_view kControl = "control";
inline constexpr std::string_view kPad = "PAD";
inline constexpr std::string_view kNlpid = "NLPID";
inline constexpr std::string_view kSnapOui = "snap_oui";
inline constexpr std::string_view kSnapPid = "snap_pid";
inline constexpr std::string_view kInformation = "information";
inline constexpr std::string_view kFcs = "FCS";
inline constexpr std::string_view kEndFlag = "end_flag";
}  // namespace fr_fd

// Registers `fr_frame`, `fr_ind` and `fr_req`. Idempotent: a second call on the same registry
// leaves it unchanged.
void register_formats(packet::FormatRegistry& reg);

// ---- the wire address field --------------------------------------------------------------------

// The Q.922 Annex A address field of a data frame, 2-octet form.
struct AddressField {
    std::uint16_t dlci = 0;  // 0..1023
    bool cr = false;         // C/R, octet 1 bit 2
    bool fecn = false;
    bool becn = false;
    bool de = false;
};

enum class AddressErrc : std::uint8_t {
    DlciTooWide,    // the DLCI does not fit 10 bits
    Truncated,      // fewer than two octets
    FirstEaSet,     // EA = 1 in octet 1: a 1-octet address field, which Annex A does not define
    SecondEaClear,  // EA = 0 in octet 2: a 3- or 4-octet form, which the reference does not model
};

// The two octets Q.922 Annex A puts on the line:
//
//   octet 1:  DLCI[9:4]            C/R  EA=0
//             bits 8..3            2    1
//   octet 2:  DLCI[3:0]  FECN BECN DE   EA=1
//             bits 8..5  4    3    2    1
//
// Bit 8 of each octet is the most significant, and bit 1 is transmitted first - which is why
// the EA bit, the one a receiver must look at before it knows how long the field is, sits in
// bit 1. The high six bits of the DLCI therefore travel in the *first* octet, and a codec that
// packs the DLCI as one 10-bit run across the octet boundary gets every DLCI above 15 wrong.
std::array<std::uint8_t, 2> encode_address(const AddressField& a);
// `nullopt` only on a malformed field; `err` then names which rule was broken.
std::optional<AddressField> decode_address(std::array<std::uint8_t, 2> octets, AddressErrc* err = nullptr);
// Same, over a run of octets; reads the first two.
std::optional<AddressField> decode_address(const std::uint8_t* octets, std::size_t n, AddressErrc* err = nullptr);
// `nullopt` when `a.dlci` does not fit the 10 bits (the only way `encode_address` can be wrong).
std::optional<std::array<std::uint8_t, 2>> encode_address_checked(const AddressField& a, AddressErrc* err = nullptr);

// ---- frames ------------------------------------------------------------------------------------

// How the payload is identified inside the frame (RFC 2427).
enum class Encapsulation : std::uint8_t {
    Nlpid,  // control, pad, NLPID: 72 bits of overhead
    Snap,   // control, pad, NLPID 0x80, OUI, PID: 112 bits of overhead
};

// Bits a frame is charged for besides its payload.
std::uint64_t fr_header_bits(Encapsulation enc);

// Builds a frame carrying `payload` on `dlci`. `enc` decides the NLPID/SNAP overhead; the frame's
// own size is set to `fr_header_bits(enc)` so the charged size is overhead + payload whichever
// form is used. `nlpid`/`pid` identify the payload protocol.
std::optional<packet::Packet> make_frame(packet::PacketIdGenerator& ids, SimTime now,
                                         const packet::FormatRegistry& reg, std::int32_t dlci,
                                         packet::Packet payload, Encapsulation enc = Encapsulation::Nlpid,
                                         std::uint8_t nlpid = kNlpidIpv4, std::uint16_t pid = kSnapPidIpv4,
                                         packet::PacketPool* pool = nullptr);

// Fills a freshly created `fr_frame` packet (from `op_pk_create_fmt`) the way `make_frame` does,
// and attaches `payload`. Returns false when `dlci` does not fit the 10-bit field.
bool init_frame(packet::Packet& frame, std::int32_t dlci, packet::Packet payload,
                Encapsulation enc = Encapsulation::Nlpid, std::uint8_t nlpid = kNlpidIpv4,
                std::uint16_t pid = kSnapPidIpv4);

// Keeps the frame's own size in step with its encapsulation. Called by `make_frame`; call it
// again after changing the NLPID between the two forms.
void refresh_frame_size(packet::Packet& frame);

// Which encapsulation a frame carries, read back from its NLPID.
Encapsulation encapsulation_of(const packet::Packet& frame);

// The address-field view of a frame, and the reverse.
AddressField address_of(const packet::Packet& frame);
void set_address(packet::Packet& frame, const AddressField& a);

// Field shorthands used all over the module and the tests.
std::int32_t dlci_of(const packet::Packet& frame);
void set_dlci(packet::Packet& frame, std::int32_t dlci);
bool de_of(const packet::Packet& frame);
void set_de(packet::Packet& frame, bool on);
bool fecn_of(const packet::Packet& frame);
void set_fecn(packet::Packet& frame, bool on);
bool becn_of(const packet::Packet& frame);
void set_becn(packet::Packet& frame, bool on);

// The payload, without taking it out of the frame.
std::optional<packet::Packet> peek_payload(const packet::Packet& frame);

}  // namespace netlab::framerelay
