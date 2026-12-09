#pragma once
// The IP interface table (spec 3.1): one record per physical interface, then the logical ones
// (loopback first). The index into this table ("interface table index") is the handle used
// everywhere else: in the routing record, in route port info and in the QoS data array.
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "netlab/netaddr/ipv4.hpp"
#include "netlab/ip/types.hpp"

namespace netlab::ip {

// One configured address range of an interface.
struct AddressRange {
    netaddr::Ipv4Address addr{};
    netaddr::Ipv4Prefix prefix{};
    bool contains(netaddr::Ipv4Address a) const { return prefix.contains(a); }
    bool is_subnet_broadcast(netaddr::Ipv4Address a) const {
        return prefix.length() < 31 && a == prefix.broadcast();
    }
};

// Per-interface QoS configuration (spec 16.5). `scheme == None` means the interface has no
// `ip_output_iface` child and packets go straight down.
struct IfaceQos {
    QueueScheme scheme = QueueScheme::None;
    std::string profile;                             // profile name in the QoS database
    std::uint64_t buffer_size = 1000000;   // `Buffer Size`, bytes: the limit of enqueue check 1
    // `Hold Queue Capacity`.`Outbound`, in PACKETS; negative = inherit the buffer pool's limit,
    // i.e. use the profile's `Aggregate Queue Limit` (spec correction 20.30).
    std::int64_t hold_queue_capacity = -1;
    // `Reserved Bandwidth Type` (Relative | Absolute) and `Maximum Reserved Bandwidth`: a
    // PERCENTAGE of the link rate when Relative, bits/s when Absolute. A value of 0 or less is
    // the attribute's "N/A", which means the whole link bandwidth.
    BandwidthType reserved_bandwidth_type = BandwidthType::Relative;
    double max_reserved_bandwidth = -1.0;
};

struct Iface {
    std::string name = "IF0";
    AddressRange primary{};
    std::vector<AddressRange> secondary;
    bool has_address = false;        // false for "No IP Address" and unnumbered interfaces
    bool unnumbered = false;
    std::uint32_t mtu = 1500;
    IfaceStatus status = IfaceStatus::Active;
    IfaceType type = IfaceType::Dumb;
    LowerLayer lower = LowerLayer::Unspecified;
    std::int32_t addr_index = 0;     // row in `Interface Information` = the record's major port
    // Row of `Interface Information` this record was built from, or -1 for a logical interface.
    // Rows with an unusable address contribute no record, so the table index and the row index
    // part company and anything read from the configuration later must use this.
    std::int32_t config_row = -1;
    std::int32_t out_strm = kPortNumInvalid;
    std::int32_t in_strm = kPortNumInvalid;
    bool link_up = true;             // link `condition`; no link => up
    double link_bandwidth = 0;       // bps, 0 = unknown
    double load_bps = 0;
    double reliability = 1.0;
    std::uint32_t routing_protocols = 0;  // `Routing Protocol(s)` bits, see rte_proto_bit
    IfaceQos qos{};
    std::int32_t slot_index = kIfaceInvalid;

    bool is_logical() const { return in_strm == kPortNumInvalid && out_strm == kPortNumInvalid; }
    bool is_loopback() const { return status == IfaceStatus::Loopback; }
    // An interface that may carry traffic right now.
    bool usable() const { return status == IfaceStatus::Active && link_up; }
    // PPP/SLIP links carry one 56-bit header per datagram or fragment (spec 10.3).
    bool adds_ppp_header() const { return lower == LowerLayer::Ppp; }
};

class IfaceTable {
public:
    std::int32_t add(Iface i);
    std::size_t size() const { return ifaces_.size(); }
    bool empty() const { return ifaces_.empty(); }
    Iface& at(std::int32_t index) { return ifaces_[static_cast<std::size_t>(index)]; }
    const Iface& at(std::int32_t index) const { return ifaces_[static_cast<std::size_t>(index)]; }
    bool valid(std::int32_t index) const {
        return index >= 0 && static_cast<std::size_t>(index) < ifaces_.size();
    }
    const std::vector<Iface>& all() const { return ifaces_; }
    std::vector<Iface>& all() { return ifaces_; }

    // Index of the first loopback interface, or kIfaceInvalid. A node without one is not
    // IPv4-active (spec 3.2).
    std::int32_t first_loopback() const { return first_loopback_; }

    // The interface whose input/output stream is `strm`, or kIfaceInvalid.
    std::int32_t by_in_stream(std::int32_t strm) const;
    std::int32_t by_out_stream(std::int32_t strm) const;
    // The interface whose address (primary or secondary) equals `a`, or kIfaceInvalid.
    std::int32_t by_address(netaddr::Ipv4Address a) const;
    // The first interface with an address and not Shutdown one of whose ranges contains `a`, or
    // kIfaceInvalid. Loopback interfaces are considered last so that a real interface wins.
    // A failed link does NOT hide an interface here: the real model never consults the link
    // state when it resolves a next hop or an on-link destination (`link_status` is read only
    // where the connected routes are inserted), and a failed link loses the datagram in its
    // own transmission pipeline instead (deviation 20.25).
    std::int32_t containing(netaddr::Ipv4Address a) const;
    // The range of interface `index` that contains `a`, if any.
    const AddressRange* range_containing(std::int32_t index, netaddr::Ipv4Address a) const;
    // True when `a` is one of the node's own interface addresses.
    bool is_local_address(netaddr::Ipv4Address a) const { return by_address(a) != kIfaceInvalid; }
    // True when `a` is the subnet broadcast of one of the node's ranges.
    bool is_local_subnet_broadcast(netaddr::Ipv4Address a) const;

private:
    std::vector<Iface> ifaces_;
    std::int32_t first_loopback_ = kIfaceInvalid;
};

}  // namespace netlab::ip
