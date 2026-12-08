#pragma once
// Sim: nodes, processor/queue modules, packet streams and statistic wires on top of the kernel.
// A module's kernel handler decodes Messages into interrupts and runs the module's processes.
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/kernel/simulation.hpp"
#include "netlab/packet/format.hpp"
#include "netlab/packet/ici.hpp"
#include "netlab/packet/packet.hpp"
#include "netlab/process/attributes.hpp"
#include "netlab/process/process.hpp"
#include "netlab/process/stats.hpp"
#include "netlab/process/subqueue.hpp"
#include "netlab/process/topology.hpp"
#include "netlab/process/types.hpp"
#include "netlab/rng/pdf_spec.hpp"

namespace netlab::process {

using IciPtr = std::shared_ptr<packet::Ici>;
using IntrptCallback = std::function<void(void* state, int code)>;

// The interrupt a process is currently handling (op_intrpt_* read it).
struct Interrupt {
    IntrptType type = IntrptType::Invalid;
    int code = 0;
    int strm = -1;  // Strm / Access
    int stat = -1;  // Stat
    Objid source = kObjidInvalid;
    IciPtr ici;
    std::int32_t target_pid = -1;  // Process interrupts: explicit target; -1 = route
};

struct StatwireTriggers {
    bool rising = true;
    bool falling = true;
    bool repeated = false;
    bool zero_crossing = false;
    bool low_threshold = false;
    bool high_threshold = false;
    double low = 0.0;
    double high = 0.0;
};

class Sim {
public:
    struct Config {
        std::uint64_t seed = 1;
        std::uint32_t partitions = 1;
        std::uint32_t threads = 1;
    };
    explicit Sim(Config cfg);
    ~Sim();
    Sim(const Sim&) = delete;
    Sim& operator=(const Sim&) = delete;

    // ---- model building (before run) ----
    ProcessModelRegistry& models() { return models_; }
    packet::FormatRegistry& packet_formats() { return pk_formats_; }
    packet::FormatRegistry& ici_formats() { return ici_formats_; }
    AttributeStore& attrs() { return *attrs_; }
    const AttributeStore& attrs() const { return *attrs_; }
    // Replace the attribute store (e.g. one filled by the model module). Existing defaults are copied.
    void set_attribute_store(std::shared_ptr<AttributeStore> store);
    const Topology& topology() const { return topo_; }

    Objid add_node(std::string name, kernel::PartitionId partition = 0);
    Result<Objid> add_processor(Objid node, std::string name, std::string process_model);
    Result<Objid> add_queue(Objid node, std::string name, std::string process_model, std::size_t subqueues = 1);
    // Streams/statwires connect modules of the same node. Attributes ("delay", "intrpt method",
    // trigger toggles) are stored on the connection object and read at run().
    Result<Objid> connect_stream(Objid src_mod, int src_index, Objid dst_mod, int dst_index,
                                 SimTime delay = SimTime{}, IntrptMethod method = IntrptMethod::Scheduled);
    Result<Objid> connect_statwire(Objid src_mod, int src_stat, Objid dst_mod, int dst_stat,
                                   StatwireTriggers triggers = {}, SimTime delay = SimTime{});
    // Convenience over attrs().set.
    Status set_attr(Objid obj, std::string_view name, AttrValue v);
    // Node failure / recovery at `at` (FAIL / RECOVER interrupts to the node's modules).
    void schedule_failure(Objid node, SimTime at);
    void schedule_recovery(Objid node, SimTime at);

    // ---- running ----
    // Configures modules from attributes, creates root processes, delivers BEGSIM, runs every
    // event with time <= duration, then ENDSIM. Error if a process aborted the simulation.
    Status run(SimTime duration);
    SimTime now() const { return kernel_.now(); }
    bool ended() const { return ended_.load(std::memory_order_acquire); }
    std::optional<std::string> abort_reason() const;
    std::uint64_t events_executed() const { return kernel_.events_executed(); }

    // ---- results ----
    RunResults results() const;  // merged deterministically

    // ---- introspection ----
    Process* process(Prohandle h);
    const Process* process(Prohandle h) const;
    std::size_t process_count(Objid module) const;  // live processes
    std::string hname(Objid obj) const { return topo_.hname(obj); }
    std::uint64_t seed() const { return cfg_.seed; }

    // ---- used by the KP layer (public so kp.cpp can reach them; not for models) ----
    struct Module;
    struct Frame;  // current invocation
    static Frame* current();            // thread-local top frame (nullptr outside an invocation)
    Module* module(Objid id);
    const Module* module(Objid id) const;
    Result<Evhandle> schedule(Frame& f, Objid dst_module, SimTime at, Interrupt intr, packet::Packet pk,
                              IntrptCallback cb = {}, void* cb_state = nullptr);
    Status force(Frame& f, Objid dst_module, Interrupt intr, packet::Packet pk);
    Status quiet_deliver(Frame& f, Objid dst_module, int instrm, packet::Packet pk);
    Status schedule_stat(Frame& f, Objid src_module, int outstat, double value);
    Result<Prohandle> create_process(Frame& f, std::string_view model, void* parmem);
    Status invoke_process(Frame& f, Prohandle h, void* argmem);
    Status destroy_process(Frame& f, Prohandle h, int options);
    void abort(std::string message);
    void log(Objid module, std::string text);
    void set_packet_priority(packet::PacketId id, double prio);
    double packet_priority(packet::PacketId id) const;
    void forget_packet(packet::PacketId id);
    ProcessRegistry& registry() { return registry_; }
    const ProcessRegistry& registry() const { return registry_; }
    std::mutex& registry_mutex() { return registry_mu_; }
    bool in_endsim() const { return in_endsim_; }

    struct Statwire {
        Objid id = kObjidInvalid;
        Objid src_mod = kObjidInvalid, dst_mod = kObjidInvalid;
        int src_index = 0, dst_index = 0;
        SimTime delay{};
        StatwireTriggers trig;
        double last = 0.0;  // last value seen at the source
        bool seen = false;
    };
    struct Stream {
        Objid id = kObjidInvalid;
        Objid src_mod = kObjidInvalid, dst_mod = kObjidInvalid;
        int src_index = 0, dst_index = 0;
        SimTime delay{};
        IntrptMethod method = IntrptMethod::Scheduled;
    };
    struct Node {
        Objid id = kObjidInvalid;
        std::string name;
        kernel::PartitionId partition = 0;
        std::vector<Objid> modules;
    };
    struct Module {
        Objid id = kObjidInvalid;
        Objid node = kObjidInvalid;
        std::uint32_t index = 0;  // dense module index (also the packet-id stream)
        kernel::ModuleId kid = 0;
        ObjType type = ObjType::Proc;
        std::string name, model;
        // configuration (read from attributes at run())
        int priority = 0;
        bool super_priority = false;
        bool begsim = true, endsim = false, fail = false, recover = false;
        SimTime intrpt_interval{};  // 0 = disabled
        // processes: index = process id; null after destruction
        std::vector<std::unique_ptr<Process>> processes;
        // ports
        std::vector<std::deque<packet::Packet>> instrm;  // by input index
        std::vector<Objid> in_streams, out_streams;       // by index; kObjidInvalid = unconnected
        std::vector<std::vector<Objid>> out_statwires;    // by output stat index
        std::vector<Objid> in_statwires;                  // by input stat index
        std::vector<double> instat;                       // delivered values by input stat index
        QueueSet queues;
        // routing
        std::map<int, std::int32_t> type_routes;                   // interrupt type -> pid
        std::map<std::pair<int, int>, std::int32_t> port_routes;   // (port type, index) -> pid
        std::map<std::pair<int, int>, int> priority_overrides;     // (type, code) -> priority
        std::map<std::pair<int, int>, int> disabled;               // (type, code) -> 1 (permanent) | 2 (next only)
        void* modmem = nullptr;
        IciPtr installed_ici;
        packet::PacketIdGenerator ids{0};
        std::vector<StatVector> stats;
        std::vector<ScalarRecord> scalars;
        std::vector<LogEntry> log;
        std::uint64_t invocations = 0;
    };
    struct Frame {
        Sim* sim = nullptr;
        kernel::Context* ctx = nullptr;
        Module* mod = nullptr;
        Process* proc = nullptr;
        Interrupt intr;
        InvMode mode = InvMode::Indirect;
        Prohandle invoker{};
        void* argmem = nullptr;
        void* cb_state = nullptr;  // Procedure interrupts
    };

private:
    struct Payload;  // Message payload (packet / ici / callback / stat value)
    struct Pending {
        Objid node;
        SimTime at;
        bool fail;
    };
    void handler(kernel::Context& ctx, Objid module_id, const kernel::Message& msg);
    void run_process(Frame& f);  // FSM engine
    void deliver_stat(Module& m, int instat, double value, bool trigger, Frame& outer);
    void dispatch(kernel::Context& ctx, Module& m, Interrupt intr, void* cb_state, const IntrptCallback* cb);
    void configure_modules();
    kernel::Priority kprio(const Module& dst, IntrptType type, int code) const;
    Status post_all(IntrptType type, SimTime at, bool (*enabled)(const Module&), Objid source);
    void reap(Module& m);
    void set_module_defaults(Objid module, ObjType type, std::string_view model);
    Result<Module*> module_checked(Objid id);
    Process* process_or_null(Prohandle h) const;

    Config cfg_;
    kernel::Simulation kernel_;
    Topology topo_;
    std::shared_ptr<AttributeStore> attrs_;
    ProcessModelRegistry models_;
    packet::FormatRegistry pk_formats_, ici_formats_;
    std::vector<Node> nodes_;
    std::vector<std::unique_ptr<Module>> modules_;  // by index
    std::map<Objid, std::uint32_t> module_by_id_;
    std::map<Objid, Stream> streams_;
    std::map<Objid, Statwire> statwires_;
    std::vector<Pending> pending_;
    ProcessRegistry registry_;
    std::mutex registry_mu_;
    mutable std::mutex prio_mu_;
    std::map<packet::PacketId, double> pk_prio_;
    std::atomic<bool> ended_{false};
    std::atomic<bool> running_{false};
    bool configured_ = false;
    bool in_endsim_ = false;
    mutable std::mutex abort_mu_;
    std::optional<std::string> abort_reason_;
};

}  // namespace netlab::process
