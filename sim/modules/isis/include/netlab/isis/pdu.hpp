#pragma once
// IS-IS PDUs and TLVs, field by field (spec-isis.md section 9).
//
// Two sizes matter and they are independent:
//
//  * `modelled_len()` is the model's own byte arithmetic -- the per-type header length plus
//    `tlv.len + 2` per TLV -- and it is what the packet's total size is set to. Every quirk of
//    OPNET's arithmetic is reproduced, including the PSNP header using the LSP constant
//    (spec 9.2) and a point-to-point IPv4 neighbour entry in a generated LSP always carrying a
//    TE sub-TLV, which costs 50 bytes more than the base formula (spec 13.3).
//  * `encode()`/`decode()` are OUR serialisation of the same information, used to carry the PDU
//    inside the `isis_pdu` packet's `PDU Fields` byte field. OPNET stores a pointer to a C
//    structure there with a copy and a destroy procedure; a byte string gives the same value
//    semantics without a pointer, which keeps results independent of addresses (CONTRACT.md).
//    The encoded length is not the modelled length and is never used as a size.
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "netlab/isis/const.hpp"
#include "netlab/isis/id.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/netaddr/ipv6.hpp"

namespace netlab::isis {

// ---- TLV payload types (spec 9.4) -------------------------------------------------------------

// The enum index the model uses as the TLV `type`. These are NOT the ISO/RFC TLV code numbers;
// the model carries no standard codes at all (spec 9.4). `standard_code()` gives the RFC number
// for a port that ever has to interoperate.
enum class TlvType : std::uint8_t {
    AreaAddresses = 0,
    IsNeighbors = 1,
    IpIntReachability = 2,
    IpExtReachability = 3,
    IpIntfAddresses = 4,
    LspEntries = 5,
    TeRid = 6,
    IihMt = 7,
    LspMt = 8,
    IsIpv6Neighbors = 9,
    ExtReachableIpv6 = 10,
    IntReachableIpv6 = 11,
    IihIpv6IntfAddresses = 12,
};
std::string_view to_string(TlvType t);
int standard_code(TlvType t);  // RFC/ISO code, standards knowledge (spec 9.4)

// The TE sub-TLV a generated LSP attaches to every IPv4 point-to-point neighbour entry
// (spec 13.3). Its presence is what makes such an entry cost `nbr_id_len + 55`.
struct TeSubTlv {
    std::uint32_t colour = 0;
    double max_bandwidth = 0;
    double max_reservable_bandwidth = 0;
    double unreserved_bandwidth = 0;
    std::uint32_t te_metric = 0;
    double link_delay = 0;
    friend bool operator==(const TeSubTlv&, const TeSubTlv&) = default;
};

// One IS-Neighbours entry (IPv4 or IPv6 list; the length formula is the same).
struct SystemNeighbor {
    Id nbr_id{};                                // system id with a zero circuit byte, or a LAN id
    std::uint32_t metric = kInvalidMetric;      // what isis_system_neighbor_create leaves (spec 7.2)
    netaddr::Ipv4Address nbr_addr{};
    netaddr::Ipv6Address nbr_addr6{};
    std::int32_t intf_index = kIntfIndexInvalid;
    std::optional<TeSubTlv> te{};
    friend bool operator==(const SystemNeighbor&, const SystemNeighbor&) = default;
};

// One IP reachability entry, internal or external. `up_bit` is RFC 5308's up/down bit, which
// the model carries and never sets or reads (spec 15.4).
struct IpReach {
    netaddr::Ipv4Prefix prefix{};
    std::uint32_t metric = 0;
    std::int32_t intf_index = kIntfIndexInvalid;
    bool up_bit = false;
    friend bool operator==(const IpReach&, const IpReach&) = default;
};

struct Ipv6Reach {
    netaddr::Ipv6Prefix prefix{};
    std::uint32_t metric = 0;
    bool up_bit = false;
    friend bool operator==(const Ipv6Reach&, const Ipv6Reach&) = default;
};

// An LSP-database summary entry (spec 9.6). `remaining_life` is always 0 (preamble fact 3).
struct LspEntry {
    Id lsp_id{};
    std::uint32_t remaining_life = 0;
    std::uint32_t sequence_num = 0;
    friend bool operator==(const LspEntry&, const LspEntry&) = default;
};

// The MT TLV's payload. `mt_attach_status` is always IpSupport::None in an IIH (spec 9.5).
struct MtInfo {
    IpSupport ip_ver_support = IpSupport::Ipv4;
    IpSupport mt_attach_status = IpSupport::None;
    friend bool operator==(const MtInfo&, const MtInfo&) = default;
};

using TlvValue = std::variant<std::monostate,                       // 0: empty
                              std::vector<Id>,                      // 1: area addresses
                              std::vector<SystemNeighbor>,          // 2: IS (IPv6) neighbours
                              std::vector<IpReach>,                 // 3: IP int/ext reachability
                              std::vector<netaddr::Ipv4Address>,    // 4: IP interface addresses
                              std::vector<LspEntry>,                // 5: LSP entries
                              netaddr::Ipv4Address,                 // 6: TE router id
                              MtInfo,                               // 7: MT
                              std::vector<Ipv6Reach>,               // 8: IPv6 reachability
                              netaddr::Ipv6Address>;                // 9: IIH IPv6 interface address

struct Tlv {
    TlvType type = TlvType::AreaAddresses;
    TlvValue value{};
    // The modelled length of the VALUE only; the two bytes of type and length are added by
    // `Pdu::append`. Computed by `value_length()` when the TLV is appended.
    std::size_t len = 0;

    const std::vector<Id>* areas() const { return std::get_if<std::vector<Id>>(&value); }
    const std::vector<SystemNeighbor>* neighbors() const {
        return std::get_if<std::vector<SystemNeighbor>>(&value);
    }
    const std::vector<IpReach>* reach() const { return std::get_if<std::vector<IpReach>>(&value); }
    const std::vector<netaddr::Ipv4Address>* addresses() const {
        return std::get_if<std::vector<netaddr::Ipv4Address>>(&value);
    }
    const std::vector<LspEntry>* entries() const { return std::get_if<std::vector<LspEntry>>(&value); }
    const std::vector<Ipv6Reach>* reach6() const { return std::get_if<std::vector<Ipv6Reach>>(&value); }
    const MtInfo* mt() const { return std::get_if<MtInfo>(&value); }
    friend bool operator==(const Tlv&, const Tlv&) = default;
};

// The modelled value length of a TLV, in bytes (spec 9.4). `mask_length/8` truncates, so a /24
// and a /30 reachability entry are both 7 bytes.
std::size_t value_length(TlvType type, const TlvValue& value);

// ---- the PDU ----------------------------------------------------------------------------------

// The common header (spec 9.2). Four meaningful fields; the packet format's 64-bit `Header`
// accounts for four further bytes that are modelled only as size, and there is no checksum, no
// PDU-length field and no R bits.
struct PduHeader {
    std::uint8_t header_len = 0;   // bytes of the common + type-specific header
    std::uint8_t id_length = 0;    // the sender's system-id length in bytes
    PduType pdu_type = PduType::Invalid;
    std::uint8_t max_area_addrs = 0;
    friend bool operator==(const PduHeader&, const PduHeader&) = default;
};

// The type-specific headers of spec 9.3, merged into one structure the way OPNET's union is.
struct Pdu {
    PduHeader header{};

    // IIH (LAN and point-to-point) and ISH
    Id source_id{};
    Level circuit_type = Level::L1L2;
    std::uint32_t holding_time = 0;
    std::uint32_t priority = 0;
    Id lan_id{};              // LAN IIH
    std::uint8_t circuit_id = 0;  // P2P IIH

    // LSP
    Id lsp_id{};
    std::uint32_t remaining_life = 0;  // always 0: never computed (preamble fact 3)
    std::uint32_t sequence_num = 0;
    std::uint16_t lsp_bit_fields = 0;
    IpSupport ip_support = IpSupport::None;  // cache of what the LSP's MT TLV says

    // CSNP
    Id start_lsp_id{};
    Id end_lsp_id{};

    std::vector<Tlv> tlvs;  // in the order the model appends them (tail insertion)

    // The modelled length in bytes: the header length plus `len + 2` per TLV.
    std::size_t pdu_len = 0;

    // ---- local state, not wire content (spec 9.3) ---------------------------------------------
    // Per-interface SRM ("send this LSP out of that interface") and SSN ("acknowledge it with a
    // PSNP") bit arrays. Local to the database copy; never encoded.
    std::vector<bool> srm;
    std::vector<bool> ssn;

    Level level() const { return level_of(header.pdu_type); }
    PduType type() const { return header.pdu_type; }

    // Appends a TLV at the tail and grows `pdu_len` by `len + 2` (spec 9.2).
    void append(TlvType type, TlvValue value);
    const Tlv* find(TlvType type) const;
    Tlv* find_mut(TlvType type);
    std::size_t tlv_count(TlvType type) const;

    // The flag arrays, sized to the node's interface count.
    void flags_resize(std::size_t num_interfaces);
    bool flag(LspFlag f, std::size_t intf_index) const;
    void flag_set(LspFlag f, std::size_t intf_index);
    void flag_clear(LspFlag f, std::size_t intf_index);
    void flag_set_all(LspFlag f);
    void flag_clear_all(LspFlag f);

    std::string to_text() const;  // one-line diagnostic rendering
};

// The per-type header length in bytes for a system-id length of `sys_id_len` (spec 9.2). The
// PSNP row deliberately uses the LSP constant, as the model does.
std::size_t header_length(PduType type, std::size_t sys_id_len);

// Creates a PDU with its header filled in and `pdu_len == header_len` (spec 9.2's
// `isis_pdu_header_create`). An ISH is created with `max_area_addrs == 0`, as the model does.
Pdu pdu_create(PduType type, std::size_t sys_id_len, std::uint8_t max_area_addrs);

// `isis_pdu_header_check` (spec 9.2): zero `id_length` reads as 6 and zero `max_area_addrs` as
// 3; level-2 PDUs and ISHs skip the max-area-addresses check.
bool header_check(const PduHeader& h, std::size_t system_id_len, std::uint8_t max_area_addrs);

// Compares two LSP headers the way `isis_system_lsp_hdr_compare` does: by sequence number.
int lsp_seq_compare(const Pdu& a, const Pdu& b);

// ---- serialisation ----------------------------------------------------------------------------
// Our own encoding of the whole PDU, used as the packet's payload bytes. Round-trips exactly,
// except for the local SRM/SSN arrays, which are not wire content.
std::vector<std::uint8_t> encode(const Pdu& pdu);
std::optional<Pdu> decode(const std::vector<std::uint8_t>& bytes);
// The common header alone, for the packet's fixed 8-byte `Header` field.
std::vector<std::uint8_t> encode_header(const PduHeader& h);
std::optional<PduHeader> decode_header(const std::vector<std::uint8_t>& bytes);

}  // namespace netlab::isis
