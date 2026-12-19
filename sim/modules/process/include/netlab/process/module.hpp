#pragma once
// Kernel integration: Network (objects, attributes, formats, statistics, the kernel Simulation)
// and ProcessorModule (a kernel module whose handler dispatches interrupts to processes).
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/kernel/simulation.hpp"
#include "netlab/packet/format.hpp"
#include "netlab/packet/packet.hpp"
#include "netlab/process/attributes.hpp"
#include "netlab/process/process.hpp"
#include "netlab/process/subqueue.hpp"
#include "netlab/process/types.hpp"
#include "netlab/results/series_bounds.hpp"
#include "netlab/results/writer.hpp"

namespace netlab::process {

// What a statistic registered by a process model writes at the very start of a run, from its scope
// alone. MEASURED on the reference install (sim/docs/validation.md section 22): a LOCAL statistic
// - one attached to the module that registered it, or to a topology object - opens with exactly
// one row at the run's start carrying `Undefined`, because a statistic a model writes has no value
// until the model writes one, whatever quantity it measures: a counter, a rate, a per-packet value
// and a level all behave the same way here. A GLOBAL statistic opens with nothing.
//
// Every registration in this module goes through this function, which is why no model has to
// remember the rule and why a new model cannot get it wrong.
results::SeriesBounds series_bounds_for(StatScope scope);

struct StreamAttrs {
    int src_index = 0;
    int dest_index = 0;
    SimTime delay{};
    IntrptMethod method = IntrptMethod::Scheduled;  // Forced: destination invoked at once on op_pk_send
};

// Statistic-wire triggers, named after the wire's OPNET attributes ("rising edge trigger",
// "falling edge trigger", "repeated value trigger", "zero crossing trigger", "low threshold
// trigger", "high threshold trigger"). A threshold is enabled by holding a value other than
// the disabled sentinel -1e100, which is what the shipped node models store for an unset one.
struct StatwireTriggers {
    bool rising = true;
    bool falling = true;
    bool repeated = false;
    bool zero_crossing = false;
    double low = kDisabledDouble;
    double high = kDisabledDouble;
    bool low_enabled() const { return low != kDisabledDouble; }
    bool high_enabled() const { return high != kDisabledDouble; }
};

struct StatwireAttrs {
    std::string src_stat;  // local statistic name at the source module ("Group.Name")
    int dest_index = 0;    // instat index at the destination
    SimTime delay{};
    IntrptMethod method = IntrptMethod::Scheduled;
    StatwireTriggers triggers = {};
};

struct ModuleAttrs {
    std::string process_model;                 // name in the ProcessModelRegistry
    std::optional<InterruptSettings> intrpts;  // overrides FsmDef::intrpts when set
    std::uint32_t subqueues = 1;               // queue modules
    std::uint64_t pk_capacity = Subqueue::kInfinite;
    std::uint64_t bit_capacity = Subqueue::kInfinite;
};

struct NetworkConfig {
    std::uint64_t seed = 1;
    std::uint32_t partitions = 1;
    std::uint32_t threads = 1;
    // How far the end of the simulation (`op_sim_end`) reaches into the future: interrupts up to
    // `end_time() + end_lookahead` are still delivered, later ones never are. It is a *model*
    // constant, not a property of the partitioning, so the delivered set is the same for every
    // partition and thread count; the kernel enforces the matching run-ahead cap
    // (`kernel::Config::max_run_ahead`) so no partition can have run past the cutoff before it
    // learns the end time.
    //   0 (default)      exact reference semantics: the run stops at the time of the call, and
    //                    partitions of a parallel run only execute simultaneous events together.
    //   > 0              interrupts within that much simulation time after the call still run;
    //                    in exchange partitions may run that far ahead of each other (a value near
    //                    the model's smallest cross-partition stream delay costs nothing).
    //   SimTime::max()   `op_sim_end` never drops an interrupt (it only records the end time and
    //                    message); the run-ahead stays unbounded.
    SimTime end_lookahead{};
};

struct Object {
    ObjType type = ObjType::Invalid;
    std::string name;
    ObjId parent = kInvalidObjId;
    std::vector<ObjId> children;
};

struct RunError {
    enum class Kind { Fsm, SimError, Kp, Kernel } kind;
    ObjId module = kInvalidObjId;
    std::string message;
    SimTime time = SimTime::max();  // simulation time of the event that produced it
};

struct ScalarRecord {
    std::string owner, name;
    double value;
};

class Network;

// One per processor/queue module. Public for the KP layer and for tests.
class ProcessorModule {
public:
    struct InStream {
        ObjId stream = kInvalidObjId;
        ObjId src_module = kInvalidObjId;
        int src_index = -1;
        std::deque<packet::Packet> queue;
    };
    struct OutStream {
        ObjId stream = kInvalidObjId;
        ObjId dest_module = kInvalidObjId;
        int dest_index = -1;
        SimTime delay{};
        IntrptMethod method = IntrptMethod::Scheduled;
    };
    struct OutStatwire {
        ObjId wire = kInvalidObjId;
        std::string src_stat;
        int stat_index = kStatIndexNone;  // resolved when the statistic is registered
        ObjId dest_module = kInvalidObjId;
        int dest_index = 0;
        SimTime delay{};
        IntrptMethod method = IntrptMethod::Scheduled;
        StatwireTriggers trig;
    };
    struct InStatwire {
        ObjId wire = kInvalidObjId;
        ObjId src_module = kInvalidObjId;
        double value = 0;
        bool written = false;
    };
    struct StatRec {
        std::string name;
        // The display name a model gave the statistic with op_stat_rename. Empty means "use
        // `name`". The registration name stays the series key, so an already-written series is
        // never orphaned by a rename; BGP registers two names with four indices each and renames
        // the per-message-type indices (sim/docs/spec-bgp.md 16.1).
        std::string display_name;
        StatScope scope = StatScope::Local;
        int dim_index = kStatIndexNone;
        // Object statistics (op_stat_obj_reg) belong to a topology object rather than to the
        // module that registered them: the results carry them under that object's hierarchical
        // name. kInvalidObjId means the ordinary module-owned statistic.
        ObjId owner = kInvalidObjId;
        // What the series writes at the run's start and end, which is NOT a sample: it is not in
        // `samples`, op_stat_read does not see it and no statwire fires for it. A local or
        // object-attached statistic opens with one row carrying "no value", a global one opens
        // with nothing. Set by stat_reg/stat_obj_reg from the scope, so a model cannot get it
        // wrong (results/series_bounds.hpp has the measurement).
        results::SeriesBounds bounds{};
        std::vector<Sample> samples;
        double last = 0;
        bool written = false;
        std::string annotation;
        const std::string& shown_name() const { return display_name.empty() ? name : display_name; }
    };
    struct LogHandle {
        std::string category, subcategory;
        int severity = 0;
        std::uint32_t id = 0;
    };
    struct Envelope;

    ProcessorModule(Network& net, ObjId self, ObjId node, ModuleKind kind, ModuleAttrs attrs, InterruptSettings intr);
    ~ProcessorModule();
    ProcessorModule(const ProcessorModule&) = delete;
    ProcessorModule& operator=(const ProcessorModule&) = delete;

    // kernel handler
    void handle(kernel::Context& ctx, const kernel::Message& msg);

    // identity
    ObjId objid() const { return self_; }
    ObjId node() const { return node_; }
    kernel::ModuleId kernel_id() const { return kid_; }
    kernel::PartitionId partition() const { return part_; }
    ModuleKind kind() const { return kind_; }
    const ModuleAttrs& attrs() const { return attrs_; }
    const InterruptSettings& intrpts() const { return intrpts_; }
    Network& network() const { return *net_; }
    kernel::Priority kernel_priority() const;
    const std::string& hname() const { return hname_; }
    SimTime now() const;

    // processes
    KpStatus init_root();  // creates the root process from attrs().process_model
    KpResult<ProHandle> create_process(std::string_view model, void* parmem, ProHandle parent);
    KpStatus invoke(ProHandle h, void* argmem);  // direct, nested
    KpStatus destroy_process(ProHandle h);
    Process* process(ProHandle h);
    const Process* process(ProHandle h) const;
    bool valid(ProHandle h) const;
    ProHandle root() const { return root_; }
    Process* current() const { return cur_proc_; }
    void* modmem() const { return modmem_; }
    void set_modmem(void* m) { modmem_ = m; }
    std::size_t live_processes() const;

    // The two blocks a model's author writes for the kernel rather than for the state machine
    // (sim/docs/model-authoring.md 3.3). Neither is an invocation: the FSM does not advance, no
    // interrupt is current, and a KP that needs one answers KpError::NoContext. Logging,
    // statistics and scalars work.
    KpStatus run_diagnostic(ProHandle h);  // one process's diagnostic block
    KpStatus diagnose();                   // every live process's, in slot order
    // Every live process's termination block, in slot order. Called once by Network at the end
    // of the run; a model compiled into this build has none and this costs it a virtual call.
    void run_terminations();

    // the current invocation
    const Interrupt* current_interrupt() const { return cur_intrpt_; }
    bool executing() const { return kctx_ != nullptr; }
    void install_ici(std::optional<packet::Ici> ici) { installed_ici_ = std::move(ici); }
    const std::optional<packet::Ici>& installed_ici() const { return installed_ici_; }
    // The installed ICI, writable: the receiver of a synchronous delivery answers through it
    // (see Interrupt::ici_owner). nullptr when nothing is installed.
    packet::Ici* installed_ici_mut() { return installed_ici_ ? &*installed_ici_ : nullptr; }
    void install_state(void* s) { installed_state_ = s; }
    void* installed_state() const { return installed_state_; }
    Evhandle current_evhandle() const;

    // scheduling (KpError::Kernel on kernel refusal, e.g. a time in the past)
    KpResult<Evhandle> schedule_self(SimTime at, int code);
    KpResult<Evhandle> schedule_remote(SimTime at, int code, ObjId module);
    KpResult<Evhandle> schedule_process(ProHandle h, SimTime at, int code);
    KpResult<Evhandle> schedule_call(SimTime at, int code, std::function<void(void*)> fn, void* arg);
    KpStatus force_remote(int code, ObjId module);
    bool ev_pending(const Evhandle& h) const;
    KpStatus ev_cancel(const Evhandle& h);
    void mark_delivered(std::uint64_t id) { pending_.erase(id); }
    // op_intrpt_clear_self: cancels every pending self interrupt of `p` (all of them for an
    // invalid handle). Returns how many were cancelled.
    std::size_t clear_self_intrpts(ProHandle p);
    int max_in_stream() const;   // highest connected input stream index, -1 if none
    int max_out_stream() const;

    // interrupt enabling (op_intrpt_disable/enable): index -1 = every index of that type
    void set_intrpt_enabled(IntrptType t, int index, bool on);
    bool intrpt_enabled(IntrptType t, int index) const;
    void enable_all_intrpts() { disabled_intrpts_.clear(); }

    // streams
    KpStatus pk_send(packet::Packet pk, int outstrm, SimTime extra_delay, bool quiet, bool forced);
    KpStatus pk_deliver(packet::Packet pk, ObjId dest_module, int instrm, SimTime delay, bool quiet, bool forced);
    KpResult<packet::Packet> pk_get(int instrm);
    KpResult<bool> strm_empty(int instrm) const;
    KpStatus strm_flush(int instrm);
    KpStatus strm_access(int instrm);
    const std::vector<InStream>& in_streams() const { return in_; }
    const std::vector<OutStream>& out_streams() const { return out_; }
    KpStatus add_in_stream(int index, ObjId stream, ObjId src_module, int src_index);
    KpStatus add_out_stream(int index, ObjId stream, ObjId dest_module, int dest_index, SimTime delay, IntrptMethod m);

    // statistics
    KpResult<Stathandle> stat_reg(std::string_view name, int index, StatScope scope);
    // op_stat_obj_reg: the same registration against a topology object (an LSP path object, a
    // link). Registering the same (object, name, index, scope) twice returns the same handle.
    KpResult<Stathandle> stat_obj_reg(ObjId obj, std::string_view name, int index, StatScope scope);
    KpStatus stat_write(const Stathandle& h, double v, SimTime t);
    bool stat_valid(const Stathandle& h) const;
    KpStatus stat_annotate(const Stathandle& h, std::string_view text);
    // op_stat_rename: gives the statistic a display name without changing its series key.
    KpStatus stat_rename(const Stathandle& h, std::string_view display_name);
    const std::vector<StatRec>& stats() const { return stats_; }
    const StatRec* find_stat(std::string_view name, int index = kStatIndexNone,
                             StatScope scope = StatScope::Local) const;
    const StatRec* find_obj_stat(ObjId obj, std::string_view name, int index = kStatIndexNone,
                                 StatScope scope = StatScope::Local) const;
    KpResult<double> instat(int index) const;
    const std::vector<InStatwire>& in_statwires() const { return instat_; }
    const std::vector<OutStatwire>& out_statwires() const { return wires_out_; }
    KpStatus add_out_statwire(ObjId wire, std::string_view src_stat, ObjId dest_module, int dest_index, SimTime delay,
                              IntrptMethod m, StatwireTriggers t);
    KpStatus add_in_statwire(int index, ObjId wire, ObjId src_module);
    void scalar_write(std::string_view name, double v);
    const std::vector<ScalarRecord>& scalars() const { return scalars_; }

    // subqueues
    std::vector<Subqueue>& subqueues() { return subq_; }
    const std::vector<Subqueue>& subqueues() const { return subq_; }

    // misc
    bool disabled() const { return disabled_; }
    void set_disabled(bool d) { disabled_ = d; }
    std::uint32_t next_log_id() { return ++log_ids_; }
    std::uint64_t interrupts_handled() const { return handled_; }

private:
    friend class Network;
    struct Slot {
        std::unique_ptr<Process> proc;
        std::uint32_t gen = 1;
        bool alive = false;
    };
    struct ScopedContext;
    KpStatus run_process(Process& p, InvokeMode mode, ProHandle invoker, void* argmem);
    KpStatus deliver_now(ProcessorModule& dest, Interrupt in, packet::Packet* pk, ProHandle target);
    KpResult<Evhandle> post(ProcessorModule& dest, SimTime at, std::shared_ptr<Envelope> env);
    void stat_wires_evaluate(int stat_index, double old_v, double new_v);
    void report_fsm_error(const Process& p, const FsmError& e);
    KpStatus dispatch(const Interrupt& in, ProHandle target);
    void reap();
    void schedule_regular();
    std::shared_ptr<Envelope> make_envelope(IntrptType type, int code, int index, ProHandle target) const;

    Network* net_;
    ObjId self_, node_;
    ModuleKind kind_;
    ModuleAttrs attrs_;
    InterruptSettings intrpts_;
    kernel::ModuleId kid_ = 0;
    kernel::PartitionId part_ = 0;
    std::string hname_;

    std::vector<Slot> slots_;
    std::vector<std::uint32_t> dead_;  // slots destroyed during the current dispatch
    ProHandle root_{};
    void* modmem_ = nullptr;
    std::uint64_t pro_counter_ = 0;  // RNG substream of the next process (never reused)

    std::vector<InStream> in_;
    std::vector<OutStream> out_;
    std::vector<StatRec> stats_;
    std::vector<OutStatwire> wires_out_;
    std::vector<InStatwire> instat_;
    std::vector<Subqueue> subq_;
    std::vector<ScalarRecord> scalars_;
    std::set<std::pair<int, int>> disabled_intrpts_;

    // execution state
    kernel::Context* kctx_ = nullptr;
    std::optional<SimTime> now_ovr_;  // endsim after op_sim_end: now() is the end time
    const Interrupt* cur_intrpt_ = nullptr;
    Process* cur_proc_ = nullptr;
    std::optional<packet::Ici> installed_ici_;
    void* installed_state_ = nullptr;
    struct Pending {
        kernel::EventHandle handle{};
        IntrptType type = IntrptType::Invalid;
        ProHandle target{};
    };
    std::map<std::uint64_t, Pending> pending_;  // Evhandle ids still pending (ordered: scan order)
    std::uint64_t ev_ids_ = 0;
    std::uint32_t log_ids_ = 0;
    std::uint32_t nesting_ = 0;
    std::uint64_t handled_ = 0;
    bool disabled_ = false;
};

class Network {
public:
    explicit Network(NetworkConfig cfg);
    ~Network();
    Network(const Network&) = delete;
    Network& operator=(const Network&) = delete;

    const NetworkConfig& config() const { return cfg_; }
    ProcessModelRegistry& models() { return models_; }
    const ProcessModelRegistry& models() const { return models_; }
    packet::FormatRegistry& formats() { return formats_; }
    const packet::FormatRegistry& formats() const { return formats_; }
    ProcessRegistry& registry() { return registry_; }
    kernel::Simulation& sim() { return *sim_; }

    // topology (before the first run)
    KpResult<ObjId> add_node(std::string name, kernel::PartitionId partition = 0);
    KpResult<ObjId> add_module(ObjId node, std::string name, ModuleKind kind, ModuleAttrs attrs);
    // Packet stream from module `from` (src index) to module `to` (dest index). Modules of
    // different partitions need delay > 0 (it becomes the kernel lookahead).
    KpResult<ObjId> add_stream(ObjId from, ObjId to, StreamAttrs attrs);
    KpResult<ObjId> add_statwire(ObjId from, ObjId to, StatwireAttrs attrs);
    // Compound attribute `name` of `owner`: a Generic object whose rows are Generic children.
    KpResult<ObjId> add_compound(ObjId owner, std::string name);
    KpResult<ObjId> add_row(ObjId compound);

    // attributes
    // Writing an attribute of a stream or statistic wire updates the live object (its triggers,
    // thresholds, delay or interrupt method), the way a model rewrites them at run time.
    void set_attr(ObjId obj, std::string_view name, AttrValue v);
    std::optional<AttrValue> attr(ObjId obj, std::string_view name) const;
    bool attr_exists(ObjId obj, std::string_view name) const;
    void set_sim_attr(std::string_view name, AttrValue v);
    std::optional<AttrValue> sim_attr(std::string_view name) const;
    // Numeric value of a symbolic attribute value ("Infinity" -> -1.0 for the source's Start
    // Time), as the object's own process model declares it in its AttrDef. Per attribute, never
    // global.
    std::optional<double> attr_symbol(ObjId obj, std::string_view name, std::string_view text) const;
    void use_attr_store(std::shared_ptr<AttrStore> s) { attrs_ = std::move(s); }
    AttrStore& attr_store() { return *attrs_; }

    // failure/recovery injection (between runs): node or module objid.
    KpStatus fail(ObjId obj, SimTime at);
    KpStatus recover(ObjId obj, SimTime at);
    // Post a remote interrupt with a code from outside (between runs).
    KpStatus post_remote(ObjId module, SimTime at, int code);

    // run: the first call posts begsim interrupts at the current time; `final` posts endsim at
    // `end` (after every other event of that time) and finishes the run.
    KpStatus run_until(SimTime end, bool final = true);
    SimTime now() const { return sim_->now(); }
    bool started() const { return started_; }
    bool finished() const { return finished_; }
    // Ask a module's live processes (or every module's) to run their diagnostic block. This is
    // the caller that the reference's debugger is: the block says what the model wants to say
    // about itself, through the log. Nothing in a run calls it.
    KpStatus diagnose(ObjId module_id);
    void diagnose_all();  // module creation order, then slot order

    // errors / messages
    std::vector<RunError> errors() const;  // sorted by (time, module, order)
    // op_sim_end: the simulation ends at the simulation time of the earliest call (ties by module
    // objid). Interrupts whose event time is later than end_cutoff() == end_time() +
    // NetworkConfig::end_lookahead are not delivered any more; interrupts *at* the cutoff still
    // are. Both quantities are model constants, so the delivered set does not depend on the
    // partition or thread count.
    bool sim_ended() const { return end_ps_.load(std::memory_order_relaxed) != SimTime::max().ps(); }
    SimTime end_time() const { return SimTime::from_ps(end_ps_.load(std::memory_order_relaxed)); }
    SimTime end_cutoff() const;  // end_time() + NetworkConfig::end_lookahead (saturating)
    bool after_end(SimTime event_time) const { return sim_ended() && event_time > end_cutoff(); }
    // Cross-partition cancellations the kernel refused for coming later than the lookahead allows.
    // A model whose results must not depend on the partitioning keeps this at 0 (every refusal
    // would have succeeded with both modules in one partition); see sim/docs/kernel.md.
    std::uint64_t late_cancels() const { return sim_->late_cancels(); }
    std::uint64_t remote_cancels() const { return sim_->remote_cancels(); }
    ObjId end_module() const;
    std::string end_message() const;
    void end_simulation(ObjId module, std::string message, SimTime at);
    void report(RunError e);
    void log(std::string line, ObjId module = kInvalidObjId, SimTime at = SimTime::max());
    void log_at(const ProcessorModule& m, std::string line);  // tags the line with (module, now)
    std::vector<std::string> logs() const;  // sorted by (time, module, order)

    // objects
    const Object& object(ObjId id) const { return objects_.at(id); }
    bool valid(ObjId id) const { return id < objects_.size(); }
    std::size_t object_count() const { return objects_.size(); }
    std::string hname(ObjId id) const;
    std::optional<ObjId> find_child(ObjId parent, ObjType type, std::string_view name) const;
    std::vector<ObjId> objects_of(ObjType type) const;  // creation order
    ProcessorModule* module(ObjId id);
    const ProcessorModule* module(ObjId id) const;
    const std::vector<std::unique_ptr<ProcessorModule>>& modules() const { return mods_; }
    kernel::PartitionId partition_of_node(ObjId node) const;
    struct StreamRec {
        ObjId from, to;
        StreamAttrs attrs;
    };
    struct WireRec {
        ObjId from, to;
        StatwireAttrs attrs;
    };
    const StreamRec* stream(ObjId id) const;
    const WireRec* statwire(ObjId id) const;
    // Streams (ObjType::Stream) or statwires (ObjType::Statwire) attached to `module`, by objid.
    std::vector<ObjId> associations(ObjId module, TopoAssoc assoc, ObjType type) const;

    // statistics (deterministic order)
    const std::vector<Sample>* local_stat(ObjId module, std::string_view name, int index = kStatIndexNone) const;
    // Samples of an object statistic (op_stat_obj_reg) registered by `module` against `object`.
    const std::vector<Sample>* object_stat(ObjId module, ObjId object, std::string_view name,
                                           int index = kStatIndexNone) const;
    // Every module that registers the name contributes to one network-wide series, merged by
    // (time, module, write order). With an explicit `index` only the series registered with that
    // dimension index is returned; the default merges every index, which is what every caller
    // before finding U4 meant and what the determinism digests hash.
    std::vector<Sample> global_stat(std::string_view name, int index = kAnyStatIndex) const;
    // The global series as (name, dimension index) pairs, sorted and deduplicated across modules.
    // A harness that walks every global SERIES wants this; `global_stat_names()` walks every
    // global NAME, which for a dimensioned statistic is fewer.
    std::vector<std::pair<std::string, int>> global_stat_keys() const;
    std::vector<std::string> global_stat_names() const;
    std::vector<ScalarRecord> scalars() const;  // module order
    results::Result<void> write_results(results::RunWriter& w) const;

    // packet ids: one generator per partition
    packet::PacketIdGenerator& packet_ids(kernel::PartitionId p) { return pk_ids_[p]; }

    // JSON of a registered model's FSM table (instantiates the model once).
    KpResult<std::string> model_json(std::string_view model) const;

    static constexpr std::string_view kGlobalOwner = "(global)";

private:
    friend class ProcessorModule;
    ObjId new_object(ObjType t, std::string name, ObjId parent);
    KpStatus connect_kernel(ProcessorModule& a, ProcessorModule& b, SimTime delay);
    KpStatus post_type(ProcessorModule& m, SimTime at, IntrptType t, int code, ObjId source, kernel::Priority prio);
    KpStatus post_failure(ObjId obj, SimTime at, bool recover);
    void apply_statwire_attr(ObjId wire, std::string_view name, const AttrValue& v);
    void apply_stream_attr(ObjId stream, std::string_view name, const AttrValue& v);

    NetworkConfig cfg_;
    std::unique_ptr<kernel::Simulation> sim_;
    ProcessModelRegistry models_;
    packet::FormatRegistry formats_;
    ProcessRegistry registry_;
    std::shared_ptr<AttrStore> attrs_;
    std::map<std::string, AttrValue, std::less<>> sim_attrs_;
    std::vector<Object> objects_;
    std::vector<std::unique_ptr<ProcessorModule>> mods_;
    std::map<ObjId, std::size_t> mod_index_;
    std::map<ObjId, kernel::PartitionId> node_part_;
    std::map<ObjId, StreamRec> streams_;
    std::map<ObjId, WireRec> wires_;
    std::map<std::pair<kernel::ModuleId, kernel::ModuleId>, SimTime> lookahead_;
    std::vector<packet::PacketIdGenerator> pk_ids_;
    struct LogEntry {
        SimTime time = SimTime::max();
        ObjId module = kInvalidObjId;
        std::uint64_t seq = 0;
        std::string text;
    };
    mutable std::mutex mu_;  // guards errors_, log_, end_message_ (written from any partition)
    std::vector<RunError> errors_;
    std::vector<LogEntry> log_;
    std::uint64_t log_seq_ = 0;
    std::string end_message_;
    ObjId end_module_ = kInvalidObjId;
    std::atomic<std::int64_t> end_ps_{SimTime::max().ps()};
    bool started_ = false;
    bool finished_ = false;
    // The instant the run began, which is where every object-attached statistic's series opens.
    SimTime run_start_{};
};

}  // namespace netlab::process
