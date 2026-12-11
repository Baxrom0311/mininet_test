#pragma once
// Builder for ATM node models (sim/docs/atm.md section 10): switches, attached hosts and the
// links between them, assembled on a process::Network so a scenario is a few lines of code.
//
// What an "ATM link" is in this tree: a pair of packet streams carrying the propagation delay.
// The transmission delay is NOT the stream's - it is charged by the sending port, which is a
// server clocking one 53-octet cell at a time at the port's data rate. That is the same split
// the Ethernet module uses, and it is what lets a port's queue build up.
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "netlab/atm/processes.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/process/module.hpp"

namespace netlab::atm {

using process::ObjId;

inline constexpr double kRateOc3 = 155.52e6;   // STS-3c / STM-1
inline constexpr double kRateOc12 = 622.08e6;  // STS-12c / STM-4
inline constexpr double kRateDs3 = 44.736e6;

// One ATM port of a built node: the module plus the stream indices its link uses.
struct AtmPort {
    ObjId node = process::kInvalidObjId;
    ObjId module = process::kInvalidObjId;
    PortId port = kNoPort;
    int in_strm = -1;
    int out_strm = -1;
};

struct SwitchNode {
    ObjId node = process::kInvalidObjId;
    ObjId module = process::kInvalidObjId;
    std::vector<AtmPort> ports;
};

struct HostNode {
    ObjId node = process::kInvalidObjId;
    ObjId module = process::kInvalidObjId;  // the atm_uni module
    AtmPort port;
    // Streams the higher layer attaches to: it sends on `to_atm_strm` of its own module and
    // receives what the AAL delivers on `from_atm_strm`.
    int higher_in_strm = 0;
    int higher_out_strm = 0;
};

struct SwitchOptions {
    double rate_bps = kRateOc3;
    std::uint32_t buffer_cells = 1000;
    ServiceScheme scheme = ServiceScheme::RoundRobin;
    DiscardThresholds thresholds{};
    SwitchDelays delays{};
};

struct HostOptions {
    double rate_bps = kRateOc3;
    std::uint32_t buffer_cells = 1000;
    ServiceScheme scheme = ServiceScheme::RoundRobin;
    DiscardThresholds thresholds{};
    SimTime reassembly_timeout = SimTime::from_seconds(600.0);
};

// One hop of a permanent virtual circuit: the switch it crosses and the VPI/VCI on each side.
struct PvcHop {
    const SwitchNode* sw = nullptr;
    PortId in_port = kNoPort;
    PortId out_port = kNoPort;
    std::uint32_t in_vpi = 0, in_vci = kFirstUserVci;
    std::uint32_t out_vpi = 0, out_vci = kFirstUserVci;
    bool vp_switched = false;
};

class AtmBuilder {
public:
    explicit AtmBuilder(process::Network& net);

    SwitchNode add_switch(const std::string& name, int ports, const SwitchOptions& opt = {},
                          kernel::PartitionId partition = 0);
    HostNode add_host(const std::string& name, const HostOptions& opt = {}, kernel::PartitionId partition = 0);

    // The same ATM-attached host, but on a node that already exists - a node that already
    // carries an IP stack, for instance, so that IP can run over the ATM cloud.
    HostNode attach_host(process::ObjId node, const HostOptions& opt = {});

    // Duplex attachment: a.out -> b.in and b.out -> a.in, both with `delay`.
    //
    // Returns false when the kernel refused either direction, and the commonest reason is a
    // partition boundary: the conservative kernel rejects a cross-partition stream whose delay is
    // not strictly positive, because it would have no lookahead to work with. The result used to
    // be discarded here, so a zero-delay link between two nodes that a higher partition count had
    // put in different partitions left the two ports unconnected - every cell on that link
    // vanished, and the scenario's answers changed with the partition count without a word.
    // A caller that cannot handle false should connect with a positive delay.
    [[nodiscard]] bool connect(const AtmPort& a, const AtmPort& b, SimTime delay);

    // Adds a cross-connect to a switch. Returns the connection reference it was given.
    std::int32_t add_cross_connect(SwitchNode& sw, PortId in_port, std::uint32_t in_vpi, std::uint32_t in_vci,
                                   PortId out_port, std::uint32_t out_vpi, std::uint32_t out_vci,
                                   ServiceCategory category, const TrafficDescriptor& contract = {},
                                   const UpcPolicy* policy = nullptr, bool vp_switched = false,
                                   std::uint32_t weight = 1);

    // Adds an outgoing connection to a host, and the matching terminating VC on the far host.
    std::int32_t add_host_connection(HostNode& host, std::uint32_t vpi, std::uint32_t vci, ServiceCategory category,
                                     netaddr::Ipv4Address next_hop = {}, bool is_default = false,
                                     const TrafficDescriptor& contract = {}, std::uint32_t weight = 1);
    void add_host_termination(HostNode& host, std::uint32_t vpi, std::uint32_t vci,
                              ServiceCategory category = ServiceCategory::Ubr);

    // The next hop a host's n-th outgoing connection serves. This is the whole of address
    // resolution for IP over ATM here: a static table, as the reference's example model has.
    // Naming a next hop also stops the connection being the host's default.
    bool set_host_connection_next_hop(HostNode& host, std::size_t index, netaddr::Ipv4Address next_hop);
    // Drop an SDU whose next hop no connection serves, instead of using the first one.
    void set_host_strict_mapping(HostNode& host, bool strict);
    // Makes a host's n-th connection the one an SDU with no matching next hop uses, and the
    // only one: a host has at most one default.
    bool set_host_connection_default(HostNode& host, std::size_t index);

    // The setup accumulated for a host so far, before commit(). Null when the host is unknown.
    const HostSetup* host_setup(const HostNode& host) const;

    // Builds a whole PVC from `src` to `dst` through `hops`, in one call: the two host ends and
    // every cross-connect in between. The hops must be given in the direction src -> dst.
    //
    // The reverse direction is NOT created: a PVC is one-directional here, and a scenario that
    // wants two-way traffic calls this twice. Saying so is the point - a bidirectional PVC built
    // behind the caller's back is exactly the kind of thing that makes a loss figure wrong.
    bool add_pvc(HostNode& src, HostNode& dst, const std::vector<PvcHop>& hops, ServiceCategory category,
                 const TrafficDescriptor& contract = {}, const UpcPolicy* policy = nullptr,
                 std::uint32_t weight = 1);

    // Pushes every accumulated setup into the registries. Call once, after the topology and all
    // the connections are in place and before the first run.
    void commit();

    process::Network& network() { return net_; }

private:
    std::int32_t next_ref() { return ++conn_ref_; }

    process::Network& net_;
    std::int32_t conn_ref_ = 0;
    std::map<ObjId, SwitchSetup> switch_setups_;
    std::map<ObjId, HostSetup> host_setups_;
};

}  // namespace netlab::atm
