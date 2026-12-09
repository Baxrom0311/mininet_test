#pragma once
// Packet formats of the IP multicast layer (spec 6) plus typed views of the two messages.
//
// Mapping notes (the same convention `sim/modules/ip` uses: declared field widths follow the
// real header where one exists and NEVER determine a packet's size, which is always set
// explicitly):
//
//  * `ip_igmp` is 64 bits (8 bytes), the RFC 2236 size. `max resp time` is 8 bits on the wire,
//    but OPNET's own router writes a value in milliseconds into it (1000 on the group-specific
//    query path, spec 11.4 / 12.3) and OPNET's integer field accessors do not truncate, so the
//    stored value needs 32 bits. The message's size is set explicitly to `kIgmpMsgBits`.
//  * `ip_pim_sm` declares the four 32-bit header fields with their real widths, so a freshly
//    created packet measures 32 bits exactly (spec 6.5). The per-type body is a structure field
//    of declared size 0 in OPNET; our packet module has no structure fields, so `message` is a
//    zero-width pseudo field holding a handle into `PimBodyStore` and the body costs no bits,
//    exactly as OPNET's does. The encapsulated data packet of a Register travels in the
//    `data pkt` packet field and does cost its own bits.
//  * A control message is carried by an `ip_dgram_v4` whose own size is `ip::kIpv4HeaderBits`
//    and whose payload is the control packet, so the datagram's total size is
//    160 + (the size the sender computed), which is what OPNET's `original_size` records.
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string_view>
#include <variant>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/ip/formats.hpp"
#include "netlab/ip/types.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/packet/format.hpp"
#include "netlab/packet/packet.hpp"
#include "netlab/process/types.hpp"
#include "netlab/multicast/types.hpp"

namespace netlab::multicast {

namespace fmt_name {
inline constexpr std::string_view igmp = "ip_igmp";
inline constexpr std::string_view pim_sm = "ip_pim_sm";
}  // namespace fmt_name

// ---- ip_igmp (spec 6.1) ----------------------------------------------------------------------
// The declared wire layout, for documentation and for acceptance test 1.
inline constexpr std::uint64_t kIgmpTypeBits = 8;
inline constexpr std::uint64_t kIgmpMaxRespBits = 8;
inline constexpr std::uint64_t kIgmpChecksumBits = 16;
inline constexpr std::uint64_t kIgmpGroupBits = 32;
inline constexpr std::uint64_t kIgmpMsgBits =
    kIgmpTypeBits + kIgmpMaxRespBits + kIgmpChecksumBits + kIgmpGroupBits;  // 64

struct IgmpMsg {
    IgmpType type = IgmpType::Invalid;
    // Maximum response time in TENTHS of a second, as the field is defined. The router writes
    // `Query Response Time` in seconds and the group process writes `Last Member Query Interval`
    // in milliseconds; both are OPNET defects we reproduce (spec 11.4, 12.3, 26.2i).
    std::int32_t max_resp_time = 0;
    // Never written and never read by any model code (spec 6.1); kept so the format matches.
    std::uint32_t checksum = 0;
    netaddr::Ipv4Address group{};

    // A query with a non-zero group address is group-specific (spec 6.1).
    bool is_query() const { return type == IgmpType::MembershipQuery; }
    bool is_group_specific_query() const { return is_query() && !group.is_unspecified(); }
    bool is_general_query() const { return is_query() && group.is_unspecified(); }
    // Maximum response time in seconds, as the host reads it (spec 10.5).
    double max_resp_seconds() const { return static_cast<double>(max_resp_time) / 10.0; }
};

bool is_igmp(const packet::Packet& pk);
std::optional<IgmpMsg> igmp_get(const packet::Packet& pk);
bool igmp_set(packet::Packet& pk, const IgmpMsg& m);

// ---- ip_pim_sm (spec 6.3, 6.4) ---------------------------------------------------------------
inline constexpr std::uint64_t kPimHeaderBits = 32;  // ver 4 + type 4 + reserved 8 + checksum 16
inline constexpr std::int32_t kPimVersion = 2;

// The Hello body: ONE option triple, never a list. The only option ever carried is the holdtime
// (option type 1, length 2 bytes). No generation id, no DR priority, no LAN prune delay.
struct HelloBody {
    std::int32_t option_type = 1;
    std::int32_t option_len = 2;  // bytes
    double option_value = 0;      // the holdtime in seconds, or kInfiniteHoldtime
};
inline constexpr std::uint64_t kHelloBodyBits = 16 + 16 + 32;  // spec 16.1: 96 bits in total

struct RegisterBody {
    bool border_bit = false;
    bool null_bit = false;  // never set: there is no Null-Register (spec 19.5)
};
inline constexpr std::uint64_t kRegisterBodyBits = 1 + 1 + 30;  // spec 19.5

struct RegisterStopBody {
    netaddr::Ipv4Address grp_addr{};
    netaddr::Ipv4Address src_addr{};
};
inline constexpr std::uint64_t kRegisterStopBodyBits = 32 + 32;  // spec 6.5: 96 bits in total

// One source record of a Join/Prune group set (spec 6.4). `src_addr` is the RP's address when
// `wc_bit` is set. There is no mask length and no source count encoded in bits.
struct JoinPruneSource {
    netaddr::Ipv4Address src_addr{};
    bool wc_bit = false;
    bool rpt_bit = false;
    bool operator==(const JoinPruneSource&) const = default;
};

struct JoinPruneGroup {
    netaddr::Ipv4Address grp_addr{};
    std::vector<JoinPruneSource> join;
    std::vector<JoinPruneSource> prune;
};

struct JoinPruneBody {
    netaddr::Ipv4Address upstream_neighbor_addr{};
    std::int32_t upstream_neighbor_intf = kIfaceUndef;  // local bookkeeping, not on the wire
    double hold_time = 0;                               // seconds, or kInfiniteHoldtime
    std::vector<JoinPruneGroup> groups;

    std::size_t num_grps() const { return groups.size(); }
};

// Simulated size of a Join/Prune (spec 18.6): the PIM header, the encoded upstream neighbour
// address, reserved + group count + holdtime, then per group set the encoded group address plus
// the two source counts, plus one encoded source address per record.
std::uint64_t join_prune_bits(const JoinPruneBody& b);

using PimBody = std::variant<std::monostate, HelloBody, RegisterBody, RegisterStopBody, JoinPruneBody>;

struct PimHeader {
    std::int32_t ver = kPimVersion;
    PimType type = PimType::Invalid;
    std::int32_t reserved = 0;
    std::uint32_t checksum = 0;  // never written and never read (spec 6.3)
};

// The body store (spec 6.4): OPNET carries the per-type body in a structure field holding a
// pointer. A `packet::Value` cannot own a typed structure, so the packet carries a handle and
// the bodies live here, shared and immutable. Handles are `(module objid << 32) | counter` with
// a per-module counter, so a handle never depends on the thread or partition count, and they
// are never compared, ordered or written to a result -- only looked up.
//
// Lifetime (correction 29.12). One control datagram is copied once per receiver -- IP multicast
// rides Ethernet BROADCAST (spec 5.2), so every station on a segment gets a copy -- and every
// copy carries the SAME handle, because `op_pk_copy` copies the field value. A receiver must
// therefore never destroy the entry: doing so empties the message for every other station on the
// segment. Instead each sending module keeps a bounded ring of its most recent handles and
// evicts the oldest once it holds more than `kMaxLiveBodiesPerModule`, which is orders of
// magnitude more than the control messages one module can have in flight. A body that no
// receiver ever reads (a Hello reaching a host, a Register dropped on the way) is reclaimed by
// that eviction rather than leaking for the whole run, and `clear()` frees everything between
// runs. A reader holds a `shared_ptr`, so an eviction can never pull a body out from under it.
class PimBodyStore {
public:
    // Per sending module. One module's in-flight control messages are bounded by its interface
    // count times the messages of one Join/Prune period, plus one Register per data packet in
    // transit; 1024 is far above any of that and costs a few tens of kilobytes.
    static constexpr std::size_t kMaxLiveBodiesPerModule = 1024;

    static PimBodyStore& instance();

    std::uint64_t put(process::ObjId module, PimBody body);
    std::shared_ptr<const PimBody> get(std::uint64_t handle) const;
    // Drops one body. Only the sender may do this, and only for a message it has not sent (it is
    // what `pim_body_set` calls when it replaces the body of a packet it is still building).
    void release(std::uint64_t handle);
    // Drops every stored body (between runs). Handle counters are NOT reset, so a handle is
    // never reused inside one process.
    void clear();
    std::size_t size() const;

private:
    mutable std::mutex mu_;
    std::map<std::uint64_t, std::shared_ptr<const PimBody>> bodies_;
    std::map<process::ObjId, std::uint64_t> counters_;
    // The eviction ring of each sending module, oldest handle first.
    std::map<process::ObjId, std::deque<std::uint64_t>> live_;
};

bool is_pim(const packet::Packet& pk);
// A fresh `ip_pim_sm` packet with `ver` = 2 and the given type. Its own size is 32 bits.
packet::Packet pim_create(packet::PacketIdGenerator& ids, SimTime now, const packet::FormatRegistry& reg, PimType type);
std::optional<PimHeader> pim_header_get(const packet::Packet& pk);
bool pim_header_set(packet::Packet& pk, const PimHeader& h);
// Attaches a body (replacing and releasing any previous one) and returns its handle.
std::uint64_t pim_body_set(packet::Packet& pk, process::ObjId module, PimBody body);
std::shared_ptr<const PimBody> pim_body_get(const packet::Packet& pk);
// The `data pkt` field of a Register.
bool pim_data_pkt_set(packet::Packet& pk, const packet::Packet& inner);
std::optional<packet::Packet> pim_data_pkt_get(const packet::Packet& pk);
bool pim_has_data_pkt(const packet::Packet& pk);

// ---- datagram construction (spec 6.2, 19.9) --------------------------------------------------
// The IP datagram that carries a control message. `payload_bits` is the size the sender computed
// for the control message; the datagram's own size is the 20-byte IPv4 header, so its total size
// is 160 + payload_bits and `original_size` records exactly that.
struct DgramSpec {
    netaddr::Ipv4Address dest{};
    std::int32_t protocol = ip::proto::igmp;
    std::int32_t ttl = kPimControlTtl;
    std::uint32_t tos = kPimTos;
    std::uint64_t payload_bits = kIgmpMsgBits;
};
std::optional<packet::Packet> build_dgram(packet::PacketIdGenerator& ids, SimTime now,
                                          const packet::FormatRegistry& reg, const DgramSpec& spec,
                                          packet::Packet payload);

// Registers `ip_igmp` and `ip_pim_sm` (and, idempotently, the IP formats the two protocols use).
void register_formats(packet::FormatRegistry& reg);

}  // namespace netlab::multicast
