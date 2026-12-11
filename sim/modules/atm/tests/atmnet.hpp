#pragma once
// A small ATM scenario built from the builder, used by the end-to-end, queueing-protection and
// determinism tests: one or more hosts, a chain of switches, and a textbook source and sink on
// each host.
//
//   src.gen (simple_source) -> src.aal5 (atm_uni) -> [switch chain] -> dst.aal5 -> dst.sink
//
// Everything about the run is a function of the configuration and the seed, so the same
// configuration must give bit-identical results for any partition count and any thread count.
#include <cstdio>
#include <string>
#include <vector>

#include "netlab/atm/builder.hpp"
#include "netlab/process/models.hpp"
#include "netlab/process/module.hpp"

namespace netlab::atm::testing {

struct Flow {
    std::string name = "f";
    ServiceCategory category = ServiceCategory::Ubr;
    double interarrival = 0.01;  // seconds between SDUs
    std::uint32_t sdu_bits = 4096;
    double start = 0.0;
    double stop = -1.0;  // the source's "Stop Time"; -1 means "Infinity"

    std::uint32_t vpi = 1;
    std::uint32_t vci = kFirstUserVci;
    TrafficDescriptor contract{};
    std::uint32_t weight = 1;
};

struct ScenarioConfig {
    std::uint64_t seed = 1;
    std::uint32_t partitions = 1;
    std::uint32_t threads = 1;
    int switches = 1;
    double horizon = 2.0;  // seconds
    double link_rate = kRateOc3;
    double switch_rate = kRateOc3;
    std::uint32_t switch_buffer_cells = 500;
    ServiceScheme scheme = ServiceScheme::RoundRobin;
    DiscardThresholds thresholds{};
    SimTime link_delay = SimTime::from_us(100);
    // Charged by every switch in the chain, per lookup kind.
    SwitchDelays delays{};
    std::vector<Flow> flows{Flow{}};
};

struct FlowResult {
    std::string name;
    std::uint64_t sdus_sent = 0;
    std::uint64_t sdus_delivered = 0;
    std::uint64_t cells_sent = 0;
    std::uint64_t cells_received = 0;
    std::uint64_t reassembly_errors = 0;
    std::vector<process::Sample> sink_delays;
    std::vector<process::Sample> cell_delays;
};

struct ScenarioResult {
    std::vector<FlowResult> flows;
    // The destination's per-class cell delay and cell delay variation series.
    std::array<std::vector<process::Sample>, kServiceCategoryCount> class_cell_delay{};
    std::array<std::vector<process::Sample>, kServiceCategoryCount> class_cell_cdv{};
    // Cells still sitting in a switch queue when the run ended, per switch.
    std::vector<std::uint32_t> switch_backlog;
    // Per switch, per port.
    std::vector<std::vector<AtmSwitch::PortCounters>> switch_ports;
    std::array<double, kServiceCategoryCount> clr{};
    // The global series of the four ATM-group statistics, which the reference registers both
    // local and global under the same name.
    std::vector<process::Sample> global_cell_delay;
    std::vector<process::Sample> global_cell_cdv;
    std::vector<process::Sample> global_aal5_delay;
    std::vector<process::Sample> global_aal5_dv;
    std::size_t errors = 0;
    std::uint64_t late_cancels = 0;

    // A compact, exact signature of everything observable, for the determinism test.
    std::string signature() const;
};

ScenarioResult run_scenario(const ScenarioConfig& cfg);

}  // namespace netlab::atm::testing
