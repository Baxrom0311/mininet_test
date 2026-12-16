#pragma once
// Process base class, the current interrupt, and the model registry (name -> factory).
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/packet/ici.hpp"
#include "netlab/process/fsm.hpp"
#include "netlab/process/types.hpp"
#include "netlab/rng/generator.hpp"

namespace netlab::process {

class ProcessorModule;

// The event that caused the current invocation (same for every process invoked during it,
// including children entered through op_pro_invoke and modules entered through forced sends).
struct Interrupt {
    IntrptType type = IntrptType::Invalid;
    int code = 0;
    int strm = -1;                 // input stream index (Stream); output stream index (Access)
    int stat = -1;                 // input statistic index (Stat)
    ObjId source = kInvalidObjId;  // module (or node for fail/recover) that caused it
    std::optional<packet::Ici> ici;
    // Module whose installed-ICI slot still holds the very ICI this interrupt carries, set only
    // for a synchronous same-partition delivery (op_intrpt_force_remote, a forced send,
    // op_pk_deliver_forced). While such a delivery runs, the installer is suspended inside the
    // call, so the receiver may write into that ICI and the installer reads the answer back when
    // the call returns - the synchronous request/status idiom of op_intrpt_force_remote.
    // kInvalidObjId for a scheduled interrupt, whose `ici` is a snapshot.
    ObjId ici_owner = kInvalidObjId;
    SimTime time{};
    double stat_value = 0;           // Stat
    void* state = nullptr;           // op_ev_state_install / op_intrpt_state_ptr_get (non-owning)
    ObjId ev_owner = kInvalidObjId;  // module whose Evhandle counter issued ev_id
    std::uint64_t ev_id = 0;         // 0 for external posts and nested deliveries
    kernel::EventHandle kernel_handle{};
};

class Process {
public:
    virtual ~Process() = default;
    // Static table describing this model; must outlive the process (return a static const).
    virtual const FsmDef& fsm() const = 0;
    // Bind executives and conditions by name (Binder::exec / Binder::cond).
    virtual void bind(Binder& b) = 0;

    // The three entry points the MODULE calls rather than the state machine. They exist for the
    // authoring path (sim/docs/model-authoring.md 3.3): a generated model overrides them, every
    // model compiled into this build ignores them, and the default of each does nothing.
    //
    // Called immediately before every invocation, by ProcessorModule::run_process. An authored
    // model's temporary variables live in a base of the generated class and this assigns that
    // base a fresh value, which is what makes a temporary genuinely not survive an invocation
    // while a state variable does. It is NOT called for the nested re-entry of a process that is
    // already running, because that is refused before it gets here.
    virtual void reset_temporaries() {}
    // The model's diagnostic block: what it wants to say about itself when asked. Called from
    // outside an invocation (ProcessorModule::run_diagnostic / Network::diagnose), so the KPs
    // that need an interrupt return KpError::NoContext while logging and statistics work.
    virtual void diagnostic() {}
    // The model's termination block, called once per live process at the end of the run, after
    // the last endsim interrupt, in (module creation order, slot order). Writing statistics and
    // scalars from here works; scheduling does not, because there is nothing left to run.
    virtual void terminate() {}

    // Valid once the module has created the process.
    ProHandle self() const { return self_; }
    ProId id() const;
    ProHandle parent() const { return parent_; }
    ProcessorModule& module() const { return *module_; }
    bool attached() const { return module_ != nullptr; }
    rng::Rng& rng() { return rng_; }
    const std::string& tag() const { return tag_; }
    void set_tag(std::string t) { tag_ = std::move(t); }
    const FsmEngine& engine() const { return engine_; }
    FsmEngine& engine() { return engine_; }

    // Invocation context (valid during an invocation).
    const Interrupt& intrpt() const;
    void* argmem() const { return argmem_; }
    void* parmem() const { return parmem_; }
    ProHandle invoker() const { return invoker_; }
    InvokeMode invoke_mode() const { return mode_; }

private:
    friend class ProcessorModule;
    ProcessorModule* module_ = nullptr;
    ProHandle self_{}, parent_{}, invoker_{};
    InvokeMode mode_ = InvokeMode::Indirect;
    void* argmem_ = nullptr;
    void* parmem_ = nullptr;
    std::string tag_;
    rng::Rng rng_;
    FsmEngine engine_;
    std::unique_ptr<Binder> binder_;
    std::uint32_t active_ = 0;  // nesting depth of running invocations
};

using ProcessFactory = std::function<std::unique_ptr<Process>()>;

class ProcessModelRegistry {
public:
    KpStatus add(std::string name, ProcessFactory f);
    template <class D>
    KpStatus add(std::string name) {
        return add(std::move(name), [] { return std::unique_ptr<Process>(std::make_unique<D>()); });
    }
    const ProcessFactory* find(std::string_view name) const;
    std::vector<std::string> names() const;

private:
    std::map<std::string, ProcessFactory, std::less<>> m_;
};

// Attribute kinds the library's registry knows (oms_pr.h's OmsC_Attr_Type). StringList is
// accepted in the vocabulary but not representable in AttrValue, so it is refused.
enum class PrAttrType : std::uint8_t { Objid, String, Number, StringList, Prohandle, Pointer, Int32, Int64, Invalid };

// Discoverable process registry: a process publishes attributes under a name, with the node and
// module it belongs to, and others look it up by matching attributes. Discovery is scoped to one
// node, as oms_pr_process_discover's neighbour objid is. Thread-safe; results are ordered by
// handle (module objid, slot), never by registration order.
class ProcessRegistry {
public:
    struct Entry {
        ProHandle handle;
        ObjId node = kInvalidObjId;
        ObjId module = kInvalidObjId;
        std::string name;
        std::map<std::string, AttrValue, std::less<>> attrs;
    };
    void register_process(ObjId node, ObjId module, ProHandle h, std::string name);
    bool set_attr(ProHandle h, std::string_view attr, AttrValue v);
    std::optional<AttrValue> get_attr(ProHandle h, std::string_view attr) const;
    // All handles of `node` (kInvalidObjId = every node) whose name matches (empty = any) and
    // which carry every (attr, value) pair.
    std::vector<ProHandle> discover(ObjId node, std::string_view name,
                                    const std::vector<std::pair<std::string, AttrValue>>& match) const;
    std::optional<Entry> entry(ProHandle h) const;
    void unregister(ProHandle h);
    std::vector<Entry> entries() const;  // sorted by handle
    std::vector<Entry> entries_of(ObjId node) const;
    std::size_t size() const;

private:
    mutable std::mutex mu_;
    std::map<ProHandle, Entry> entries_;
};

}  // namespace netlab::process
