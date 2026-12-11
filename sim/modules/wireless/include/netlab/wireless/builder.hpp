#pragma once
// Builder for wireless node models, and `wlan_mac_interface`, the thin layer between a higher
// layer and the MAC.
//
// The module graph and the wiring are the reference's own WLAN station node model (MEASURED,
// fact 6): a MAC with a radio transmitter and a radio receiver, the transmitter's
// `radio transmitter.busy` wired to the MAC's input statistic 1 and the receiver's
// `radio receiver.received power (W)` to input statistic 0, plus a mac-interface module above
// the MAC. The medium module this implementation needs has no counterpart in the reference (its
// kernel does that work), and it is the one addition the builder makes.
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/process/module.hpp"
#include "netlab/wireless/antenna.hpp"
#include "netlab/wireless/constants.hpp"
#include "netlab/wireless/mac.hpp"
#include "netlab/wireless/medium.hpp"

namespace netlab::wireless {

using process::ObjId;

// `wlan_mac_interface`: attaches the `wlan_mac_request` ICI (dest_addr, protocol_type,
// type_of_service) to everything coming down from the higher layer and passes everything coming
// up straight through. Attribute `Destination Address` (-1 = broadcast).
class WlanMacInterface final : public Process {
public:
    static const FsmDef& table();
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override;

private:
    void init_enter();
    void idle_exit();

    ObjId self_ = process::kInvalidObjId;
    std::int64_t dest_ = kBroadcastAddr;
    std::int32_t protocol_ = -1;
    std::int32_t tos_ = 0;
};

struct StationOptions {
    std::int64_t address = kUnsetAddr;         // -2 = derive from the module id
    std::int64_t bss_id = kBssidNotUsed;       // -1 = ad-hoc
    bool access_point = false;
    PhyType phy = PhyType::DsssLong;
    double data_rate_bps = 1'000'000.0;
    int channel = 1;                           // 802.11b channel number
    double transmit_power_w = kDefaultTransmitPowerW;
    double rx_power_threshold_dbm = kDefaultRxPowerThresholdDbm;
    double noise_figure = 1.0;
    double ecc_threshold = 0.0;                // highest tolerated fraction of bit errors
    std::string modulation{stages::kDefaultModulation};
    std::int64_t rts_threshold_octets = kDefaultRtsThresholdOctets;
    std::int64_t frag_threshold_octets = kDefaultFragThresholdOctets;
    int short_retry_limit = kDefaultShortRetryLimit;
    int long_retry_limit = kDefaultLongRetryLimit;
    std::uint64_t buffer_bits = 0;             // 0 = unlimited
    SimTime beacon_interval = kDefaultBeaconInterval;

    Position position{};
    Trajectory trajectory{};
    std::optional<AntennaMount> antenna{};

    // When set, a `simple_source` + `wlan_mac_interface` + `Sink` stack is built above the MAC.
    bool with_traffic_stack = true;
    std::int64_t traffic_destination = kBroadcastAddr;
    std::string interarrival = "constant (1.0)";
    std::string packet_size = "constant (1024)";
    double start_time = 1.0;
    double stop_time = -1.0;                   // -1 = never
    // When `with_traffic_stack` is false and this is non-empty, the named model is created above
    // the MAC instead (its stream 0 goes to the mac interface, the MAC's upward stream returns).
    std::string higher_model;
};

struct StationNode {
    ObjId node = process::kInvalidObjId;
    ObjId mac = process::kInvalidObjId;
    ObjId mac_if = process::kInvalidObjId;
    ObjId tx = process::kInvalidObjId;
    ObjId rx = process::kInvalidObjId;
    ObjId source = process::kInvalidObjId;
    ObjId sink = process::kInvalidObjId;
    std::size_t tx_radio = 0;
    std::size_t rx_radio = 0;
};

class WlanBuilder {
public:
    // Registers the wireless formats and process models in `net`, installs `shared` and creates
    // the medium module in `medium_partition`.
    WlanBuilder(process::Network& net, WirelessShared& shared,
                kernel::PartitionId medium_partition = 0);

    // A station, an access point (opt.access_point) or an ad-hoc station (opt.bss_id == -1).
    //
    // IMPORTANT: every radio node must share the medium's partition. The reason is netmodel's
    // and it is the same one: a radio's propagation delay varies with mobility and its receiver
    // group is global, so there is no lookahead a partition boundary could be given. The builder
    // therefore ignores any other partition and puts the node with the medium; `partition_used()`
    // reports what it did.
    StationNode add_station(const std::string& name, const StationOptions& opt = {});

    // Mounts an antenna on an already built station's transmitter and receiver.
    void set_antenna(const StationNode& s, AntennaMount a);

    process::Network& network() { return *net_; }
    WirelessShared& shared() { return *shared_; }
    ObjId medium() const { return medium_; }
    kernel::PartitionId partition_used() const { return partition_; }

private:
    process::Network* net_;
    WirelessShared* shared_;
    ObjId medium_ = process::kInvalidObjId;
    kernel::PartitionId partition_ = 0;
    int station_counter_ = 0;
};

// Registers every wireless process model and the packet / ICI formats (idempotent).
void register_models(process::Network& net);

}  // namespace netlab::wireless
