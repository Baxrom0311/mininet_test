#pragma once
// Shared scaffolding for the wireless tests.
#include <memory>
#include <string>
#include <vector>

#include "netlab/process/models.hpp"
#include "netlab/wireless/builder.hpp"
#include "netlab/wireless/mac.hpp"
#include "netlab/wireless/medium.hpp"

namespace netlab::wireless::test {

// A process::Network with the wireless models registered, its shared state and its builder, all
// kept alive together. The shared state MUST outlive the network, because every model holds a
// pointer into it for the length of the run.
struct Scenario {
    std::unique_ptr<WirelessShared> shared;
    std::unique_ptr<process::Network> net;
    std::unique_ptr<WlanBuilder> builder;

    explicit Scenario(std::uint64_t seed = 1, std::uint32_t partitions = 1, std::uint32_t threads = 1);

    process::Network& n() { return *net; }
    WlanBuilder& b() { return *builder; }
    WirelessShared& s() { return *shared; }

    WlanMac* mac_of(const StationNode& st);
    RadioReceiver* rx_of(const StationNode& st);
    RadioTransmitter* tx_of(const StationNode& st);
    const process::Process* process_of(ObjId module) const;
    std::uint64_t sink_received(const StationNode& st) const;
    // Sum of the samples of a local statistic of a module (0 when it has none).
    double stat_sum(ObjId module, std::string_view name) const;
    std::size_t stat_count(ObjId module, std::string_view name) const;
    std::vector<double> stat_values(ObjId module, std::string_view name) const;
    std::vector<double> global_values(std::string_view name) const;
};

// A straight-line trajectory from `from` to `to`, arriving at `arrive`.
Trajectory straight_line(Position to, SimTime arrive);

}  // namespace netlab::wireless::test
