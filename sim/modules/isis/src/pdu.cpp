#include "netlab/isis/pdu.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <format>

namespace netlab::isis {
namespace {

// The IS-Neighbours entry cost: `nbr_id_len + 5`, or `+ 55` when the entry carries a TE
// sub-TLV, which a generated LSP's IPv4 point-to-point entries always do (spec 9.4, 13.3).
std::size_t neighbor_entry_len(const SystemNeighbor& n) {
    return n.nbr_id.len() + (n.te ? 55u : 5u);
}

std::size_t mt_len(const MtInfo& mt) {
    switch (mt.ip_ver_support) {
        case IpSupport::None: return 0;
        case IpSupport::Ipv4:
        case IpSupport::Ipv6: return 2;
        case IpSupport::Both: return 4;
    }
    return 0;
}

}  // namespace

std::string_view to_string(TlvType t) {
    switch (t) {
        case TlvType::AreaAddresses: return "Area Addresses";
        case TlvType::IsNeighbors: return "IS Neighbors";
        case TlvType::IpIntReachability: return "IP Internal Reachability";
        case TlvType::IpExtReachability: return "IP External Reachability";
        case TlvType::IpIntfAddresses: return "IP Interface Addresses";
        case TlvType::LspEntries: return "LSP Entries";
        case TlvType::TeRid: return "TE Router ID";
        case TlvType::IihMt: return "IIH MT";
        case TlvType::LspMt: return "LSP MT";
        case TlvType::IsIpv6Neighbors: return "IS IPv6 Neighbors";
        case TlvType::ExtReachableIpv6: return "Ext Reachable IPv6";
        case TlvType::IntReachableIpv6: return "Int Reachable IPv6";
        case TlvType::IihIpv6IntfAddresses: return "IIH IPv6 Interface Addresses";
    }
    return "?";
}

int standard_code(TlvType t) {
    // Standards knowledge (ISO 10589, RFC 1195, RFC 5305/5308): the model itself carries none.
    switch (t) {
        case TlvType::AreaAddresses: return 1;
        case TlvType::IsNeighbors: return 2;
        case TlvType::IpIntReachability: return 128;
        case TlvType::IpExtReachability: return 130;
        case TlvType::IpIntfAddresses: return 132;
        case TlvType::LspEntries: return 9;
        case TlvType::TeRid: return 134;
        case TlvType::IihMt:
        case TlvType::LspMt: return 229;
        case TlvType::IsIpv6Neighbors: return 222;
        case TlvType::ExtReachableIpv6:
        case TlvType::IntReachableIpv6: return 236;
        case TlvType::IihIpv6IntfAddresses: return 232;
    }
    return -1;
}

std::size_t value_length(TlvType type, const TlvValue& value) {
    switch (type) {
        case TlvType::AreaAddresses: {
            std::size_t n = 0;
            if (const auto* v = std::get_if<std::vector<Id>>(&value)) {
                for (const Id& id : *v) n += id.len() + 1;
            }
            return n;
        }
        case TlvType::IsNeighbors:
        case TlvType::IsIpv6Neighbors: {
            // 1 for the virtual-link flag byte the model accounts for and never uses, plus the
            // entries, plus 2 for the MT id.
            std::size_t n = 1;
            if (const auto* v = std::get_if<std::vector<SystemNeighbor>>(&value)) {
                for (const SystemNeighbor& e : *v) n += neighbor_entry_len(e);
            }
            return n + 2;
        }
        case TlvType::IpIntReachability:
        case TlvType::IpExtReachability: {
            // `4 + prefix_length/8`, the division truncating, plus 2 for the MT id. For the
            // external TLV this is our own correction: OPNET routes it to the IP-internal
            // setter over a structure that is not layout-compatible with it, so the number it
            // produces is not well defined (spec 9.4, 23.3).
            std::size_t n = 0;
            if (const auto* v = std::get_if<std::vector<IpReach>>(&value)) {
                for (const IpReach& e : *v) n += 4 + e.prefix.length() / 8;
            }
            return n + 2;
        }
        case TlvType::IpIntfAddresses: {
            std::size_t n = 0;
            if (const auto* v = std::get_if<std::vector<netaddr::Ipv4Address>>(&value)) n = 4 * v->size();
            return n;
        }
        case TlvType::LspEntries: {
            std::size_t n = 0;
            if (const auto* v = std::get_if<std::vector<LspEntry>>(&value)) {
                for (const LspEntry& e : *v) n += kTlvLspEntriesLen + e.lsp_id.len();
            }
            return n;
        }
        case TlvType::TeRid: return 4;
        case TlvType::IihMt:
        case TlvType::LspMt: {
            if (const auto* v = std::get_if<MtInfo>(&value)) return mt_len(*v);
            return 0;
        }
        case TlvType::ExtReachableIpv6:
        case TlvType::IntReachableIpv6: {
            std::size_t n = 1;
            if (const auto* v = std::get_if<std::vector<Ipv6Reach>>(&value)) {
                for (const Ipv6Reach& e : *v) n += 6 + e.prefix.length();
            }
            return n;
        }
        case TlvType::IihIpv6IntfAddresses: return 18;  // 16-byte address + 2-byte MT id
    }
    return 0;
}

void Pdu::append(TlvType type, TlvValue value) {
    Tlv t;
    t.type = type;
    t.len = value_length(type, value);
    t.value = std::move(value);
    pdu_len += t.len + 2;
    tlvs.push_back(std::move(t));
}

const Tlv* Pdu::find(TlvType type) const {
    for (const Tlv& t : tlvs) {
        if (t.type == type) return &t;
    }
    return nullptr;
}

Tlv* Pdu::find_mut(TlvType type) {
    for (Tlv& t : tlvs) {
        if (t.type == type) return &t;
    }
    return nullptr;
}

std::size_t Pdu::tlv_count(TlvType type) const {
    std::size_t n = 0;
    for (const Tlv& t : tlvs) {
        if (t.type == type) ++n;
    }
    return n;
}

void Pdu::flags_resize(std::size_t num_interfaces) {
    srm.assign(num_interfaces, false);
    ssn.assign(num_interfaces, false);
}

bool Pdu::flag(LspFlag f, std::size_t intf_index) const {
    const std::vector<bool>& a = f == LspFlag::Srm ? srm : ssn;
    return intf_index < a.size() && a[intf_index];
}

void Pdu::flag_set(LspFlag f, std::size_t intf_index) {
    std::vector<bool>& a = f == LspFlag::Srm ? srm : ssn;
    if (intf_index < a.size()) a[intf_index] = true;
}

void Pdu::flag_clear(LspFlag f, std::size_t intf_index) {
    std::vector<bool>& a = f == LspFlag::Srm ? srm : ssn;
    if (intf_index < a.size()) a[intf_index] = false;
}

void Pdu::flag_set_all(LspFlag f) {
    std::vector<bool>& a = f == LspFlag::Srm ? srm : ssn;
    a.assign(a.size(), true);
}

void Pdu::flag_clear_all(LspFlag f) {
    std::vector<bool>& a = f == LspFlag::Srm ? srm : ssn;
    a.assign(a.size(), false);
}

std::string Pdu::to_text() const {
    std::string s = std::format("{} len={} hdr={} id_len={} maa={}", to_string(header.pdu_type), pdu_len,
                                header.header_len, header.id_length, header.max_area_addrs);
    if (is_lsp(header.pdu_type)) {
        s += std::format(" lsp_id={} seq={} life={} bits={:#x}", lsp_id.dotted(), sequence_num, remaining_life,
                         lsp_bit_fields);
    } else {
        s += std::format(" src={}", source_id.dotted());
    }
    if (is_lan_iih(header.pdu_type)) {
        s += std::format(" lan_id={} prio={} hold={}", lan_id.dotted(), priority, holding_time);
    }
    if (header.pdu_type == PduType::P2PIih) {
        s += std::format(" circuit={} hold={}", circuit_id, holding_time);
    }
    s += std::format(" tlvs={}", tlvs.size());
    return s;
}

std::size_t header_length(PduType type, std::size_t sys_id_len) {
    const std::size_t l = sys_id_len;
    switch (type) {
        case PduType::L1LanIih:
        case PduType::L2LanIih: return kPduLanIihHeaderLen + l + l;  // source id and LAN id
        case PduType::P2PIih: return kPduP2PIihHeaderLen + l;
        // The packet format adds its own fixed 8-byte `Header`, which the ISH row subtracts so
        // that the total still comes out right (spec 9.2).
        case PduType::P2PIsh: return kPduP2PIshHeaderLen + l - kPduHeaderLenBits / 8;
        case PduType::L1Lsp:
        case PduType::L2Lsp: return kPduLspHeaderLen + l;
        case PduType::L1Csnp:
        case PduType::L2Csnp: return kPduCsnpHeaderLen + l + l + l;
        // The model uses the LSP constant here, not ISISC_PDU_PSNP_HEADER_LEN: every PSNP is
        // 10 bytes larger than its declared header length (spec 9.2, 19.9).
        case PduType::L1Psnp:
        case PduType::L2Psnp: return kPduLspHeaderLen + l;
        case PduType::Invalid:
        case PduType::Max: return 0;
    }
    return 0;
}

Pdu pdu_create(PduType type, std::size_t sys_id_len, std::uint8_t max_area_addrs) {
    Pdu p;
    p.header.pdu_type = type;
    p.header.id_length = static_cast<std::uint8_t>(sys_id_len);
    // An ISH is created with max_area_addrs 0, which the header check then reads back as 3 and
    // which does not matter because an ISH skips that check (spec 9.3).
    p.header.max_area_addrs = type == PduType::P2PIsh ? 0 : max_area_addrs;
    p.header.header_len = static_cast<std::uint8_t>(header_length(type, sys_id_len));
    p.pdu_len = p.header.header_len;
    p.ip_support = IpSupport::None;  // what isis_pdu_lsp_create leaves (spec 14.1)
    return p;
}

bool header_check(const PduHeader& h, std::size_t system_id_len, std::uint8_t max_area_addrs) {
    std::size_t id_len = h.id_length;
    if (id_len == 0) id_len = 6;
    if (id_len != system_id_len) return false;
    std::uint8_t max_aa = h.max_area_addrs;
    if (max_aa == 0) max_aa = 3;
    const bool skip = h.pdu_type == PduType::P2PIsh || h.pdu_type == PduType::L2LanIih ||
                      h.pdu_type == PduType::L2Lsp || h.pdu_type == PduType::L2Csnp ||
                      h.pdu_type == PduType::L2Psnp;
    if (!skip && max_aa != max_area_addrs) return false;
    return true;
}

int lsp_seq_compare(const Pdu& a, const Pdu& b) {
    if (a.sequence_num == b.sequence_num) return 0;
    return a.sequence_num < b.sequence_num ? -1 : 1;
}

// ---- serialisation -----------------------------------------------------------------------------
namespace {

class Writer {
public:
    void u8(std::uint8_t v) { out.push_back(v); }
    void u16(std::uint16_t v) {
        out.push_back(static_cast<std::uint8_t>(v >> 8));
        out.push_back(static_cast<std::uint8_t>(v & 0xFF));
    }
    void u32(std::uint32_t v) {
        for (int s = 24; s >= 0; s -= 8) out.push_back(static_cast<std::uint8_t>((v >> s) & 0xFF));
    }
    void u64(std::uint64_t v) {
        for (int s = 56; s >= 0; s -= 8) out.push_back(static_cast<std::uint8_t>((v >> s) & 0xFF));
    }
    void dbl(double v) {
        std::uint64_t bits = 0;
        static_assert(sizeof(double) == sizeof(std::uint64_t));
        std::memcpy(&bits, &v, sizeof(bits));
        u64(bits);
    }
    void id(const Id& v) {
        u8(static_cast<std::uint8_t>(v.len()));
        for (std::size_t i = 0; i < v.len(); ++i) out.push_back(v.byte(i));
    }
    void v4(netaddr::Ipv4Address a) { u32(a.value()); }
    void p4(const netaddr::Ipv4Prefix& p) {
        u32(p.network().value());
        u8(static_cast<std::uint8_t>(p.length()));
    }
    void v6(const netaddr::Ipv6Address& a) {
        for (std::uint8_t b : a.bytes()) out.push_back(b);
    }
    void p6(const netaddr::Ipv6Prefix& p) {
        v6(p.network());
        u8(static_cast<std::uint8_t>(p.length()));
    }
    std::vector<std::uint8_t> out;
};

class Reader {
public:
    explicit Reader(const std::vector<std::uint8_t>& b) : b_(b) {}
    bool ok() const { return ok_; }
    bool done() const { return pos_ == b_.size(); }
    std::uint8_t u8() {
        if (pos_ >= b_.size()) {
            ok_ = false;
            return 0;
        }
        return b_[pos_++];
    }
    std::uint16_t u16() {
        const std::uint16_t hi = u8();
        const std::uint16_t lo = u8();
        return static_cast<std::uint16_t>((hi << 8) | lo);
    }
    std::uint32_t u32() {
        std::uint32_t v = 0;
        for (int i = 0; i < 4; ++i) v = (v << 8) | u8();
        return v;
    }
    std::uint64_t u64() {
        std::uint64_t v = 0;
        for (int i = 0; i < 8; ++i) v = (v << 8) | u8();
        return v;
    }
    double dbl() {
        const std::uint64_t bits = u64();
        double v = 0;
        std::memcpy(&v, &bits, sizeof(v));
        return v;
    }
    Id id() {
        const std::uint8_t n = u8();
        if (n > kIdCapacity) {
            ok_ = false;
            return Id{};
        }
        std::array<std::uint8_t, kIdCapacity> bytes{};
        for (std::uint8_t i = 0; i < n; ++i) bytes[i] = u8();
        return Id{bytes.data(), n};
    }
    netaddr::Ipv4Address v4() { return netaddr::Ipv4Address{u32()}; }
    netaddr::Ipv4Prefix p4() {
        const netaddr::Ipv4Address a = v4();
        const std::uint8_t len = u8();
        return netaddr::Ipv4Prefix{a, len > 32 ? 32u : static_cast<unsigned>(len)};
    }
    netaddr::Ipv6Address v6() {
        netaddr::Ipv6Address::Bytes bytes{};
        for (std::size_t i = 0; i < bytes.size(); ++i) bytes[i] = u8();
        return netaddr::Ipv6Address{bytes};
    }
    netaddr::Ipv6Prefix p6() {
        const netaddr::Ipv6Address a = v6();
        const std::uint8_t len = u8();
        return netaddr::Ipv6Prefix{a, len > 128 ? 128u : static_cast<unsigned>(len)};
    }
    // Guards a length prefix against a corrupt or truncated buffer.
    std::uint32_t count() {
        const std::uint32_t n = u32();
        if (n > b_.size()) {
            ok_ = false;
            return 0;
        }
        return n;
    }

private:
    const std::vector<std::uint8_t>& b_;
    std::size_t pos_ = 0;
    bool ok_ = true;
};

void write_tlv(Writer& w, const Tlv& t) {
    w.u8(static_cast<std::uint8_t>(t.type));
    w.u32(static_cast<std::uint32_t>(t.len));
    w.u8(static_cast<std::uint8_t>(t.value.index()));
    switch (t.value.index()) {
        case 0: break;
        case 1: {
            const auto& v = std::get<1>(t.value);
            w.u32(static_cast<std::uint32_t>(v.size()));
            for (const Id& id : v) w.id(id);
            break;
        }
        case 2: {
            const auto& v = std::get<2>(t.value);
            w.u32(static_cast<std::uint32_t>(v.size()));
            for (const SystemNeighbor& n : v) {
                w.id(n.nbr_id);
                w.u32(n.metric);
                w.v4(n.nbr_addr);
                w.v6(n.nbr_addr6);
                w.u32(static_cast<std::uint32_t>(n.intf_index));
                w.u8(n.te ? 1 : 0);
                if (n.te) {
                    w.u32(n.te->colour);
                    w.dbl(n.te->max_bandwidth);
                    w.dbl(n.te->max_reservable_bandwidth);
                    w.dbl(n.te->unreserved_bandwidth);
                    w.u32(n.te->te_metric);
                    w.dbl(n.te->link_delay);
                }
            }
            break;
        }
        case 3: {
            const auto& v = std::get<3>(t.value);
            w.u32(static_cast<std::uint32_t>(v.size()));
            for (const IpReach& e : v) {
                w.p4(e.prefix);
                w.u32(e.metric);
                w.u32(static_cast<std::uint32_t>(e.intf_index));
                w.u8(e.up_bit ? 1 : 0);
            }
            break;
        }
        case 4: {
            const auto& v = std::get<4>(t.value);
            w.u32(static_cast<std::uint32_t>(v.size()));
            for (const netaddr::Ipv4Address& a : v) w.v4(a);
            break;
        }
        case 5: {
            const auto& v = std::get<5>(t.value);
            w.u32(static_cast<std::uint32_t>(v.size()));
            for (const LspEntry& e : v) {
                w.id(e.lsp_id);
                w.u32(e.remaining_life);
                w.u32(e.sequence_num);
            }
            break;
        }
        case 6: w.v4(std::get<6>(t.value)); break;
        case 7: {
            const MtInfo& mt = std::get<7>(t.value);
            w.u8(raw(mt.ip_ver_support));
            w.u8(raw(mt.mt_attach_status));
            break;
        }
        case 8: {
            const auto& v = std::get<8>(t.value);
            w.u32(static_cast<std::uint32_t>(v.size()));
            for (const Ipv6Reach& e : v) {
                w.p6(e.prefix);
                w.u32(e.metric);
                w.u8(e.up_bit ? 1 : 0);
            }
            break;
        }
        case 9: w.v6(std::get<9>(t.value)); break;
        default: break;
    }
}

bool read_tlv(Reader& r, Tlv& t) {
    const std::uint8_t type = r.u8();
    if (type > static_cast<std::uint8_t>(TlvType::IihIpv6IntfAddresses)) return false;
    t.type = static_cast<TlvType>(type);
    t.len = r.u32();
    const std::uint8_t which = r.u8();
    switch (which) {
        case 0: t.value = std::monostate{}; break;
        case 1: {
            std::vector<Id> v;
            const std::uint32_t n = r.count();
            v.reserve(n);
            for (std::uint32_t i = 0; i < n && r.ok(); ++i) v.push_back(r.id());
            t.value = std::move(v);
            break;
        }
        case 2: {
            std::vector<SystemNeighbor> v;
            const std::uint32_t n = r.count();
            v.reserve(n);
            for (std::uint32_t i = 0; i < n && r.ok(); ++i) {
                SystemNeighbor e;
                e.nbr_id = r.id();
                e.metric = r.u32();
                e.nbr_addr = r.v4();
                e.nbr_addr6 = r.v6();
                e.intf_index = static_cast<std::int32_t>(r.u32());
                if (r.u8() != 0) {
                    TeSubTlv te;
                    te.colour = r.u32();
                    te.max_bandwidth = r.dbl();
                    te.max_reservable_bandwidth = r.dbl();
                    te.unreserved_bandwidth = r.dbl();
                    te.te_metric = r.u32();
                    te.link_delay = r.dbl();
                    e.te = te;
                }
                v.push_back(e);
            }
            t.value = std::move(v);
            break;
        }
        case 3: {
            std::vector<IpReach> v;
            const std::uint32_t n = r.count();
            v.reserve(n);
            for (std::uint32_t i = 0; i < n && r.ok(); ++i) {
                IpReach e;
                e.prefix = r.p4();
                e.metric = r.u32();
                e.intf_index = static_cast<std::int32_t>(r.u32());
                e.up_bit = r.u8() != 0;
                v.push_back(e);
            }
            t.value = std::move(v);
            break;
        }
        case 4: {
            std::vector<netaddr::Ipv4Address> v;
            const std::uint32_t n = r.count();
            v.reserve(n);
            for (std::uint32_t i = 0; i < n && r.ok(); ++i) v.push_back(r.v4());
            t.value = std::move(v);
            break;
        }
        case 5: {
            std::vector<LspEntry> v;
            const std::uint32_t n = r.count();
            v.reserve(n);
            for (std::uint32_t i = 0; i < n && r.ok(); ++i) {
                LspEntry e;
                e.lsp_id = r.id();
                e.remaining_life = r.u32();
                e.sequence_num = r.u32();
                v.push_back(e);
            }
            t.value = std::move(v);
            break;
        }
        case 6: t.value = r.v4(); break;
        case 7: {
            MtInfo mt;
            mt.ip_ver_support = static_cast<IpSupport>(r.u8() & 0x03);
            mt.mt_attach_status = static_cast<IpSupport>(r.u8() & 0x03);
            t.value = mt;
            break;
        }
        case 8: {
            std::vector<Ipv6Reach> v;
            const std::uint32_t n = r.count();
            v.reserve(n);
            for (std::uint32_t i = 0; i < n && r.ok(); ++i) {
                Ipv6Reach e;
                e.prefix = r.p6();
                e.metric = r.u32();
                e.up_bit = r.u8() != 0;
                v.push_back(e);
            }
            t.value = std::move(v);
            break;
        }
        case 9: t.value = r.v6(); break;
        default: return false;
    }
    return r.ok();
}

}  // namespace

std::vector<std::uint8_t> encode_header(const PduHeader& h) {
    Writer w;
    w.u8(h.header_len);
    w.u8(h.id_length);
    w.u8(static_cast<std::uint8_t>(static_cast<std::int8_t>(h.pdu_type)));
    w.u8(h.max_area_addrs);
    // The four further bytes the format accounts for as size only: protocol id, version /
    // protocol-id extension, version (2) and a reserved byte (spec 9.2).
    w.u8(0x83);  // the ISO 10589 protocol discriminator, carried for realism only
    w.u8(1);
    w.u8(1);
    w.u8(0);
    return std::move(w.out);
}

std::optional<PduHeader> decode_header(const std::vector<std::uint8_t>& bytes) {
    if (bytes.size() < 4) return std::nullopt;
    PduHeader h;
    h.header_len = bytes[0];
    h.id_length = bytes[1];
    const auto raw_type = static_cast<std::int8_t>(bytes[2]);
    if (raw_type < -1 || raw_type >= static_cast<std::int8_t>(PduType::Max)) return std::nullopt;
    h.pdu_type = static_cast<PduType>(raw_type);
    h.max_area_addrs = bytes[3];
    return h;
}

std::vector<std::uint8_t> encode(const Pdu& pdu) {
    Writer w;
    for (std::uint8_t b : encode_header(pdu.header)) w.u8(b);
    w.u32(static_cast<std::uint32_t>(pdu.pdu_len));
    w.id(pdu.source_id);
    w.u8(raw(pdu.circuit_type));
    w.u32(pdu.holding_time);
    w.u32(pdu.priority);
    w.id(pdu.lan_id);
    w.u8(pdu.circuit_id);
    w.id(pdu.lsp_id);
    w.u32(pdu.remaining_life);
    w.u32(pdu.sequence_num);
    w.u16(pdu.lsp_bit_fields);
    w.u8(raw(pdu.ip_support));
    w.id(pdu.start_lsp_id);
    w.id(pdu.end_lsp_id);
    w.u32(static_cast<std::uint32_t>(pdu.tlvs.size()));
    for (const Tlv& t : pdu.tlvs) write_tlv(w, t);
    return std::move(w.out);
}

std::optional<Pdu> decode(const std::vector<std::uint8_t>& bytes) {
    Reader r(bytes);
    std::vector<std::uint8_t> head;
    head.reserve(8);
    for (int i = 0; i < 8; ++i) head.push_back(r.u8());
    if (!r.ok()) return std::nullopt;
    const auto h = decode_header(head);
    if (!h) return std::nullopt;
    Pdu p;
    p.header = *h;
    p.pdu_len = r.u32();
    p.source_id = r.id();
    p.circuit_type = static_cast<Level>(r.u8() & 0x03);
    // Clamped to the 16-bit width ISO 10589 gives the field: the model keeps the value in an
    // `int` and never serialises it, so the bound is ours, and without it the hold timer's
    // SimTime arithmetic overflows (spec 24.21).
    p.holding_time = std::min<std::uint32_t>(r.u32(), kMaxHoldingTime);
    p.priority = r.u32();
    p.lan_id = r.id();
    p.circuit_id = r.u8();
    p.lsp_id = r.id();
    p.remaining_life = r.u32();
    p.sequence_num = r.u32();
    p.lsp_bit_fields = r.u16();
    p.ip_support = static_cast<IpSupport>(r.u8() & 0x03);
    p.start_lsp_id = r.id();
    p.end_lsp_id = r.id();
    const std::uint32_t n = r.count();
    p.tlvs.reserve(n);
    for (std::uint32_t i = 0; i < n; ++i) {
        Tlv t;
        if (!read_tlv(r, t)) return std::nullopt;
        p.tlvs.push_back(std::move(t));
    }
    if (!r.ok()) return std::nullopt;
    return p;
}

}  // namespace netlab::isis
