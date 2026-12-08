#pragma once
// Node / link / transceiver object model and the simulation engine binding it to the kernel.
// Behaviour spec: sim/docs/netmodel.md.
//
// Threading: every node is one kernel module and lives in one partition; its mutable state is only
// touched by its own handler. Node positions, trajectories and transceiver attributes are immutable
// during a run and may be read from any partition (radio stages need the receiver's geometry).
#include <cstdint>
#include <expected>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/kernel/simulation.hpp"
#include "netlab/netmodel/geometry.hpp"
#include "netlab/netmodel/pipeline.hpp"
#include "netlab/netmodel/statistics.hpp"
#include "netlab/packet/packet.hpp"
#include "netlab/rng/generator.hpp"

namespace netlab::netmodel {

struct Error {
    std::string message;
};
template <class T>
using Result = std::expected<T, Error>;

enum class Medium : std::uint8_t { PointToPoint = 0, Bus, Radio };
enum class ModuleKind : std::uint8_t { Processor = 0, Queue, Transmitter, Receiver };

std::string_view to_string(Medium m) noexcept;

// ---- process API ----------------------------------------------------------------------------
struct ProcessEvent {
    enum class Kind : std::uint8_t { Begin, Stream, Stat, Self, End };
    Kind kind = Kind::Begin;
    std::uint32_t index = 0;   // Stream: input stream index; Stat: input statistic index
    packet::Packet packet;     // Stream only
    double value = 0.0;        // Stat only
    std::uint64_t code = 0;    // Self only
};

class Network;
struct NodeState;
struct ModuleState;

class ProcessContext {
public:
    SimTime now() const noexcept;
    NodeId node() const noexcept;
    ModuleIndex module() const noexcept;
    const std::string& node_name() const noexcept;
    Position position() const noexcept;  // of the node at now()

    // Put a packet on output stream `out` (arrives after the stream delay plus `extra`).
    void send(packet::Packet pk, std::uint32_t out, SimTime extra = {});
    // Update a local output statistic (statistic-wire source / results).
    void stat_write(std::string_view stat, double value);
    double stat_input(std::uint32_t index) const noexcept;  // current value of an input statistic
    void schedule_self(SimTime delay, std::uint64_t code);
    packet::Packet new_packet(std::uint64_t size_bits, std::shared_ptr<const packet::Format> fmt = nullptr);
    rng::Rng& rng() noexcept;
    Network& network() noexcept { return *net_; }

private:
    friend class Network;
    friend struct NodeState;
    ProcessContext(Network& n, NodeState& node, ModuleState& m, kernel::Context& c)
        : net_(&n), node_(&node), mod_(&m), ctx_(&c) {}
    Network* net_;
    NodeState* node_;
    ModuleState* mod_;
    kernel::Context* ctx_;
};

using ProcessFn = std::function<void(ProcessContext&, const ProcessEvent&)>;

// ---- configuration --------------------------------------------------------------------------
struct TxChannelConfig {
    double data_rate_bps = 1024.0;
    std::string packet_formats = "all formatted,unformatted";
    double pk_capacity = 1000.0;
    double bit_capacity = std::numeric_limits<double>::infinity();
    // radio only
    double bandwidth_khz = 10.0;
    double min_frequency_mhz = 30.0;
    double power_w = 100.0;
    std::optional<double> spreading_code;
};

struct RxChannelConfig {
    double data_rate_bps = 1024.0;
    std::string packet_formats = "all formatted,unformatted";
    // radio only
    double bandwidth_khz = 10.0;
    double min_frequency_mhz = 30.0;
    std::optional<double> processing_gain_db;
    std::optional<double> spreading_code;
};

struct TransmitterConfig {
    Medium medium = Medium::PointToPoint;
    std::vector<TxChannelConfig> channels{TxChannelConfig{}};
    std::string modulation = "bpsk";                   // radio
    RadioTxPipeline radio = default_radio_tx_pipeline();  // radio
};

struct ReceiverConfig {
    Medium medium = Medium::PointToPoint;
    std::vector<RxChannelConfig> channels{RxChannelConfig{}};
    double ecc_threshold = 0.0;
    double noise_figure = 1.0;                         // radio
    std::string modulation = "bpsk";                   // radio
    RadioRxPipeline radio = default_radio_rx_pipeline();  // radio
};

struct StatWireTriggers {
    bool rising_edge = true;
    bool falling_edge = true;
    bool repeated_value = false;
    bool zero_crossing = false;
    std::optional<double> low_threshold;
    std::optional<double> high_threshold;
};

struct LinkEnd {
    NodeId node = 0;
    std::optional<ModuleIndex> tx;  // transmitter module at this end (absent: no traffic from here)
    std::optional<ModuleIndex> rx;
};

struct PtpLinkConfig {
    std::string name;
    LinkEnd a, b;
    std::optional<double> data_rate_bps;  // when set, overrides channel 0 of the attached transceivers
    SimTime delay;                        // propagation delay (ignored when distance_based)
    bool distance_based = false;
    double propagation_speed = kSpeedOfLight;
    double ber = 0.0;
    std::uint32_t channel_count = 1;
    std::string packet_formats = "all formatted,unformatted";
    PtpPipeline pipeline = default_ptp_pipeline();
};

struct BusConfig {
    std::string name;
    std::optional<double> data_rate_bps;
    double delay_s_per_m = 0.0;
    double ber = 0.0;
    std::uint32_t channel_count = 1;
    std::string packet_formats = "all formatted,unformatted";
    BusPipeline pipeline = default_bus_pipeline();
};

struct TapConfig {
    NodeId node = 0;
    std::optional<ModuleIndex> tx;
    std::optional<ModuleIndex> rx;
    double position_m = 0.0;
};

struct RunOptions {
    std::uint32_t partitions = 1;
    std::uint32_t threads = 1;
    std::uint64_t seed = 0;
    std::vector<kernel::PartitionId> assignment;  // per node; empty = assign_partitions()
};

// ---- network --------------------------------------------------------------------------------
class Network {
public:
    Network();
    ~Network();
    Network(const Network&) = delete;
    Network& operator=(const Network&) = delete;

    // Building (before start()).
    NodeId add_node(std::string name, Position pos = {});
    ModuleIndex add_processor(NodeId node, std::string name, ProcessFn fn = nullptr);
    ModuleIndex add_queue(NodeId node, std::string name, ProcessFn fn = nullptr);
    ModuleIndex add_transmitter(NodeId node, std::string name, TransmitterConfig cfg);
    ModuleIndex add_receiver(NodeId node, std::string name, ReceiverConfig cfg);
    Result<void> add_stream(NodeId node, ModuleIndex src, std::uint32_t src_index, ModuleIndex dst,
                            std::uint32_t dst_index, SimTime delay = {});
    // src_stat: a process statistic name, or "<kind>.<statistic>" optionally prefixed "channel [i].".
    Result<void> add_statwire(NodeId node, ModuleIndex src, std::string src_stat, ModuleIndex dst,
                              std::uint32_t dst_index, StatWireTriggers triggers = {});
    Result<LinkId> add_ptp_link(PtpLinkConfig cfg);
    Result<LinkId> add_bus(BusConfig cfg);
    Result<void> add_tap(LinkId bus, TapConfig tap);
    void set_process(NodeId node, ModuleIndex module, ProcessFn fn);
    void set_trajectory(NodeId node, Trajectory t);
    void set_node_enabled(NodeId node, bool enabled);
    // Promise that no radio tx/rx pair ever gets closer than this (enables cross-partition radio).
    void set_radio_min_distance(double metres);
    ModulationRegistry& modulations();

    // Introspection.
    std::uint32_t node_count() const noexcept;
    const std::string& node_name(NodeId n) const;
    std::optional<NodeId> find_node(std::string_view name) const noexcept;
    std::optional<ModuleIndex> find_module(NodeId n, std::string_view name) const noexcept;
    ModuleKind module_kind(NodeId n, ModuleIndex m) const;
    Medium module_medium(NodeId n, ModuleIndex m) const;
    const TransmitterConfig& transmitter(NodeId n, ModuleIndex m) const;
    const ReceiverConfig& receiver(NodeId n, ModuleIndex m) const;
    Position position(NodeId n, SimTime t) const noexcept;
    std::uint32_t link_count() const noexcept;
    // Resolved propagation delay (lookahead) of a ptp link; distance based is resolved at start().
    SimTime ptp_link_delay(LinkId l) const;
    // Zero-lookahead constraints and link edges (for assign_partitions).
    std::vector<std::pair<NodeId, NodeId>> link_edges() const;
    std::vector<std::pair<NodeId, NodeId>> zero_lookahead_pairs() const;
    Statistics& stats() noexcept;
    const Statistics& stats() const noexcept;
    static std::string channel_owner(std::string_view node, std::string_view module, ChannelIndex ch);

    // Running.
    Result<void> start(RunOptions opts);
    Result<void> run_until(SimTime t);   // runs every event with time <= t, then merges statistics
    SimTime now() const noexcept;
    const std::vector<kernel::PartitionId>& assignment() const noexcept;
    std::uint64_t events_executed() const noexcept;
    // First error raised inside a handler (e.g. a custom propdel stage violating lookahead).
    const std::optional<Error>& first_error() const noexcept;
    results::Result<void> write_results(results::RunWriter& w) const;

    // Internal (engine state); not part of the stable API.
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Standard statistic names (spec section 7).
std::vector<std::string_view> transmitter_channel_statistics();
std::vector<std::string_view> receiver_channel_statistics(Medium m);

}  // namespace netlab::netmodel
