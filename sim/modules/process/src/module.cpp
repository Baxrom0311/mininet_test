#include "netlab/process/module.hpp"

#include <algorithm>
#include <utility>

#include "envelope.hpp"

namespace netlab::process {

namespace detail {
ProcessorModule*& current_module() {
    thread_local ProcessorModule* cur = nullptr;
    return cur;
}
}  // namespace detail

// Sets the current module / kernel context / interrupt for the duration of a scope and restores
// the previous values afterwards (nested invocations form a stack).
struct ProcessorModule::ScopedContext {
    ProcessorModule* mod;
    ProcessorModule* prev_mod;
    kernel::Context* prev_ctx;
    const Interrupt* prev_in;
    Process* prev_proc;

    ScopedContext(ProcessorModule* m, kernel::Context* ctx, const Interrupt* in)
        : mod(m), prev_mod(detail::current_module()), prev_ctx(m->kctx_), prev_in(m->cur_intrpt_), prev_proc(m->cur_proc_) {
        detail::current_module() = m;
        m->kctx_ = ctx;
        m->cur_intrpt_ = in;
        m->cur_proc_ = nullptr;
    }
    ~ScopedContext() {
        mod->cur_proc_ = prev_proc;
        mod->cur_intrpt_ = prev_in;
        mod->kctx_ = prev_ctx;
        detail::current_module() = prev_mod;
    }
    ScopedContext(const ScopedContext&) = delete;
    ScopedContext& operator=(const ScopedContext&) = delete;
};

ProcessorModule::ProcessorModule(Network& net, ObjId self, ObjId node, ModuleKind kind, ModuleAttrs attrs,
                                 InterruptSettings intr)
    : net_(&net), self_(self), node_(node), kind_(kind), attrs_(std::move(attrs)), intrpts_(intr) {}

ProcessorModule::~ProcessorModule() = default;

kernel::Priority ProcessorModule::kernel_priority() const {
    kernel::Priority p = -intrpts_.priority;
    if (intrpts_.super_priority) p -= 1'000'000;
    return p;
}

SimTime ProcessorModule::now() const {
    if (now_ovr_) return *now_ovr_;
    return kctx_ ? kctx_->now() : net_->now();
}

// ---- processes -------------------------------------------------------------------------------

KpStatus ProcessorModule::init_root() {
    auto r = create_process(attrs_.process_model, nullptr, ProHandle{});
    if (!r) {
        disabled_ = true;
        return kp_fail(r.error());
    }
    root_ = *r;
    return {};
}

KpResult<ProHandle> ProcessorModule::create_process(std::string_view model, void* parmem, ProHandle parent) {
    const ProcessFactory* f = net_->models().find(model);
    if (!f) {
        net_->report(
            RunError{RunError::Kind::Kp, self_, hname_ + ": unknown process model '" + std::string(model) + "'", now()});
        return kp_fail(KpError::NotFound);
    }
    std::unique_ptr<Process> proc = (*f)();
    if (!proc) return kp_fail(KpError::InvalidArgument);
    std::size_t slot = slots_.size();
    for (std::size_t i = 0; i < slots_.size(); ++i)
        if (!slots_[i].alive && !slots_[i].proc) {
            slot = i;
            break;
        }
    if (slot == slots_.size()) slots_.emplace_back();
    Slot& s = slots_[slot];
    s.proc = std::move(proc);
    s.alive = true;
    Process& p = *s.proc;
    p.module_ = this;
    p.self_ = ProHandle{self_, static_cast<std::uint32_t>(slot), s.gen};
    p.parent_ = parent;
    p.parmem_ = parmem;
    p.rng_ = rng::Rng(net_->config().seed, (static_cast<std::uint64_t>(node_) << 32) | self_, pro_counter_++);
    p.binder_ = std::make_unique<Binder>(&p);
    p.bind(*p.binder_);
    auto eng = FsmEngine::compile(p.fsm(), *p.binder_);
    if (!eng) {
        net_->report(RunError{RunError::Kind::Fsm, self_, hname_ + ": " + eng.error().message, now()});
        s.proc.reset();
        s.alive = false;
        ++s.gen;
        return kp_fail(KpError::FsmError);
    }
    p.engine_ = std::move(*eng);
    return p.self_;
}

Process* ProcessorModule::process(ProHandle h) {
    if (!h.valid() || h.module != self_ || h.slot >= slots_.size()) return nullptr;
    Slot& s = slots_[h.slot];
    if (!s.alive || s.gen != h.gen) return nullptr;
    return s.proc.get();
}

const Process* ProcessorModule::process(ProHandle h) const {
    if (!h.valid() || h.module != self_ || h.slot >= slots_.size()) return nullptr;
    const Slot& s = slots_[h.slot];
    if (!s.alive || s.gen != h.gen) return nullptr;
    return s.proc.get();
}

bool ProcessorModule::valid(ProHandle h) const { return process(h) != nullptr; }

std::size_t ProcessorModule::live_processes() const {
    return static_cast<std::size_t>(std::count_if(slots_.begin(), slots_.end(), [](const Slot& s) { return s.alive; }));
}

void ProcessorModule::report_fsm_error(const Process& p, const FsmError& e) {
    net_->report(RunError{RunError::Kind::Fsm, self_, hname_ + " [" + p.fsm().model + "]: " + e.message, now()});
}

KpStatus ProcessorModule::run_process(Process& p, InvokeMode mode, ProHandle invoker, void* argmem) {
    if (p.engine_.failed()) return kp_fail(KpError::FsmError);
    // An FSM has one current state, so a process that is already on the invocation stack cannot
    // be entered again (op_pro_invoke of itself or of an ancestor, a forced send or an access
    // interrupt that loops back into a running module). Refuse and report instead of corrupting
    // the state machine.
    if (p.active_ != 0) {
        net_->report(RunError{RunError::Kind::Kp, self_,
                              hname_ + " [" + p.fsm().model + "]: nested invocation of a process that is already running",
                              now()});
        return kp_fail(KpError::Reentrant);
    }
    Process* prev = cur_proc_;
    const InvokeMode prev_mode = p.mode_;
    const ProHandle prev_inv = p.invoker_;
    void* prev_arg = p.argmem_;
    cur_proc_ = &p;
    p.mode_ = mode;
    p.invoker_ = invoker;
    p.argmem_ = argmem;
    ++p.active_;
    // A temporary variable does not survive an invocation; a state variable does. On an authored
    // model each block is a base of the generated class, and this assigns the temporaries' base a
    // fresh value - which is the whole of the distinction the model file draws between the two.
    // Every model compiled into this build inherits the default, which does nothing.
    p.reset_temporaries();
    auto r = p.engine_.invoke();
    --p.active_;
    p.argmem_ = prev_arg;
    p.invoker_ = prev_inv;
    p.mode_ = prev_mode;
    cur_proc_ = prev;
    if (!r) {
        report_fsm_error(p, r.error());
        return kp_fail(KpError::FsmError);
    }
    return {};
}

KpStatus ProcessorModule::dispatch(const Interrupt& in, ProHandle target) {
    if (!target.valid()) target = root_;
    Process* p = process(target);
    if (!p) {
        net_->log(hname_ + ": " + std::string(to_string(in.type)) + " interrupt for a destroyed process dropped",
                  self_, in.time);
        return kp_fail(KpError::InvalidProcess);
    }
    return run_process(*p, InvokeMode::Indirect, ProHandle{}, nullptr);
}

KpStatus ProcessorModule::invoke(ProHandle h, void* argmem) {
    if (!kctx_ || !cur_intrpt_) return kp_fail(KpError::NoContext);
    const ProHandle invoker = cur_proc_ ? cur_proc_->self() : ProHandle{};
    if (h.module == self_) {
        Process* p = process(h);
        if (!p) return kp_fail(KpError::InvalidProcess);
        return run_process(*p, InvokeMode::Direct, invoker, argmem);
    }
    ProcessorModule* dest = net_->module(h.module);
    if (!dest) return kp_fail(KpError::InvalidProcess);
    if (dest->part_ != part_) return kp_fail(KpError::CrossPartition);
    Process* p = dest->process(h);
    if (!p) return kp_fail(KpError::InvalidProcess);
    auto ctx2 = kctx_->rebind(dest->kid_);
    if (!ctx2) return kp_fail(KpError::CrossPartition);
    Interrupt copy = *cur_intrpt_;
    ScopedContext sc(dest, &*ctx2, &copy);
    ++dest->nesting_;
    auto r = dest->run_process(*p, InvokeMode::Direct, invoker, argmem);
    if (--dest->nesting_ == 0) dest->reap();
    return r;
}

KpStatus ProcessorModule::destroy_process(ProHandle h) {
    if (h.module != self_) {
        ProcessorModule* dest = net_->module(h.module);
        if (!dest) return kp_fail(KpError::InvalidProcess);
        if (dest->part_ != part_) return kp_fail(KpError::CrossPartition);
        return dest->destroy_process(h);
    }
    Process* p = process(h);
    if (!p) return kp_fail(KpError::InvalidProcess);
    if (h == root_) return kp_fail(KpError::InvalidProcess);  // the root lives as long as the module
    Slot& s = slots_[h.slot];
    s.alive = false;
    net_->registry().unregister(h);
    if (p->active_ == 0) {
        // not on the invocation stack: destroy at once (the handle's generation is retired)
        s.proc.reset();
        ++s.gen;
    } else {
        dead_.push_back(h.slot);  // destroying itself (or an ancestor on the stack): defer
    }
    return {};
}

// ---- the blocks the module calls, not the machine ---------------------------------------------
// Both run with this module current (so the KP layer resolves) and with no interrupt of their
// own: they are not invocations, the FSM does not advance, and a KP that needs an interrupt
// answers KpError::NoContext rather than reading a stale one. Logging, statistics and scalars
// work, which is what a diagnostic and an end-of-run obligation are made of.

KpStatus ProcessorModule::run_diagnostic(ProHandle h) {
    Process* p = process(h);
    if (!p) return kp_fail(KpError::InvalidProcess);
    ScopedContext sc(this, kctx_, cur_intrpt_);
    cur_proc_ = p;
    p->diagnostic();
    return {};
}

KpStatus ProcessorModule::diagnose() {
    // Slot order, which is creation order and is the same for every thread count.
    KpStatus st;
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        if (!slots_[i].alive || !slots_[i].proc) continue;
        if (auto r = run_diagnostic(slots_[i].proc->self()); !r) st = r;
    }
    return st;
}

void ProcessorModule::run_terminations() {
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        if (!slots_[i].alive || !slots_[i].proc) continue;
        Process* p = slots_[i].proc.get();
        ScopedContext sc(this, kctx_, cur_intrpt_);
        cur_proc_ = p;
        p->terminate();
    }
}

void ProcessorModule::reap() {
    for (std::uint32_t slot : dead_) {
        Slot& s = slots_[slot];
        if (s.proc && s.proc->active_ != 0) continue;  // still on the stack: keep for the next reap
        s.proc.reset();
        ++s.gen;
    }
    std::erase_if(dead_, [this](std::uint32_t slot) { return !slots_[slot].proc; });
}

// ---- scheduling ------------------------------------------------------------------------------

std::shared_ptr<ProcessorModule::Envelope> ProcessorModule::make_envelope(IntrptType type, int code, int index,
                                                                         ProHandle target) const {
    auto env = std::make_shared<Envelope>();
    env->type = type;
    env->code = code;
    env->index = index;
    env->source = self_;
    env->target = target;
    env->ici = installed_ici_;
    env->state = installed_state_;
    return env;
}

KpResult<Evhandle> ProcessorModule::post(ProcessorModule& dest, SimTime at, std::shared_ptr<Envelope> env) {
    if (!kctx_) return kp_fail(KpError::NoContext);
    const SimTime now = kctx_->now();
    if (at < now) {
        net_->report(RunError{RunError::Kind::Kp, self_, hname_ + ": interrupt scheduled in the past", now});
        return kp_fail(KpError::Kernel);
    }
    env->ev_owner = self_;
    env->ev_id = ++ev_ids_;
    kernel::Message msg;
    msg.kind = static_cast<std::uint32_t>(env->type);
    msg.a = static_cast<std::uint64_t>(static_cast<std::uint32_t>(env->code));
    msg.b = env->ev_id;
    const IntrptType type = env->type;
    const int code = env->code;
    const ProHandle target = env->target;
    msg.payload = std::move(env);
    auto r = kctx_->send(dest.kid_, at - now, std::move(msg), dest.kernel_priority());
    if (!r) {
        net_->report(RunError{RunError::Kind::Kernel, self_,
                              hname_ + ": kernel refused to schedule: " + std::string(kernel::to_string(r.error())),
                              now});
        return kp_fail(KpError::Kernel);
    }
    Evhandle h;
    h.handle = *r;
    h.time = at;
    h.code = code;
    h.type = type;
    h.module = self_;
    h.id = ev_ids_;
    // A cross-partition event lives in the kernel's remote-handle table (the sending partition
    // owns it); its pending/cancel state is answered by the kernel, so it is not tracked here.
    h.cross_partition = r->remote();
    if (!h.cross_partition) pending_[h.id] = Pending{h.handle, type, target};
    return h;
}

KpResult<Evhandle> ProcessorModule::schedule_self(SimTime at, int code) {
    const ProHandle target = cur_proc_ ? cur_proc_->self() : root_;
    return post(*this, at, make_envelope(IntrptType::Self, code, -1, target));
}

KpResult<Evhandle> ProcessorModule::schedule_remote(SimTime at, int code, ObjId module) {
    ProcessorModule* dest = net_->module(module);
    if (!dest) return kp_fail(KpError::InvalidObject);
    return post(*dest, at, make_envelope(IntrptType::Remote, code, -1, ProHandle{}));
}

KpResult<Evhandle> ProcessorModule::schedule_process(ProHandle h, SimTime at, int code) {
    ProcessorModule* dest = net_->module(h.module);
    if (!dest) return kp_fail(KpError::InvalidProcess);
    if (dest->part_ == part_ && !dest->valid(h)) return kp_fail(KpError::InvalidProcess);
    return post(*dest, at, make_envelope(IntrptType::Process, code, -1, h));
}

KpResult<Evhandle> ProcessorModule::schedule_call(SimTime at, int code, std::function<void(void*)> fn, void* arg) {
    if (!fn) return kp_fail(KpError::InvalidArgument);
    // The reference runs a procedure interrupt AS the process that scheduled it. Its callbacks
    // take no state pointer -- `tcp/tcp_conn_v3.pr.c:2487` declares both parameters
    // `PRG_ARG_UNUSED` and `:2413` schedules it with `OPC_NIL` -- and the body still resolves
    // `op_sv_ptr` through the `#define tcb_ptr op_sv_ptr->tcb_ptr` family at `:646-655`. Only
    // "the scheduling process is current" explains that. Record it here; `handle` makes it
    // current. Finding K8.
    auto env = make_envelope(IntrptType::Procedure, code, -1, cur_proc_ ? cur_proc_->self() : root_);
    env->fn = std::move(fn);
    env->arg = arg;
    return post(*this, at, std::move(env));
}

KpStatus ProcessorModule::force_remote(int code, ObjId module) {
    ProcessorModule* dest = net_->module(module);
    if (!dest) return kp_fail(KpError::InvalidObject);
    Interrupt in;
    in.type = IntrptType::Remote;
    in.code = code;
    in.source = self_;
    in.ici = installed_ici_;
    in.state = installed_state_;
    return deliver_now(*dest, std::move(in), nullptr, ProHandle{});
}

// A cross-partition event is pending exactly while the kernel can still revoke it, i.e. while
// `now + D(sender partition, destination partition) <= event time`: a cancellation travels under
// the same lookahead as the event. Later the answer is `false` (deterministically, for any thread
// count) even though the event has not fired yet, and Network::late_cancels() counts the refusal.
bool ProcessorModule::ev_pending(const Evhandle& h) const {
    if (!h.valid()) return false;
    if (h.cross_partition) return kctx_ && kctx_->pending(h.handle);
    const ProcessorModule* owner = h.module == self_ ? this : net_->module(h.module);
    return owner && owner->pending_.contains(h.id);
}

KpStatus ProcessorModule::ev_cancel(const Evhandle& h) {
    if (!kctx_) return kp_fail(KpError::NoContext);
    if (!h.valid()) return kp_fail(KpError::InvalidHandle);
    // Cross-partition events are cancellable too (the kernel sends an anti-message); the handle is
    // owned by the scheduling partition, so only a module of that partition can revoke it.
    if (!kctx_->cancel(h.handle)) return kp_fail(KpError::Kernel);  // delivered, cancelled or too late
    if (!h.cross_partition) {
        ProcessorModule* owner = h.module == self_ ? this : net_->module(h.module);
        if (owner && owner->part_ == part_) owner->mark_delivered(h.id);
    }
    return {};
}

std::size_t ProcessorModule::clear_self_intrpts(ProHandle p) {
    if (!kctx_) return 0;
    std::vector<std::uint64_t> hit;
    for (const auto& [id, ev] : pending_)
        if (ev.type == IntrptType::Self && (!p.valid() || ev.target == p)) hit.push_back(id);
    std::size_t n = 0;
    for (std::uint64_t id : hit) {
        auto it = pending_.find(id);
        if (it == pending_.end()) continue;
        if (kctx_->cancel(it->second.handle)) ++n;
        pending_.erase(it);
    }
    return n;
}

int ProcessorModule::max_in_stream() const {
    for (std::size_t i = in_.size(); i > 0; --i)
        if (in_[i - 1].stream != kInvalidObjId) return static_cast<int>(i - 1);
    return -1;
}

int ProcessorModule::max_out_stream() const {
    for (std::size_t i = out_.size(); i > 0; --i)
        if (out_[i - 1].stream != kInvalidObjId) return static_cast<int>(i - 1);
    return -1;
}

Evhandle ProcessorModule::current_evhandle() const {
    Evhandle h;
    if (!cur_intrpt_) return h;
    h.handle = cur_intrpt_->kernel_handle;
    h.time = cur_intrpt_->time;
    h.code = cur_intrpt_->code;
    h.type = cur_intrpt_->type;
    h.module = cur_intrpt_->ev_owner;
    h.id = cur_intrpt_->ev_id;
    return h;
}

void ProcessorModule::set_intrpt_enabled(IntrptType t, int index, bool on) {
    const auto key = std::pair<int, int>{static_cast<int>(t), index};
    if (on) {
        disabled_intrpts_.erase(key);
    } else {
        disabled_intrpts_.insert(key);
    }
}

bool ProcessorModule::intrpt_enabled(IntrptType t, int index) const {
    if (disabled_intrpts_.empty()) return true;
    return !disabled_intrpts_.contains({static_cast<int>(t), index}) &&
           !disabled_intrpts_.contains({static_cast<int>(t), -1});
}

void ProcessorModule::schedule_regular() {
    if (intrpts_.interval <= SimTime{} || !kctx_) return;
    (void)post(*this, kctx_->now() + intrpts_.interval, make_envelope(IntrptType::Regular, 0, -1, ProHandle{}));
}

// ---- delivery ---------------------------------------------------------------------------------

KpStatus ProcessorModule::deliver_now(ProcessorModule& dest, Interrupt in, packet::Packet* pk, ProHandle target) {
    if (!kctx_) return kp_fail(KpError::NoContext);
    if (dest.part_ != part_) return kp_fail(KpError::CrossPartition);
    if (net_->after_end(kctx_->now())) return kp_fail(KpError::SimEnded);
    if (dest.disabled_) return kp_fail(KpError::Disabled);
    auto ctx2 = kctx_->rebind(dest.kid_);
    if (!ctx2) return kp_fail(KpError::CrossPartition);
    in.time = kctx_->now();
    // Every synchronous delivery runs while this module is suspended inside the call, so the
    // ICI it installed is still live and the receiver may answer through it (op_intrpt_ici_mut).
    if (installed_ici_) in.ici_owner = self_;
    const int index = in.type == IntrptType::Stat ? in.stat : in.strm;
    // A disabled interrupt is not delivered, but a packet still belongs in the input stream (the
    // destination reads it later with op_pk_get); anything else loses it.
    const bool enabled = dest.intrpt_enabled(in.type, index);
    if (!enabled && !pk) return {};
    if (pk) {
        if (in.strm < 0 || static_cast<std::size_t>(in.strm) >= dest.in_.size()) return kp_fail(KpError::InvalidStream);
    }
    {  // refuse before the packet is handed over, so the caller still owns it
        const ProHandle t = target.valid() ? target : dest.root_;
        const Process* p = dest.process(t);
        if (p && p->active_ != 0) {
            net_->report(RunError{RunError::Kind::Kp, self_,
                                  hname_ + ": nested " + std::string(to_string(in.type)) + " delivery to " +
                                      dest.hname_ + " whose process is already running",
                                  in.time});
            return kp_fail(KpError::Reentrant);
        }
    }
    ScopedContext sc(&dest, &*ctx2, &in);
    ++dest.nesting_;
    ++dest.handled_;
    if (pk) dest.in_[static_cast<std::size_t>(in.strm)].queue.push_back(std::move(*pk));
    KpStatus r;
    if (!enabled) {
        if (--dest.nesting_ == 0) dest.reap();
        return {};
    }
    if (in.type == IntrptType::Stat && in.stat >= 0 && static_cast<std::size_t>(in.stat) < dest.instat_.size()) {
        dest.instat_[static_cast<std::size_t>(in.stat)].value = in.stat_value;
        dest.instat_[static_cast<std::size_t>(in.stat)].written = true;
    }
    r = dest.dispatch(in, target);
    if (--dest.nesting_ == 0) dest.reap();
    return r;
}

void ProcessorModule::handle(kernel::Context& ctx, const kernel::Message& msg) {
    const auto* env = static_cast<const Envelope*>(msg.payload.get());
    if (!env) return;
    ++handled_;
    if (env->ev_id != 0 && env->ev_owner != kInvalidObjId) {
        ProcessorModule* owner = env->ev_owner == self_ ? this : net_->module(env->ev_owner);
        if (owner && owner->part_ == part_) owner->mark_delivered(env->ev_id);
    }
    if (disabled_) return;
    if (env->type != IntrptType::EndSim && net_->after_end(ctx.now())) return;
    // A disabled interrupt is dropped, but a packet is still deposited in its input stream.
    const bool enabled = intrpt_enabled(env->type, env->index);
    if (!enabled && env->type != IntrptType::Stream) return;

    Interrupt in;
    in.type = env->type;
    in.code = env->code;
    in.source = env->source;
    in.ici = env->ici;
    in.time = ctx.now();
    in.state = env->state;
    in.ev_owner = env->ev_owner;
    in.ev_id = env->ev_id;
    in.stat_value = env->stat_value;
    // An endsim interrupt after op_sim_end is reported at the time the simulation ended, not at
    // the horizon the kernel was still running towards.
    if (env->type == IntrptType::EndSim && net_->sim_ended()) {
        in.time = net_->end_time();
        now_ovr_ = in.time;
    }
    if (env->type == IntrptType::Stream || env->type == IntrptType::Access) in.strm = env->index;
    if (env->type == IntrptType::Stat) in.stat = env->index;

    ScopedContext sc(this, &ctx, &in);
    ++nesting_;
    switch (env->type) {
        case IntrptType::Stream: {
            if (env->index < 0 || static_cast<std::size_t>(env->index) >= in_.size()) {
                net_->report(RunError{RunError::Kind::Kp, self_, hname_ + ": packet for an unknown input stream", in.time});
                break;
            }
            in_[static_cast<std::size_t>(env->index)].queue.push_back(std::move(env->pk));
            if (!env->quiet && enabled) (void)dispatch(in, ProHandle{});
            break;
        }
        case IntrptType::Procedure: {
            // Current process, but NOT an invocation: the reference calls a C function, it does
            // not drive the state machine, so no transition runs and the FSM does not advance.
            // ScopedContext restores the previous value on the way out. A process destroyed
            // between the schedule and the firing leaves `process()` null and the callback then
            // runs exactly as it did before. Finding K8.
            if (Process* p = process(env->target)) cur_proc_ = p;
            if (env->fn) env->fn(env->arg);
            break;
        }
        case IntrptType::Stat: {
            if (env->index >= 0 && static_cast<std::size_t>(env->index) < instat_.size()) {
                instat_[static_cast<std::size_t>(env->index)].value = env->stat_value;
                instat_[static_cast<std::size_t>(env->index)].written = true;
            }
            (void)dispatch(in, ProHandle{});
            break;
        }
        case IntrptType::Self:
        case IntrptType::Process:
            (void)dispatch(in, env->target);
            break;
        case IntrptType::BeginSim:
            (void)dispatch(in, ProHandle{});
            schedule_regular();
            break;
        case IntrptType::Regular:
            (void)dispatch(in, ProHandle{});
            schedule_regular();
            break;
        default:
            (void)dispatch(in, ProHandle{});
            break;
    }
    if (--nesting_ == 0) reap();
    now_ovr_.reset();
}

// ---- streams -----------------------------------------------------------------------------------

KpStatus ProcessorModule::add_in_stream(int index, ObjId stream, ObjId src_module, int src_index) {
    if (index < 0 || index > 4096) return kp_fail(KpError::InvalidStream);
    if (static_cast<std::size_t>(index) >= in_.size()) in_.resize(static_cast<std::size_t>(index) + 1);
    InStream& s = in_[static_cast<std::size_t>(index)];
    if (s.stream != kInvalidObjId) return kp_fail(KpError::Duplicate);
    s.stream = stream;
    s.src_module = src_module;
    s.src_index = src_index;
    return {};
}

KpStatus ProcessorModule::add_out_stream(int index, ObjId stream, ObjId dest_module, int dest_index, SimTime delay,
                                         IntrptMethod m) {
    if (index < 0 || index > 4096) return kp_fail(KpError::InvalidStream);
    if (static_cast<std::size_t>(index) >= out_.size()) out_.resize(static_cast<std::size_t>(index) + 1);
    OutStream& s = out_[static_cast<std::size_t>(index)];
    if (s.stream != kInvalidObjId) return kp_fail(KpError::Duplicate);
    s.stream = stream;
    s.dest_module = dest_module;
    s.dest_index = dest_index;
    s.delay = delay;
    s.method = m;
    return {};
}

KpStatus ProcessorModule::pk_send(packet::Packet pk, int outstrm, SimTime extra_delay, bool quiet, bool forced) {
    if (!kctx_) return kp_fail(KpError::NoContext);
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    if (outstrm < 0 || static_cast<std::size_t>(outstrm) >= out_.size()) return kp_fail(KpError::InvalidStream);
    const OutStream& o = out_[static_cast<std::size_t>(outstrm)];
    if (o.dest_module == kInvalidObjId) return kp_fail(KpError::InvalidStream);
    ProcessorModule* dest = net_->module(o.dest_module);
    if (!dest) return kp_fail(KpError::InvalidStream);
    if (forced || o.method == IntrptMethod::Forced) {
        Interrupt in;
        in.type = IntrptType::Stream;
        in.strm = o.dest_index;
        in.source = self_;
        in.ici = installed_ici_;
        in.state = installed_state_;
        return deliver_now(*dest, std::move(in), &pk, ProHandle{});
    }
    if (extra_delay < SimTime{}) return kp_fail(KpError::InvalidArgument);
    if (quiet && o.delay + extra_delay == SimTime{} && dest->part_ == part_) {
        // zero-delay quiet send: the packet is in the destination's stream when this call returns
        // (the pull idiom: op_strm_access at the destination, then op_pk_get)
        if (o.dest_index < 0 || static_cast<std::size_t>(o.dest_index) >= dest->in_.size()) return kp_fail(KpError::InvalidStream);
        dest->in_[static_cast<std::size_t>(o.dest_index)].queue.push_back(std::move(pk));
        return {};
    }
    auto env = make_envelope(IntrptType::Stream, 0, o.dest_index, ProHandle{});
    env->pk = std::move(pk);
    env->quiet = quiet;
    auto r = post(*dest, kctx_->now() + o.delay + extra_delay, std::move(env));
    if (!r) return kp_fail(r.error());
    return {};
}

KpStatus ProcessorModule::pk_deliver(packet::Packet pk, ObjId dest_module, int instrm, SimTime delay, bool quiet,
                                     bool forced) {
    if (!kctx_) return kp_fail(KpError::NoContext);
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    ProcessorModule* dest = net_->module(dest_module);
    if (!dest) return kp_fail(KpError::InvalidObject);
    if (instrm < 0 || instrm > 4096) return kp_fail(KpError::InvalidStream);
    if (forced) {
        if (dest->part_ != part_) return kp_fail(KpError::CrossPartition);
        if (static_cast<std::size_t>(instrm) >= dest->in_.size()) dest->in_.resize(static_cast<std::size_t>(instrm) + 1);
        Interrupt in;
        in.type = IntrptType::Stream;
        in.strm = instrm;
        in.source = self_;
        in.ici = installed_ici_;
        in.state = installed_state_;
        return deliver_now(*dest, std::move(in), &pk, ProHandle{});
    }
    if (delay < SimTime{}) return kp_fail(KpError::InvalidArgument);
    auto env = make_envelope(IntrptType::Stream, 0, instrm, ProHandle{});
    env->pk = std::move(pk);
    env->quiet = quiet;
    auto r = post(*dest, kctx_->now() + delay, std::move(env));
    if (!r) return kp_fail(r.error());
    return {};
}

KpResult<packet::Packet> ProcessorModule::pk_get(int instrm) {
    if (instrm < 0 || static_cast<std::size_t>(instrm) >= in_.size()) return kp_fail(KpError::InvalidStream);
    auto& q = in_[static_cast<std::size_t>(instrm)].queue;
    if (q.empty()) return kp_fail(KpError::EmptyStream);
    packet::Packet pk = std::move(q.front());
    q.pop_front();
    return pk;
}

KpResult<bool> ProcessorModule::strm_empty(int instrm) const {
    if (instrm < 0 || static_cast<std::size_t>(instrm) >= in_.size()) return kp_fail(KpError::InvalidStream);
    return in_[static_cast<std::size_t>(instrm)].queue.empty();
}

KpStatus ProcessorModule::strm_flush(int instrm) {
    if (instrm < 0 || static_cast<std::size_t>(instrm) >= in_.size()) return kp_fail(KpError::InvalidStream);
    in_[static_cast<std::size_t>(instrm)].queue.clear();
    return {};
}

KpStatus ProcessorModule::strm_access(int instrm) {
    if (instrm < 0 || static_cast<std::size_t>(instrm) >= in_.size()) return kp_fail(KpError::InvalidStream);
    const InStream& s = in_[static_cast<std::size_t>(instrm)];
    if (s.src_module == kInvalidObjId) return kp_fail(KpError::InvalidStream);
    ProcessorModule* src = net_->module(s.src_module);
    if (!src) return kp_fail(KpError::InvalidStream);
    Interrupt in;
    in.type = IntrptType::Access;
    in.strm = s.src_index;
    in.source = self_;
    in.ici = installed_ici_;
    in.state = installed_state_;
    return deliver_now(*src, std::move(in), nullptr, ProHandle{});
}

// ---- statistics --------------------------------------------------------------------------------

results::SeriesBounds series_bounds_for(StatScope scope) {
    return scope == StatScope::Global ? results::SeriesBounds::global() : results::SeriesBounds::attached_undefined();
}

KpResult<Stathandle> ProcessorModule::stat_obj_reg(ObjId obj, std::string_view name, int index, StatScope scope) {
    if (name.empty()) return kp_fail(KpError::InvalidArgument);
    if (!net_->valid(obj)) return kp_fail(KpError::InvalidObject);
    for (std::size_t i = 0; i < stats_.size(); ++i)
        if (stats_[i].owner == obj && stats_[i].name == name && stats_[i].dim_index == index &&
            stats_[i].scope == scope)
            return Stathandle{self_, static_cast<std::uint32_t>(i), 1};
    StatRec rec;
    rec.name = std::string(name);
    rec.scope = scope;
    rec.dim_index = index;
    rec.owner = obj;
    rec.bounds = series_bounds_for(scope);
    stats_.push_back(std::move(rec));
    return Stathandle{self_, static_cast<std::uint32_t>(stats_.size() - 1), 1};
}

const ProcessorModule::StatRec* ProcessorModule::find_obj_stat(ObjId obj, std::string_view name, int index,
                                                               StatScope scope) const {
    for (const StatRec& rec : stats_)
        if (rec.owner == obj && rec.name == name && rec.dim_index == index && rec.scope == scope) return &rec;
    return nullptr;
}

KpResult<Stathandle> ProcessorModule::stat_reg(std::string_view name, int index, StatScope scope) {
    if (name.empty()) return kp_fail(KpError::InvalidArgument);
    for (std::size_t i = 0; i < stats_.size(); ++i)
        if (stats_[i].owner == kInvalidObjId && stats_[i].name == name && stats_[i].dim_index == index &&
            stats_[i].scope == scope)
            return Stathandle{self_, static_cast<std::uint32_t>(i), 1};
    StatRec rec;
    rec.name = std::string(name);
    rec.scope = scope;
    rec.dim_index = index;
    rec.bounds = series_bounds_for(scope);
    stats_.push_back(std::move(rec));
    const auto idx = static_cast<std::uint32_t>(stats_.size() - 1);
    for (auto& w : wires_out_)
        if (w.stat_index == kStatIndexNone && w.src_stat == name) w.stat_index = static_cast<int>(idx);
    return Stathandle{self_, idx, 1};
}

bool ProcessorModule::stat_valid(const Stathandle& h) const {
    return h.valid() && h.module == self_ && h.index < stats_.size();
}

KpStatus ProcessorModule::stat_write(const Stathandle& h, double v, SimTime t) {
    if (!stat_valid(h)) return kp_fail(KpError::InvalidStat);
    StatRec& rec = stats_[h.index];
    const double old = rec.last;
    rec.samples.push_back(Sample{t, v});
    rec.last = v;
    rec.written = true;
    if (!wires_out_.empty() && kctx_) stat_wires_evaluate(static_cast<int>(h.index), old, v);
    return {};
}

KpStatus ProcessorModule::stat_annotate(const Stathandle& h, std::string_view text) {
    if (!stat_valid(h)) return kp_fail(KpError::InvalidStat);
    stats_[h.index].annotation = std::string(text);
    return {};
}

KpStatus ProcessorModule::stat_rename(const Stathandle& h, std::string_view display_name) {
    if (!stat_valid(h)) return kp_fail(KpError::InvalidStat);
    if (display_name.empty()) return kp_fail(KpError::InvalidArgument);
    stats_[h.index].display_name = std::string(display_name);
    return {};
}

const ProcessorModule::StatRec* ProcessorModule::find_stat(std::string_view name, int index, StatScope scope) const {
    for (const auto& s : stats_)
        if (s.owner == kInvalidObjId && s.name == name && s.dim_index == index && s.scope == scope) return &s;
    return nullptr;
}

KpResult<double> ProcessorModule::instat(int index) const {
    if (index < 0 || static_cast<std::size_t>(index) >= instat_.size()) return kp_fail(KpError::InvalidStat);
    const InStatwire& w = instat_[static_cast<std::size_t>(index)];
    if (!w.written) return kp_fail(KpError::NotFound);
    return w.value;
}

KpStatus ProcessorModule::add_out_statwire(ObjId wire, std::string_view src_stat, ObjId dest_module, int dest_index,
                                           SimTime delay, IntrptMethod m, StatwireTriggers t) {
    if (src_stat.empty() || dest_index < 0) return kp_fail(KpError::InvalidArgument);
    OutStatwire w;
    w.wire = wire;
    w.src_stat = std::string(src_stat);
    w.dest_module = dest_module;
    w.dest_index = dest_index;
    w.delay = delay;
    w.method = m;
    w.trig = t;
    for (std::size_t i = 0; i < stats_.size(); ++i)
        if (stats_[i].name == src_stat) {
            w.stat_index = static_cast<int>(i);
            break;
        }
    wires_out_.push_back(std::move(w));
    return {};
}

KpStatus ProcessorModule::add_in_statwire(int index, ObjId wire, ObjId src_module) {
    if (index < 0 || index > 4096) return kp_fail(KpError::InvalidArgument);
    if (static_cast<std::size_t>(index) >= instat_.size()) instat_.resize(static_cast<std::size_t>(index) + 1);
    InStatwire& w = instat_[static_cast<std::size_t>(index)];
    if (w.wire != kInvalidObjId) return kp_fail(KpError::Duplicate);
    w.wire = wire;
    w.src_module = src_module;
    return {};
}

void ProcessorModule::stat_wires_evaluate(int stat_index, double old_v, double new_v) {
    for (const OutStatwire& w : wires_out_) {
        if (w.stat_index != stat_index) continue;
        const StatwireTriggers& t = w.trig;
        const bool fire = (t.rising && new_v > old_v) || (t.falling && new_v < old_v) ||
                          (t.repeated && new_v == old_v) ||
                          (t.zero_crossing && ((old_v < 0 && new_v >= 0) || (old_v > 0 && new_v <= 0))) ||
                          (t.low_enabled() && old_v > t.low && new_v <= t.low) ||
                          (t.high_enabled() && old_v < t.high && new_v >= t.high);
        if (!fire) continue;
        ProcessorModule* dest = net_->module(w.dest_module);
        if (!dest) continue;
        if (w.method == IntrptMethod::Forced) {
            Interrupt in;
            in.type = IntrptType::Stat;
            in.stat = w.dest_index;
            in.stat_value = new_v;
            in.source = self_;
            in.ici = installed_ici_;
            in.state = installed_state_;
            (void)deliver_now(*dest, std::move(in), nullptr, ProHandle{});
        } else {
            auto env = make_envelope(IntrptType::Stat, 0, w.dest_index, ProHandle{});
            env->stat_value = new_v;
            (void)post(*dest, kctx_->now() + w.delay, std::move(env));
        }
    }
}

void ProcessorModule::scalar_write(std::string_view name, double v) {
    scalars_.push_back(ScalarRecord{hname_, std::string(name), v});
}

}  // namespace netlab::process
