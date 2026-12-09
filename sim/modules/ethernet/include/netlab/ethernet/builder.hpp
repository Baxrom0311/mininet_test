#pragma once
// Builder for Ethernet node models: stations, hubs, switches/bridges and the links between them.
// It assembles the module graphs and the stream/statwire wiring of the studied node models
// (`ethernet_station_adv`, `ethernet<N>_hub_adv`, `ethernet<N>_switch_adv`) on a
// process::Network, so a scenario is written in a few lines.
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/ethernet/constants.hpp"
#include "netlab/ethernet/shared.hpp"
#include "netlab/process/module.hpp"

namespace netlab::ethernet {

using process::ObjId;

struct LinkSpec {
    double rate = kRate100M;
    SimTime delay{};           // propagation delay of the link
    double ber = 0;            // Ethernet links default to an error-free channel
    double ecc_threshold = 0;
};

// One duplex attachment point: the transmitter/receiver pair of a node.
struct Port {
    ObjId node = process::kInvalidObjId;
    ObjId tx = process::kInvalidObjId;
    ObjId rx = process::kInvalidObjId;
    ObjId mac = process::kInvalidObjId;  // the MAC behind the port (kInvalidObjId for a hub port)
};

struct StationNode {
    ObjId node = process::kInvalidObjId;
    ObjId mac = process::kInvalidObjId;
    ObjId mac_if = process::kInvalidObjId;
    ObjId source = process::kInvalidObjId;
    ObjId sink = process::kInvalidObjId;
    Port port;
};

struct HubNode {
    ObjId node = process::kInvalidObjId;
    ObjId hub = process::kInvalidObjId;
    std::vector<Port> ports;
};

struct BusNode {
    ObjId node = process::kInvalidObjId;
    ObjId medium = process::kInvalidObjId;
    int taps = 0;
};

// A coax station: MAC, bus transceivers and the deference process.
struct CoaxStation {
    ObjId node = process::kInvalidObjId;
    ObjId mac = process::kInvalidObjId;
    ObjId defer = process::kInvalidObjId;
    ObjId tx = process::kInvalidObjId;
    ObjId rx = process::kInvalidObjId;
    ObjId mac_if = process::kInvalidObjId;
    ObjId source = process::kInvalidObjId;
    ObjId sink = process::kInvalidObjId;
};

struct SwitchNode {
    ObjId node = process::kInvalidObjId;
    ObjId dispatch = process::kInvalidObjId;
    std::vector<ObjId> macs;
    std::vector<Port> ports;
};

struct StationOptions {
    bool full_duplex = true;
    bool promiscuous = false;
    std::int64_t address = kAutoAssignAddr;
    // When set, a `simple_source` + `ethernet_mac_interface` + `eth_sink_v2` stack is built on
    // top of the MAC; otherwise only the module named by `higher_model` is created (its stream 0
    // goes to the MAC and the MAC's higher-layer stream comes back to it).
    bool with_traffic_stack = true;
    std::string higher_model;  // used when with_traffic_stack is false ("" = no higher layer)
    std::string interarrival = "constant (1.0)";
    std::string packet_size = "constant (1024)";
    double start_time = 10.0;
};

// The switch node models of the studied library write `Fast Start Mode = Disabled` into the port
// rows P1..P(N-1) and leave P0 at the process model's default (`Default`, i.e. an edge port until
// a BPDU arrives). `fast_start` overrides that for *every* row; `std::nullopt` keeps the node
// model's own pattern.
struct SwitchOptions {
    std::optional<FastStart> fast_start{};
};

class EthBuilder {
public:
    // Registers the Ethernet packet/ICI formats and process models in `net` and installs `shared`.
    EthBuilder(process::Network& net, EthShared& shared);

    StationNode add_station(const std::string& name, const StationOptions& opt = {},
                            kernel::PartitionId partition = 0);
    HubNode add_hub(const std::string& name, int ports, kernel::PartitionId partition = 0);
    SwitchNode add_switch(const std::string& name, int ports, kernel::PartitionId partition = 0,
                          const SwitchOptions& opt = {});

    // A shared coax bus with `taps` tap positions (offsets in seconds from the bus origin are
    // set with `set_tap_offset`). The medium and all its stations must share a partition.
    BusNode add_bus(const std::string& name, int taps, double rate = kRate10M,
                    kernel::PartitionId partition = 0);
    void set_tap_offset(const BusNode& bus, int tap, SimTime offset);
    // A station tapped onto `bus` at `tap`.
    CoaxStation add_coax_station(const std::string& name, const BusNode& bus, int tap,
                                 const StationOptions& opt = {}, kernel::PartitionId partition = 0);

    // Duplex link between two ports: two streams with the propagation delay plus the channel
    // attributes both MACs read (data rate, delay, peer transceiver, ber, ecc threshold).
    void connect(const Port& a, const Port& b, const LinkSpec& spec);

    process::Network& network() { return *net_; }

private:
    Port add_transceivers(ObjId node, const std::string& prefix, int index);

    process::Network* net_;
    EthShared* shared_;
};

// Registers every Ethernet process model and the packet/ICI formats (idempotent).
void register_models(process::Network& net);

}  // namespace netlab::ethernet
