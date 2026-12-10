#pragma once
// Link-state advertisements: header, the five v2 bodies, the instance wrapper, the freshness
// comparison, the modelled sizes and a deterministic wire encoding (spec-ospf.md section 8).
//
// Ageing: the model does NOT age LSAs with time. `age` counts hops x TransmitDelay and
// `kMaxAge` is a flush marker only (spec 8.4). The checksum is stored and echoed, never
// computed (spec 8.5).
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/ospf/constants.hpp"

namespace netlab::ospf {

using netaddr::Ipv4Address;

// ---- header (spec 8.2) ------------------------------------------------------------------------
// Modelled as a flat 160 bits. `num_retrans` is the model's own bookkeeping and is not on the
// wire; `options` has no data member in the reference model, so we keep it out of the header too
// and carry the E bit in the packet's own options word, exactly as the model does.
struct LsaHeader {
    int age = 0;  // seconds; hop count x TransmitDelay
    LsaType type = LsaType::RouterLinks;
    Ipv4Address link_state_id{};
    Ipv4Address router_id{};  // advertising router
    std::int32_t sequence_num = 0;
    std::uint16_t checksum = 0;  // stored and echoed, never computed
    std::uint32_t num_retrans = 0;

    // Identity of an LSA: (type, Link State ID, Advertising Router).
    bool same_lsa(const LsaHeader& o) const {
        return type == o.type && link_state_id == o.link_state_id && router_id == o.router_id;
    }
    bool at_max_age() const { return age == kMaxAge; }
};

// ---- bodies (spec 8.7 - 8.10) -----------------------------------------------------------------

// Traffic-engineering extension of a router-LSA link entry (spec 8.7). It does not change the
// modelled 12 bytes per link.
struct LsaMplsInfo {
    double link_bandwidth = 0;
    double link_delay = 0;
    std::string link_name;
    std::int32_t supported_resource_class = 0;
    std::int32_t iface_mpls_status = 0;
};

struct RouterLink {
    Ipv4Address link_id{};
    Ipv4Address link_data{};
    RouterLinkType link_type = RouterLinkType::StubNet;
    int link_cost = 0;
    std::optional<LsaMplsInfo> mpls;  // set only on PointToPoint and TransitNet links
};

struct RouterLsa {
    int router_options = 0;  // router_lsa_flag bits
    std::vector<RouterLink> links;
};

struct NetworkLsa {
    Ipv4Address network_mask{};
    std::vector<Ipv4Address> router_list;  // Full neighbours in list order, own router id last
};

// Type 3 and type 4 share one body in the reference model.
struct SummaryLsa {
    Ipv4Address network_mask{};
    int network_cost = 0;
};

struct AsExternalLsa {
    Ipv4Address network_mask{};
    int network_cost = 0;
    ExternalMetricType type = ExternalMetricType::Type2;
    Ipv4Address forwarding_address{};
    // The model's own bookkeeping: which area this instance was installed in. It does not
    // contribute to the LS Update size.
    Ipv4Address area_id{};
};

// ---- instance wrapper (spec 8.11) -------------------------------------------------------------
struct Lsa {
    SimTime timestamp{};  // when this instance was installed
    LsaHeader header{};
    bool replace = false;      // slated for replacement: flooding skips it
    std::uint32_t rxmt_count = 0;  // how many neighbour retransmission lists hold it
    // Exactly one of the four is used, selected by header.type.
    RouterLsa router{};
    NetworkLsa network{};
    SummaryLsa summary{};
    AsExternalLsa external{};

    // Modelled body size in bytes (spec 7.5).
    std::uint64_t body_bytes() const;
    // Modelled size in bytes including the 20-byte header.
    std::uint64_t size_bytes() const { return body_bytes() + 20; }
    std::uint64_t size_bits() const { return size_bytes() * 8; }
};

using LsaPtr = std::unique_ptr<Lsa>;

// ---- freshness comparison (spec 8.6) ----------------------------------------------------------
// +1 when `a` is more recent, -1 when `b` is, 0 when both are the same instance. The checksum
// is never consulted and the sequence number is a signed int compared with plain </>.
int lsa_compare(const LsaHeader& a, const LsaHeader& b);

// ---- construction -----------------------------------------------------------------------------
// Header with age 0, checksum 0, num_retrans 0 and `seq` as the sequence number.
LsaHeader lsa_header_create(LsaType type, Ipv4Address orig_router_id, Ipv4Address link_state_id, std::int32_t seq);

// ---- wire encoding ----------------------------------------------------------------------------
// Our own compact, deterministic encoding, used to carry LSAs and LSA headers inside packets so
// that nothing about a result can depend on a pointer value and a packet survives a copy or a
// partition boundary. Big-endian, fixed-width, no padding. The *modelled* packet sizes are set
// separately (spec 7), so this encoding's length never reaches a statistic.
std::vector<std::byte> encode_lsa_header(const LsaHeader& h);
std::vector<std::byte> encode_lsa(const Lsa& lsa);
std::vector<std::byte> encode_lsa_headers(const std::vector<LsaHeader>& hs);
std::vector<std::byte> encode_lsas(const std::vector<Lsa>& lsas);
std::optional<std::vector<LsaHeader>> decode_lsa_headers(const std::vector<std::byte>& bytes);
std::optional<std::vector<Lsa>> decode_lsas(const std::vector<std::byte>& bytes);

// Bytes one encoded header / one encoded LSA occupies (for round-trip tests only).
inline constexpr std::size_t kEncodedHeaderBytes = 21;

// ---- accessors that mirror the reference macros (spec 2.3) -----------------------------------
inline bool lsa_router_abr(const Lsa& l) {
    return l.header.type == LsaType::RouterLinks && (l.router.router_options & router_lsa_flag::kAbr) != 0;
}
inline bool lsa_router_asbr(const Lsa& l) {
    return l.header.type == LsaType::RouterLinks && (l.router.router_options & router_lsa_flag::kAsbr) != 0;
}
inline bool lsa_router_virtual_endpoint(const Lsa& l) {
    return l.header.type == LsaType::RouterLinks &&
           (l.router.router_options & router_lsa_flag::kVirtualEndpoint) != 0;
}

// A deep copy of an instance (the database-summary list holds header copies; the flood path
// copies whole LSAs into packets).
Lsa lsa_copy(const Lsa& l);

}  // namespace netlab::ospf
