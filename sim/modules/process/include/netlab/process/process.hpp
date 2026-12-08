#pragma once
// Process base class (state variables live in the subclass) and the process-model registry.
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/kernel/event.hpp"
#include "netlab/process/fsm.hpp"
#include "netlab/process/types.hpp"
#include "netlab/rng/generator.hpp"

namespace netlab::process {

class Sim;

class Process {
public:
    virtual ~Process() = default;
    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;

    const FsmTable& fsm() const { return *fsm_; }
    Prohandle self() const { return handle_; }
    Prohandle parent() const { return parent_; }
    rng::Rng& rng() { return rng_; }

    // Run-time view (for tests / diagnostics).
    std::size_t current_state() const { return state_; }
    std::string_view current_state_name() const { return fsm_->states()[state_].name; }
    bool started() const { return started_; }
    bool blocked() const { return blocked_; }  // waiting in an unforced state
    const std::string& tag() const { return tag_; }

protected:
    explicit Process(std::shared_ptr<const FsmTable> fsm) : fsm_(std::move(fsm)) {}

private:
    friend class Sim;
    std::shared_ptr<const FsmTable> fsm_;
    Prohandle handle_{};
    Prohandle parent_{};
    rng::Rng rng_{};
    std::size_t state_ = 0;
    bool started_ = false;
    bool blocked_ = false;
    bool destroyed_ = false;  // destroy requested while running: reaped after the invocation
    void* parmem_ = nullptr;  // parent memory given to op_pro_create (non-owning)
    std::string tag_;
    Prohandle invoker_{};                 // who invoked us last (Direct) or invalid (Indirect)
    InvMode inv_mode_ = InvMode::Error;   // mode of the last invocation
    std::vector<kernel::EventHandle> events_;  // same-partition events scheduled by this process
};

// Name -> factory. Value type, owned by Sim (no globals; deterministic).
class ProcessModelRegistry {
public:
    using Factory = std::function<std::unique_ptr<Process>()>;
    void add(std::string name, Factory f) { factories_[std::move(name)] = std::move(f); }
    template <class D>
    void add(std::string name) {
        add(std::move(name), [] { return std::unique_ptr<Process>(std::make_unique<D>()); });
    }
    bool has(std::string_view name) const { return factories_.find(name) != factories_.end(); }
    std::unique_ptr<Process> create(std::string_view name) const;
    std::vector<std::string> names() const;

private:
    std::map<std::string, Factory, std::less<>> factories_;
};

// Discovery registry: named attributes per process (string values), queried deterministically.
class ProcessRegistry {
public:
    void set(Prohandle h, std::string name, std::string value);
    std::optional<std::string> get(Prohandle h, std::string_view name) const;
    void erase(Prohandle h);
    // Handles whose attribute `name` equals `value`, in (module, id) order.
    std::vector<Prohandle> discover(std::string_view name, std::string_view value) const;

private:
    std::map<Prohandle, std::map<std::string, std::string, std::less<>>> entries_;
};

}  // namespace netlab::process
