#include "netlab/framerelay/formats.hpp"

#include <string>
#include <utility>

namespace netlab::framerelay {

namespace {
using packet::FieldDef;
using packet::FormatDef;

// Field order follows the reference's declaration order: the flag, then the address field with
// the DLCI first and the EA bits in the middle (which is not the order on the wire), then the
// Q.922 control field, the RFC 2427 pad octet and NLPID, the payload, the FCS and the closing
// flag. `snap_oui` and `snap_pid` are ours: the reference has no SNAP fields and charges 72 bits
// whatever the NLPID says (deviation FR-D2).
FormatDef fr_frame_def() {
    FormatDef d;
    d.name = std::string(fmt_name::kFrFrame);
    d.fields = {
        FieldDef::uint_(std::string(fr_fd::kBeginFlag), kFlagBits),
        FieldDef::uint_(std::string(fr_fd::kDlci), kDlciBits),
        FieldDef::uint_(std::string(fr_fd::kCr), kCrBits),
        FieldDef::uint_(std::string(fr_fd::kEa), kEaBits),
        FieldDef::uint_(std::string(fr_fd::kFecn), kFecnBits),
        FieldDef::uint_(std::string(fr_fd::kBecn), kBecnBits),
        FieldDef::uint_(std::string(fr_fd::kDe), kDeBits),
        FieldDef::uint_(std::string(fr_fd::kControl), kControlBits),
        FieldDef::uint_(std::string(fr_fd::kPad), kPadBits),
        FieldDef::uint_(std::string(fr_fd::kNlpid), kNlpidBits),
        FieldDef::uint_(std::string(fr_fd::kSnapOui), kSnapOuiBits),
        FieldDef::uint_(std::string(fr_fd::kSnapPid), kSnapPidBits),
        FieldDef::packet(std::string(fr_fd::kInformation)),
        FieldDef::uint_(std::string(fr_fd::kFcs), kFcsBits),
        FieldDef::uint_(std::string(fr_fd::kEndFlag), kFlagBits),
    };
    return d;
}

// Lower-layer indication: which PVC a frame arrived on, and the two notification bits the
// receiving end has to act on.
FormatDef fr_ind_def() {
    FormatDef d;
    d.name = std::string(fmt_name::kFrInd);
    d.fields = {
        FieldDef::int_("dlci", 32),  FieldDef::int_("pvc index", 32), FieldDef::int_("stream index in", 32),
        FieldDef::uint_("fecn", 1),  FieldDef::uint_("becn", 1),      FieldDef::uint_("de", 1),
        FieldDef::int_("nlpid", 32),
    };
    return d;
}

// What a higher layer asks for: a PVC, by index or by DLCI, and the protocol to put in the NLPID.
FormatDef fr_req_def() {
    FormatDef d;
    d.name = std::string(fmt_name::kFrReq);
    d.fields = {
        FieldDef::int_("pvc index", 32),
        FieldDef::int_("dlci", 32),
        FieldDef::int_("nlpid", 32),
        FieldDef::uint_("snap", 1),
    };
    return d;
}

}  // namespace

void register_formats(packet::FormatRegistry& reg) {
    if (reg.find(fmt_name::kFrFrame) == nullptr) (void)reg.add(fr_frame_def());
    if (reg.find(fmt_name::kFrInd) == nullptr) (void)reg.add(fr_ind_def());
    if (reg.find(fmt_name::kFrReq) == nullptr) (void)reg.add(fr_req_def());
}

// ---- the wire address field --------------------------------------------------------------------

std::array<std::uint8_t, 2> encode_address(const AddressField& a) {
    const unsigned dlci = a.dlci & 0x3FFu;
    std::array<std::uint8_t, 2> o{};
    // Octet 1: DLCI bits 9..4 in bits 8..3, C/R in bit 2, EA = 0 in bit 1.
    o[0] = static_cast<std::uint8_t>(((dlci >> 4) & 0x3Fu) << 2 | (a.cr ? 0x2u : 0u));
    // Octet 2: DLCI bits 3..0 in bits 8..5, FECN bit 4, BECN bit 3, DE bit 2, EA = 1 in bit 1.
    o[1] = static_cast<std::uint8_t>((dlci & 0x0Fu) << 4 | (a.fecn ? 0x8u : 0u) | (a.becn ? 0x4u : 0u) |
                                     (a.de ? 0x2u : 0u) | 0x1u);
    return o;
}

std::optional<std::array<std::uint8_t, 2>> encode_address_checked(const AddressField& a, AddressErrc* err) {
    if (a.dlci > static_cast<std::uint16_t>(kDlciMax)) {
        if (err != nullptr) *err = AddressErrc::DlciTooWide;
        return std::nullopt;
    }
    return encode_address(a);
}

std::optional<AddressField> decode_address(std::array<std::uint8_t, 2> octets, AddressErrc* err) {
    if ((octets[0] & 0x1u) != 0u) {
        if (err != nullptr) *err = AddressErrc::FirstEaSet;
        return std::nullopt;
    }
    if ((octets[1] & 0x1u) == 0u) {
        if (err != nullptr) *err = AddressErrc::SecondEaClear;
        return std::nullopt;
    }
    AddressField a;
    a.dlci = static_cast<std::uint16_t>((static_cast<unsigned>(octets[0] >> 2) << 4) | (octets[1] >> 4));
    a.cr = (octets[0] & 0x2u) != 0u;
    a.fecn = (octets[1] & 0x8u) != 0u;
    a.becn = (octets[1] & 0x4u) != 0u;
    a.de = (octets[1] & 0x2u) != 0u;
    return a;
}

std::optional<AddressField> decode_address(const std::uint8_t* octets, std::size_t n, AddressErrc* err) {
    if (octets == nullptr || n < 2) {
        if (err != nullptr) *err = AddressErrc::Truncated;
        return std::nullopt;
    }
    return decode_address(std::array<std::uint8_t, 2>{octets[0], octets[1]}, err);
}

// ---- frames ------------------------------------------------------------------------------------

std::uint64_t fr_header_bits(Encapsulation enc) {
    return enc == Encapsulation::Snap ? kSnapOverheadBits : kFrameOverheadBits;
}

Encapsulation encapsulation_of(const packet::Packet& frame) {
    return frame.get_uint(fr_fd::kNlpid).value_or(kNlpidIpv4) == kNlpidSnap ? Encapsulation::Snap
                                                                           : Encapsulation::Nlpid;
}

void refresh_frame_size(packet::Packet& frame) { frame.set_abstract_size(fr_header_bits(encapsulation_of(frame))); }

bool init_frame(packet::Packet& f, std::int32_t dlci, packet::Packet payload, Encapsulation enc,
                std::uint8_t nlpid, std::uint16_t pid) {
    if (!f.valid() || dlci < 0 || dlci > kDlciMax) return false;
    (void)f.set_uint(fr_fd::kBeginFlag, kFlag);
    (void)f.set_uint(fr_fd::kEndFlag, kFlag);
    (void)f.set_uint(fr_fd::kDlci, static_cast<std::uint64_t>(dlci));
    (void)f.set_uint(fr_fd::kCr, 0);
    (void)f.set_uint(fr_fd::kEa, 0b01);
    (void)f.set_uint(fr_fd::kControl, kControlUi);
    (void)f.set_uint(fr_fd::kPad, kPad);
    if (enc == Encapsulation::Snap) {
        (void)f.set_uint(fr_fd::kNlpid, kNlpidSnap);
        (void)f.set_uint(fr_fd::kSnapOui, kSnapOuiEther);
        (void)f.set_uint(fr_fd::kSnapPid, pid);
    } else {
        (void)f.set_uint(fr_fd::kNlpid, nlpid);
    }
    if (payload.valid()) f.encapsulate(std::move(payload));
    refresh_frame_size(f);
    return true;
}

std::optional<packet::Packet> make_frame(packet::PacketIdGenerator& ids, SimTime now,
                                         const packet::FormatRegistry& reg, std::int32_t dlci,
                                         packet::Packet payload, Encapsulation enc, std::uint8_t nlpid,
                                         std::uint16_t pid, packet::PacketPool* pool) {
    const auto fmt = reg.find(fmt_name::kFrFrame);
    if (fmt == nullptr) return std::nullopt;
    if (dlci < 0 || dlci > kDlciMax) return std::nullopt;
    packet::Packet f = packet::Packet::create(ids, now, fmt, pool);
    (void)f.set_uint(fr_fd::kBeginFlag, kFlag);
    (void)f.set_uint(fr_fd::kEndFlag, kFlag);
    (void)f.set_uint(fr_fd::kDlci, static_cast<std::uint64_t>(dlci));
    (void)f.set_uint(fr_fd::kCr, 0);
    // Both EA bits together: 0 in the first octet, 1 in the second, so the pair reads as 1.
    (void)f.set_uint(fr_fd::kEa, 0b01);
    (void)f.set_uint(fr_fd::kControl, kControlUi);
    (void)f.set_uint(fr_fd::kPad, kPad);
    if (enc == Encapsulation::Snap) {
        (void)f.set_uint(fr_fd::kNlpid, kNlpidSnap);
        (void)f.set_uint(fr_fd::kSnapOui, kSnapOuiEther);
        (void)f.set_uint(fr_fd::kSnapPid, pid);
    } else {
        (void)f.set_uint(fr_fd::kNlpid, nlpid);
    }
    if (payload.valid()) f.encapsulate(std::move(payload));
    refresh_frame_size(f);
    return f;
}

AddressField address_of(const packet::Packet& frame) {
    AddressField a;
    a.dlci = static_cast<std::uint16_t>(frame.get_uint(fr_fd::kDlci).value_or(0));
    a.cr = frame.get_uint(fr_fd::kCr).value_or(0) != 0;
    a.fecn = frame.get_uint(fr_fd::kFecn).value_or(0) != 0;
    a.becn = frame.get_uint(fr_fd::kBecn).value_or(0) != 0;
    a.de = frame.get_uint(fr_fd::kDe).value_or(0) != 0;
    return a;
}

void set_address(packet::Packet& frame, const AddressField& a) {
    (void)frame.set_uint(fr_fd::kDlci, a.dlci & 0x3FFu);
    (void)frame.set_uint(fr_fd::kCr, a.cr ? 1u : 0u);
    (void)frame.set_uint(fr_fd::kEa, 0b01);
    (void)frame.set_uint(fr_fd::kFecn, a.fecn ? 1u : 0u);
    (void)frame.set_uint(fr_fd::kBecn, a.becn ? 1u : 0u);
    (void)frame.set_uint(fr_fd::kDe, a.de ? 1u : 0u);
}

std::int32_t dlci_of(const packet::Packet& frame) {
    return static_cast<std::int32_t>(frame.get_uint(fr_fd::kDlci).value_or(0));
}
void set_dlci(packet::Packet& frame, std::int32_t dlci) {
    if (dlci < 0 || dlci > kDlciMax) return;
    (void)frame.set_uint(fr_fd::kDlci, static_cast<std::uint64_t>(dlci));
}
bool de_of(const packet::Packet& frame) { return frame.get_uint(fr_fd::kDe).value_or(0) != 0; }
void set_de(packet::Packet& frame, bool on) { (void)frame.set_uint(fr_fd::kDe, on ? 1u : 0u); }
bool fecn_of(const packet::Packet& frame) { return frame.get_uint(fr_fd::kFecn).value_or(0) != 0; }
void set_fecn(packet::Packet& frame, bool on) { (void)frame.set_uint(fr_fd::kFecn, on ? 1u : 0u); }
bool becn_of(const packet::Packet& frame) { return frame.get_uint(fr_fd::kBecn).value_or(0) != 0; }
void set_becn(packet::Packet& frame, bool on) { (void)frame.set_uint(fr_fd::kBecn, on ? 1u : 0u); }

std::optional<packet::Packet> peek_payload(const packet::Packet& frame) {
    const packet::Packet* p = frame.payload();
    if (p == nullptr) return std::nullopt;
    return *p;
}

}  // namespace netlab::framerelay
