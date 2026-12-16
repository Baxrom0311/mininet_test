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
#include <utility>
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
    // Per-switch connection-lookup times. Zero by default, as the module's default is.
    SwitchDelays delays{};
    // The kernel's run-ahead cap, through process::NetworkConfig::end_lookahead. The process
    // module's default is zero, which makes the kernel run only SIMULTANEOUS events of different
    // partitions concurrently - so a multi-threaded run of this module overlaps almost nothing.
    // A positive value below the smallest cross-partition stream delay is what actually puts two
    // partitions to work at the same time, and therefore what actually tests determinism.
    SimTime end_lookahead{};
    std::vector<Flow> flows{Flow{}};
    // Attributes set on every switch module, and on every host module, after the scenario is
    // built and before the run. Used by the attribute-interface tests to drive a setting through
    // the published interface instead of through `SwitchOptions` / `HostOptions`.
    std::vector<std::pair<std::string, process::AttrValue>> switch_attrs;
    std::vector<std::pair<std::string, process::AttrValue>> host_attrs;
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
    // The same ratios, kept per switch instead of only for the last one: a signature that keeps
    // only the last switch's figures cannot see a difference in any earlier switch.
    std::vector<std::array<double, kServiceCategoryCount>> clr_per_switch;
    std::size_t errors = 0;
    // Streams the kernel refused while the scenario was being built. Anything but zero means the
    // topology is not the one the configuration asked for.
    std::size_t link_failures = 0;
    std::uint64_t late_cancels = 0;
    // Kernel counters. `events` is a property of the model and must not move with the partition
    // count, so it is in the signature; `windows` and `max_outbox` are properties of the
    // partitioning and are reported for the cost measurements instead.
    std::uint64_t events = 0;
    std::uint64_t windows = 0;
    std::uint64_t max_outbox = 0;

    // Every statistic series the module registered, as `owner|name|index` -> samples, in a
    // deterministic order. This is what makes "every statistic, not just the summary" true:
    // the hand-picked list in `signature()` left the eleven switch statistics out entirely.
    std::vector<std::pair<std::string, std::vector<process::Sample>>> all_stats;
    // Per-port, per-VC counters of every switch.
    std::vector<std::string> vc_counters;
    // Which partition each node ended up in, so a test can assert the spread rather than hope.
    std::vector<kernel::PartitionId> node_partitions;

    // A compact, exact signature of everything observable, for the determinism test.
    std::string signature() const;
    // The same, plus every statistic series of every module and every per-VC counter.
    std::string full_signature() const;
};

ScenarioResult run_scenario(const ScenarioConfig& cfg);

}  // namespace netlab::atm::testing
