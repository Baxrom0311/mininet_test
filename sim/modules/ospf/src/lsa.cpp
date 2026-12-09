#include "netlab/ospf/lsa.hpp"

#include <cstring>
#include <utility>

namespace netlab::ospf {

namespace {

void put_u8(std::vector<std::byte>& out, std::uint8_t v) { out.push_back(static_cast<std::byte>(v)); }

void put_u16(std::vector<std::byte>& out, std::uint16_t v) {
    put_u8(out, static_cast<std::uint8_t>(v >> 8));
    put_u8(out, static_cast<std::uint8_t>(v & 0xFFu));
}

void put_u32(std::vector<std::byte>& out, std::uint32_t v) {
    put_u16(out, static_cast<std::uint16_t>(v >> 16));
    put_u16(out, static_cast<std::uint16_t>(v & 0xFFFFu));
}

void put_i32(std::vector<std::byte>& out, std::int32_t v) { put_u32(out, static_cast<std::uint32_t>(v)); }

void put_dbl(std::vector<std::byte>& out, double v) {
    std::uint64_t bits = 0;
    static_assert(sizeof(bits) == sizeof(v));
    std::memcpy(&bits, &v, sizeof(bits));
    put_u32(out, static_cast<std::uint32_t>(bits >> 32));
    put_u32(out, static_cast<std::uint32_t>(bits & 0xFFFFFFFFu));
}

void put_str(std::vector<std::byte>& out, const std::string& s) {
    const auto n = static_cast<std::uint16_t>(s.size() > 0xFFFFu ? 0xFFFFu : s.size());
    put_u16(out, n);
    for (std::uint16_t i = 0; i < n; ++i) put_u8(out, static_cast<std::uint8_t>(s[i]));
}

struct Reader {
    const std::vector<std::byte>* b;
    std::size_t pos = 0;
    bool bad = false;

    bool left(std::size_t n) const { return !bad && pos + n <= b->size(); }
    std::uint8_t u8() {
        if (!left(1)) {
            bad = true;
            return 0;
        }
        return static_cast<std::uint8_t>((*b)[pos++]);
    }
    std::uint16_t u16() {
        const std::uint16_t hi = u8();
        const std::uint16_t lo = u8();
        return static_cast<std::uint16_t>((hi << 8) | lo);
    }
    std::uint32_t u32() {
        const std::uint32_t hi = u16();
        const std::uint32_t lo = u16();
        return (hi << 16) | lo;
    }
    std::int32_t i32() { return static_cast<std::int32_t>(u32()); }
    double dbl() {
        const std::uint64_t hi = u32();
        const std::uint64_t lo = u32();
        const std::uint64_t bits = (hi << 32) | lo;
        double v = 0;
        std::memcpy(&v, &bits, sizeof(v));
        return v;
    }
    std::string str() {
        const std::uint16_t n = u16();
        if (!left(n)) {
            bad = true;
            return {};
        }
        std::string s;
        s.resize(n);
        for (std::uint16_t i = 0; i < n; ++i) s[i] = static_cast<char>(static_cast<std::uint8_t>((*b)[pos++]));
        return s;
    }
    bool done() const { return pos >= b->size(); }
};

void encode_header_into(std::vector<std::byte>& out, const LsaHeader& h) {
    put_i32(out, h.age);
    put_u8(out, static_cast<std::uint8_t>(h.type));
    put_u32(out, h.link_state_id.value());
    put_u32(out, h.router_id.value());
    put_i32(out, h.sequence_num);
    put_u16(out, h.checksum);
    put_u16(out, static_cast<std::uint16_t>(h.num_retrans > 0xFFFFu ? 0xFFFFu : h.num_retrans));
}

LsaHeader decode_header_from(Reader& r) {
    LsaHeader h;
    h.age = r.i32();
    const std::uint8_t t = r.u8();
    h.type = static_cast<LsaType>(t);
    h.link_state_id = Ipv4Address{r.u32()};
    h.router_id = Ipv4Address{r.u32()};
    h.sequence_num = r.i32();
    h.checksum = r.u16();
    h.num_retrans = r.u16();
    if (!lsa_type_valid_v2(t)) r.bad = true;
    return h;
}

void encode_body_into(std::vector<std::byte>& out, const Lsa& l) {
    switch (l.header.type) {
        case LsaType::RouterLinks: {
            put_i32(out, l.router.router_options);
            put_u32(out, static_cast<std::uint32_t>(l.router.links.size()));
            for (const RouterLink& k : l.router.links) {
                put_u32(out, k.link_id.value());
                put_u32(out, k.link_data.value());
                put_u8(out, static_cast<std::uint8_t>(k.link_type));
                put_i32(out, k.link_cost);
                put_u8(out, k.mpls.has_value() ? 1u : 0u);
                if (k.mpls) {
                    put_dbl(out, k.mpls->link_bandwidth);
                    put_dbl(out, k.mpls->link_delay);
                    put_str(out, k.mpls->link_name);
                    put_i32(out, k.mpls->supported_resource_class);
                    put_i32(out, k.mpls->iface_mpls_status);
                }
            }
            break;
        }
        case LsaType::NetworkLinks: {
            put_u32(out, l.network.network_mask.value());
            put_u32(out, static_cast<std::uint32_t>(l.network.router_list.size()));
            for (const Ipv4Address& a : l.network.router_list) put_u32(out, a.value());
            break;
        }
        case LsaType::NetworkSummaryLinks:
        case LsaType::AsbrSummaryLinks: {
            put_u32(out, l.summary.network_mask.value());
            put_i32(out, l.summary.network_cost);
            break;
        }
        case LsaType::AsExternalLinks: {
            put_u32(out, l.external.network_mask.value());
            put_i32(out, l.external.network_cost);
            put_u8(out, static_cast<std::uint8_t>(l.external.type));
            put_u32(out, l.external.forwarding_address.value());
            put_u32(out, l.external.area_id.value());
            break;
        }
    }
}

void decode_body_from(Reader& r, Lsa& l) {
    switch (l.header.type) {
        case LsaType::RouterLinks: {
            l.router.router_options = r.i32();
            const std::uint32_t n = r.u32();
            if (n > 100000u) {
                r.bad = true;
                return;
            }
            l.router.links.reserve(n);
            for (std::uint32_t i = 0; i < n && !r.bad; ++i) {
                RouterLink k;
                k.link_id = Ipv4Address{r.u32()};
                k.link_data = Ipv4Address{r.u32()};
                k.link_type = static_cast<RouterLinkType>(r.u8());
                k.link_cost = r.i32();
                if (r.u8() != 0) {
                    LsaMplsInfo m;
                    m.link_bandwidth = r.dbl();
                    m.link_delay = r.dbl();
                    m.link_name = r.str();
                    m.supported_resource_class = r.i32();
                    m.iface_mpls_status = r.i32();
                    k.mpls = m;
                }
                l.router.links.push_back(std::move(k));
            }
            break;
        }
        case LsaType::NetworkLinks: {
            l.network.network_mask = Ipv4Address{r.u32()};
            const std::uint32_t n = r.u32();
            if (n > 100000u) {
                r.bad = true;
                return;
            }
            l.network.router_list.reserve(n);
            for (std::uint32_t i = 0; i < n && !r.bad; ++i) l.network.router_list.push_back(Ipv4Address{r.u32()});
            break;
        }
        case LsaType::NetworkSummaryLinks:
        case LsaType::AsbrSummaryLinks: {
            l.summary.network_mask = Ipv4Address{r.u32()};
            l.summary.network_cost = r.i32();
            break;
        }
        case LsaType::AsExternalLinks: {
            l.external.network_mask = Ipv4Address{r.u32()};
            l.external.network_cost = r.i32();
            l.external.type = static_cast<ExternalMetricType>(r.u8());
            l.external.forwarding_address = Ipv4Address{r.u32()};
            l.external.area_id = Ipv4Address{r.u32()};
            break;
        }
    }
}

}  // namespace

std::uint64_t Lsa::body_bytes() const {
    switch (header.type) {
        case LsaType::RouterLinks: return 4 + 12 * static_cast<std::uint64_t>(router.links.size());
        case LsaType::NetworkLinks: return 4 + 4 * static_cast<std::uint64_t>(network.router_list.size());
        case LsaType::NetworkSummaryLinks:
        case LsaType::AsbrSummaryLinks: return 8;
        case LsaType::AsExternalLinks: return 16;
    }
    return 0;
}

int lsa_compare(const LsaHeader& a, const LsaHeader& b) {
    if (a.sequence_num > b.sequence_num) return 1;
    if (a.sequence_num < b.sequence_num) return -1;
    if (a.age == b.age) return 0;
    if (a.age == kMaxAge) return 1;
    if (b.age == kMaxAge) return -1;
    if ((a.age - b.age) > kMaxAgeDiff) return -1;
    if ((b.age - a.age) > kMaxAgeDiff) return 1;
    return 0;
}

LsaHeader lsa_header_create(LsaType type, Ipv4Address orig_router_id, Ipv4Address link_state_id, std::int32_t seq) {
    LsaHeader h;
    h.age = 0;
    h.type = type;
    h.link_state_id = link_state_id;
    h.router_id = orig_router_id;
    h.sequence_num = seq;
    h.checksum = 0;
    h.num_retrans = 0;
    return h;
}

std::vector<std::byte> encode_lsa_header(const LsaHeader& h) {
    std::vector<std::byte> out;
    out.reserve(kEncodedHeaderBytes);
    encode_header_into(out, h);
    return out;
}

std::vector<std::byte> encode_lsa(const Lsa& lsa) {
    std::vector<std::byte> out;
    encode_header_into(out, lsa.header);
    encode_body_into(out, lsa);
    return out;
}

std::vector<std::byte> encode_lsa_headers(const std::vector<LsaHeader>& hs) {
    std::vector<std::byte> out;
    out.reserve(hs.size() * kEncodedHeaderBytes);
    for (const LsaHeader& h : hs) encode_header_into(out, h);
    return out;
}

std::vector<std::byte> encode_lsas(const std::vector<Lsa>& lsas) {
    std::vector<std::byte> out;
    for (const Lsa& l : lsas) {
        encode_header_into(out, l.header);
        encode_body_into(out, l);
    }
    return out;
}

std::optional<std::vector<LsaHeader>> decode_lsa_headers(const std::vector<std::byte>& bytes) {
    Reader r{&bytes};
    std::vector<LsaHeader> out;
    while (!r.done()) {
        LsaHeader h = decode_header_from(r);
        if (r.bad) return std::nullopt;
        out.push_back(h);
    }
    return out;
}

std::optional<std::vector<Lsa>> decode_lsas(const std::vector<std::byte>& bytes) {
    Reader r{&bytes};
    std::vector<Lsa> out;
    while (!r.done()) {
        Lsa l;
        l.header = decode_header_from(r);
        if (r.bad) return std::nullopt;
        decode_body_from(r, l);
        if (r.bad) return std::nullopt;
        out.push_back(std::move(l));
    }
    return out;
}

Lsa lsa_copy(const Lsa& l) { return l; }

}  // namespace netlab::ospf
