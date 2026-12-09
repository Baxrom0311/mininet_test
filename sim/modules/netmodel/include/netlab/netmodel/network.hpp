#pragma once
// Nodes (processors, transmitters, receivers, streams, statwires), links (point-to-point, bus,
// radio) and their binding to the kernel. See sim/docs/netmodel.md.
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/kernel/simulation.hpp"
#include "netlab/netmodel/common.hpp"
#include "netlab/netmodel/geometry.hpp"
#include "netlab/netmodel/pipeline.hpp"
#include "netlab/netmodel/statistics.hpp"
#include "netlab/packet/packet.hpp"
#include "netlab/results/writer.hpp"
#include "netlab/rng/generator.hpp"

namespace netlab::netmodel {

class Network;
struct NodeState;
struct ModuleState;

enum class ModuleType : std::uint8_t { Processor = 0, Transmitter, Receiver };

struct StreamSpec {
    ModuleIndex src = kNone;
    unsigned src_index = 0;
    ModuleIndex dst = kNone;
    unsigned dst_index = 0;
};

inline constexpr unsigned kAutoWireIndex = 0xFFFFFFFFu;

struct StatWireSpec {
    ModuleIndex src = kNone;
    std::string src_stat;  // local statistic written by the source module
    ModuleIndex dst = kNone;
    unsigned dst_index = kAutoWireIndex;  // wire index reported to the destination (auto: number of wires already entering dst)
    std::string dst_stat;                 // informational name of the destination input statistic
};

// One end of a point-to-point link or one bus tap. tx/rx may be kNone (simplex / receive-only).
struct Endpoint {
    NodeIndex node = kNone;
    ModuleIndex tx = kNone;
    ModuleIndex rx = kNone;
};

struct TraceRecord {
    SimTime time;
    NodeIndex node = kNone;
    std::uint64_t seq = 0;  // per-node order
    std::string what;
    packet::PacketId packet = 0;
};

// Given to ProcessBehaviour::setup before the run (single-threaded): statistic registration.
class ModuleSetup {
public:
    // Node-level statistic, owner "<node>.<module>". Values written with ModuleContext::stat_write
    // under the same name are recorded into it.
    Statistic& stat(std::string name, StatKind kind);
    const std::string& node_name() const;
    const std::string& module_name() const;
    NodeIndex node() const;
    ModuleIndex module() const;

private:
    friend class Network;
    ModuleSetup(Network& n, NodeIndex node, ModuleIndex module) : net_(&n), node_(node), module_(module) {}
    Network* net_;
    NodeIndex node_;
    ModuleIndex module_;
};

// Given to ProcessBehaviour callbacks. Valid only for the duration of the call.
class ModuleContext {
public:
    SimTime now() const;
    NodeIndex node() const { return node_; }
    ModuleIndex module() const { return module_; }
    const std::string& node_name() const;
    const std::string& module_name() const;
    Network& network() { return *net_; }
    packet::PacketIdGenerator& ids();
    rng::Rng& rng();
    Position position() const;

    // Deliver `pk` on this module's output stream `out_stream` (same simulation time, new event).
    Result<void> send(unsigned out_stream, packet::Packet pk);
    // Self interrupt after `delay`: on_self(code, arg). Invalid handle outside a simulation call.
    kernel::EventHandle schedule_self(SimTime delay, std::uint32_t code, std::uint64_t arg = 0);
    bool cancel(kernel::EventHandle h);
    // Write a local statistic: feeds statwires leaving this module and any Statistic of that
    // name registered in setup().
    void stat_write(std::string_view local_stat, double value);

private:
    friend class Network;
    ModuleContext(Network& n, kernel::Context* k, NodeIndex node, ModuleIndex module)
        : net_(&n), kctx_(k), node_(node), module_(module) {}
    Network* net_;
    kernel::Context* kctx_;  // null outside the run (end())
    NodeIndex node_;
    ModuleIndex module_;
};

class ProcessBehaviour {
public:
    virtual ~ProcessBehaviour() = default;
    virtual void setup(ModuleSetup&) {}
    virtual void begin(ModuleContext&) {}
    virtual void on_packet(ModuleContext&, unsigned /*in_stream*/, packet::Packet) {}
    virtual void on_self(ModuleContext&, std::uint32_t /*code*/, std::uint64_t /*arg*/) {}
    virtual void on_statwire(ModuleContext&, unsigned /*wire*/, double /*value*/) {}
    virtual void end(ModuleContext&) {}
};

// Pairwise constraint for the partitioner: a and b must share a partition when min_delay == 0;
// otherwise a cross-partition placement gets lookahead min_delay.
struct PartitionConstraint {
    NodeIndex a = kNone;
    NodeIndex b = kNone;
    SimTime min_delay;
};

struct TxChannelInfo {
    TxChannelAttrs attrs;
    LinkIndex link = kNone;
    std::uint64_t packets_sent = 0, bits_sent = 0, packets_dropped = 0;
};
struct RxChannelInfo {
    RxChannelAttrs attrs;
    LinkIndex link = kNone;
    std::uint64_t packets_received = 0, packets_accepted = 0, packets_rejected = 0, bit_errors = 0, collisions = 0;
};

class Network {
public:
    explicit Network(std::uint64_t seed);
    ~Network();
    Network(const Network&) = delete;
    Network& operator=(const Network&) = delete;

    // ---- construction (before attach) ---------------------------------------------------------
    // Node names must be unique (statistic owners are built from them).
    Result<NodeIndex> add_node(std::string name, Position pos = {}, Trajectory trajectory = {});
    Result<ModuleIndex> add_processor(NodeIndex n, std::string name, std::unique_ptr<ProcessBehaviour> b);
    Result<ModuleIndex> add_transmitter(NodeIndex n, std::string name, LinkKind kind, std::vector<TxChannelAttrs> channels);
    Result<ModuleIndex> add_receiver(NodeIndex n, std::string name, LinkKind kind, std::vector<RxChannelAttrs> channels);
    Result<void> add_stream(NodeIndex n, StreamSpec s);
    Result<void> add_statwire(NodeIndex n, StatWireSpec w);

    // a.tx -> b.rx and, when duplex, b.tx -> a.rx. Endpoint modules must be ptp transceivers of
    // their node and still unassigned; channel i of a transmitter talks to channel i of the receiver.
    Result<LinkIndex> add_ptp_link(std::string name, Endpoint a, Endpoint b, LinkAttrs attrs, bool duplex = true);
    Result<LinkIndex> add_bus(std::string name, LinkAttrs attrs);
    Result<void> add_bus_tap(LinkIndex bus, Endpoint tap);

    // Pipelines must be installed before attach() (attach derives partition constraints and radio
    // receiver groups from them). Every stage must be set (rxgroup may be empty = all receivers);
    // an empty stage is refused with Errc::InvalidArgument, a bad link index with Errc::UnknownName,
    // a link of the wrong kind with Errc::Topology.
    Result<void> set_ptp_pipeline(LinkIndex l, PtpPipeline p);
    Result<void> set_bus_pipeline(LinkIndex l, BusPipeline p);
    // Default radio pipeline for every radio transceiver without an explicit one.
    Result<void> set_radio_pipeline(RadioPipeline p);
    Result<void> set_module_radio_pipeline(NodeIndex n, ModuleIndex m, RadioPipeline p);
    ModulationTable& modulations();
    void enable_trace(bool on);
    // Keep the sample series of the matching statistics (applied when they are registered in
    // attach(); `*` = any; an owner pattern also matches owners that start with "<pattern>.").
    void request_vectors(std::string owner_pattern, std::string name_pattern);

    // ---- lookups --------------------------------------------------------------------------------
    // Precondition for every index-taking lookup: the index was returned by this Network (or is
    // < the matching count). Violations are asserted in debug builds; no exception is thrown.
    // Use find_node/find_module/find_link to resolve names safely.
    std::size_t node_count() const;
    const std::string& node_name(NodeIndex n) const;
    std::optional<NodeIndex> find_node(std::string_view name) const;
    std::size_t module_count(NodeIndex n) const;
    const std::string& module_name(NodeIndex n, ModuleIndex m) const;
    ModuleType module_type(NodeIndex n, ModuleIndex m) const;
    LinkKind module_kind(NodeIndex n, ModuleIndex m) const;  // transceivers; PointToPoint for processors
    std::optional<ModuleIndex> find_module(NodeIndex n, std::string_view name) const;
    std::size_t link_count() const;
    const std::string& link_name(LinkIndex l) const;
    LinkKind link_kind(LinkIndex l) const;
    const LinkAttrs& link_attrs(LinkIndex l) const;
    std::optional<LinkIndex> find_link(std::string_view name) const;
    Position position(NodeIndex n, SimTime t) const;
    const TxChannelInfo& tx_channel(NodeIndex n, ModuleIndex m, std::uint32_t ch) const;
    const RxChannelInfo& rx_channel(NodeIndex n, ModuleIndex m, std::uint32_t ch) const;
    std::uint32_t channel_count(NodeIndex n, ModuleIndex m) const;
    std::vector<PartitionConstraint> partition_constraints() const;
    std::uint64_t seed() const;

    StatRegistry& stats();
    const StatRegistry& stats() const;

    // ---- kernel binding ------------------------------------------------------------------------
    // Registers one kernel module per node in node_partition[node] (size node_count()) and declares
    // the links with their lookaheads (the smallest constraint of each node pair). Validates radio
    // receiver modulations against modulations() and refuses statistic owner collisions
    // (Errc::Duplicate). Calls ProcessBehaviour::setup.
    Result<void> attach(kernel::Simulation& sim, std::span<const kernel::PartitionId> node_partition);
    // As run(sim, until), but the kernel is advanced in steps of `progress_interval` and
    // `on_progress(t)` is called after everything up to each step boundary has been executed
    // (and once more at `until`). The boundaries are simulation times derived from the
    // arguments, never from the wall clock, and stopping a window early cannot change any
    // result (see sim/docs/kernel.md), so progress reporting is free of side effects: the run
    // produces bit-identical results with and without it. An interval <= 0 means no stepping.
    Result<void> run(kernel::Simulation& sim, SimTime until, SimTime progress_interval,
                     const std::function<void(SimTime)>& on_progress);
    // Posts the begin interrupts, runs the kernel until `until`, then calls end() on all processes.
    // Fails if a handler hit an error during the run: the error of the lowest-indexed node that
    // recorded one is returned (independent of thread timing). May be called once per Network
    // (it folds the per-direction low-level link statistics into the published ones); a second
    // call is refused with Errc::InvalidArgument.
    Result<void> run(kernel::Simulation& sim, SimTime until);
    SimTime run_start() const;
    SimTime run_end() const;
    Result<void> write_results(results::RunWriter& w) const;

    // ---- introspection after the run --------------------------------------------------------
    const std::vector<TraceRecord>& trace(NodeIndex n) const;
    std::vector<TraceRecord> merged_trace() const;  // all nodes, sorted by (time, node, seq)

private:
    friend class ModuleContext;
    friend class ModuleSetup;
    struct Impl;
    ModuleContext make_context(kernel::Context* k, NodeIndex n, ModuleIndex m) { return ModuleContext(*this, k, n, m); }
    ModuleSetup make_setup(NodeIndex n, ModuleIndex m) { return ModuleSetup(*this, n, m); }
    std::unique_ptr<Impl> impl_;
};

}  // namespace netlab::netmodel
