#include "netlab/process/sim.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace netlab::process {

namespace {

constexpr std::uint32_t kKindQuietStrm = 100;  // packet delivery without interrupt
constexpr std::uint32_t kKindBegsim = static_cast<std::uint32_t>(IntrptType::Begsim);
constexpr std::size_t kLivelockBudget = 100000;

thread_local std::vector<Sim::Frame*> tls_frames;

struct FramePush {
    explicit FramePush(Sim::Frame* f) { tls_frames.push_back(f); }
    ~FramePush() { tls_frames.pop_back(); }
    FramePush(const FramePush&) = delete;
    FramePush& operator=(const FramePush&) = delete;
};

std::string kernel_message(kernel::Error e) { return std::string("kernel: ") + std::string(kernel::to_string(e)); }

}  // namespace

struct Sim::Payload {
    packet::Packet pk;
    IciPtr ici;
    double stat_value = 0.0;
    bool stat_trigger = false;
    IntrptCallback cb;
    void* cb_state = nullptr;
    std::int32_t target_pid = -1;
    Objid source = kObjidInvalid;
};

Sim::Frame* Sim::current() { return tls_frames.empty() ? nullptr : tls_frames.back(); }

Sim::Sim(Config cfg)
    : cfg_(cfg), kernel_(kernel::Config{cfg.partitions, cfg.threads}), attrs_(std::make_shared<MapAttributeStore>()) {
    attrs_->set(0, "seed", static_cast<std::int64_t>(cfg.seed));
}

Sim::~Sim() = default;

// ---------------------------------------------------------------- building

void Sim::set_attribute_store(std::shared_ptr<AttributeStore> store) {
    if (!store) return;
    for (Objid id = 0; topo_.valid(id); ++id)
        for (const auto& n : attrs_->names(id))
            if (!store->exists(id, n)) store->set(id, n, *attrs_->get(id, n));
    attrs_ = std::move(store);
}

Objid Sim::add_node(std::string name, kernel::PartitionId partition) {
    Node n;
    n.id = topo_.add(ObjType::NodeFix, 0, name);
    n.name = std::move(name);
    n.partition = partition;
    nodes_.push_back(std::move(n));
    return nodes_.back().id;
}

void Sim::set_module_defaults(Objid module, ObjType type, std::string_view model) {
    attrs_->set(module, "process model", std::string(model));
    attrs_->set(module, "begsim intrpt", Toggle{true});
    attrs_->set(module, "endsim intrpt", Toggle{false});
    attrs_->set(module, "failure intrpts", Toggle{false});
    attrs_->set(module, "recovery intrpts", Toggle{false});
    attrs_->set(module, "intrpt interval", std::string("disabled"));
    attrs_->set(module, "priority", std::int64_t{0});
    attrs_->set(module, "super priority", Toggle{false});
    if (type == ObjType::Queue) attrs_->set(module, "subqueue", std::string("compound"));
}

Result<Objid> Sim::add_processor(Objid node, std::string name, std::string process_model) {
    if (topo_.type_of(node) != ObjType::NodeFix) return fail(Errc::invalid_object, "not a node");
    if (!models_.has(process_model)) return fail(Errc::invalid_argument, "unknown process model " + process_model);
    auto m = std::make_unique<Module>();
    m->id = topo_.add(ObjType::Proc, node, name);
    m->node = node;
    m->index = static_cast<std::uint32_t>(modules_.size());
    m->type = ObjType::Proc;
    m->name = std::move(name);
    m->model = std::move(process_model);
    m->ids = packet::PacketIdGenerator(static_cast<std::uint16_t>(m->index + 1));
    const Objid id = m->id;
    const kernel::PartitionId part = nodes_[static_cast<std::size_t>(node) - 0].partition;  // nodes_ index == node-1
    (void)part;
    kernel::PartitionId partition = 0;
    for (const auto& n : nodes_)
        if (n.id == node) partition = n.partition;
    auto kid = kernel_.add_module(partition, [this, id](kernel::Context& ctx, const kernel::Message& msg) {
        handler(ctx, id, msg);
    });
    if (!kid) return fail(Errc::kernel, kernel_message(kid.error()));
    m->kid = *kid;
    set_module_defaults(id, ObjType::Proc, m->model);
    module_by_id_[id] = m->index;
    for (auto& n : nodes_)
        if (n.id == node) n.modules.push_back(id);
    modules_.push_back(std::move(m));
    return id;
}

Result<Objid> Sim::add_queue(Objid node, std::string name, std::string process_model, std::size_t subqueues) {
    auto r = add_processor(node, std::move(name), std::move(process_model));
    if (!r) return r;
    Module& m = *module(*r);
    m.type = ObjType::Queue;
    topo_ = topo_;  // no-op; type stays Proc in the tree? fix below
    // Re-type the object in the tree: Topology has no setter; the object was added as Proc. Recreate type via
    // a dedicated path would complicate the API, so subqueue children carry the queue nature and we
    // expose the module type through Module::type and op_id_to_type.
    for (std::size_t i = 0; i < subqueues; ++i) {
        Objid sq = topo_.add(ObjType::Subq, *r, "subqueue [" + std::to_string(i) + "]");
        attrs_->set(sq, "pk capacity", std::numeric_limits<double>::infinity());
        attrs_->set(sq, "bit capacity", std::numeric_limits<double>::infinity());
    }
    set_module_defaults(*r, ObjType::Queue, m.model);
    return r;
}

Result<Sim::Module*> Sim::module_checked(Objid id) {
    Module* m = module(id);
    if (!m) return fail(Errc::invalid_object, "object " + std::to_string(id) + " is not a module");
    return m;
}

Result<Objid> Sim::connect_stream(Objid src_mod, int src_index, Objid dst_mod, int dst_index, SimTime delay,
                                  IntrptMethod method) {
    auto s = module_checked(src_mod);
    if (!s) return std::unexpected(s.error());
    auto d = module_checked(dst_mod);
    if (!d) return std::unexpected(d.error());
    if ((*s)->node != (*d)->node) return fail(Errc::invalid_argument, "packet streams connect modules of one node");
    if (src_index < 0 || dst_index < 0) return fail(Errc::invalid_argument, "negative stream index");
    if (delay < SimTime{}) return fail(Errc::invalid_argument, "negative stream delay");
    Stream st;
    st.id = topo_.add(ObjType::Strm, (*s)->node, "strm_" + std::to_string(streams_.size()));
    topo_.set_ends(st.id, src_mod, dst_mod);
    st.src_mod = src_mod;
    st.dst_mod = dst_mod;
    st.src_index = src_index;
    st.dst_index = dst_index;
    st.delay = delay;
    st.method = method;
    attrs_->set(st.id, "src stream", static_cast<std::int64_t>(src_index));
    attrs_->set(st.id, "dest stream", static_cast<std::int64_t>(dst_index));
    attrs_->set(st.id, "delay", delay.seconds());
    attrs_->set(st.id, "intrpt method",
                std::string(method == IntrptMethod::Forced ? "forced" : method == IntrptMethod::Quiet ? "quiet" : "scheduled"));
    auto& so = (*s)->out_streams;
    if (so.size() <= static_cast<std::size_t>(src_index)) so.resize(static_cast<std::size_t>(src_index) + 1, kObjidInvalid);
    if (so[static_cast<std::size_t>(src_index)] != kObjidInvalid)
        return fail(Errc::invalid_argument, "output stream index already connected");
    so[static_cast<std::size_t>(src_index)] = st.id;
    auto& di = (*d)->in_streams;
    if (di.size() <= static_cast<std::size_t>(dst_index)) {
        di.resize(static_cast<std::size_t>(dst_index) + 1, kObjidInvalid);
        (*d)->instrm.resize(di.size());
    }
    if (di[static_cast<std::size_t>(dst_index)] != kObjidInvalid)
        return fail(Errc::invalid_argument, "input stream index already connected");
    di[static_cast<std::size_t>(dst_index)] = st.id;
    const Objid id = st.id;
    streams_[id] = std::move(st);
    return id;
}

Result<Objid> Sim::connect_statwire(Objid src_mod, int src_stat, Objid dst_mod, int dst_stat, StatwireTriggers triggers,
                                    SimTime delay) {
    auto s = module_checked(src_mod);
    if (!s) return std::unexpected(s.error());
    auto d = module_checked(dst_mod);
    if (!d) return std::unexpected(d.error());
    if ((*s)->node != (*d)->node) return fail(Errc::invalid_argument, "statistic wires connect modules of one node");
    if (src_stat < 0 || dst_stat < 0) return fail(Errc::invalid_argument, "negative statistic index");
    if (delay < SimTime{}) return fail(Errc::invalid_argument, "negative statwire delay");
    Statwire w;
    w.id = topo_.add(ObjType::Statwire, (*s)->node, "stat_" + std::to_string(statwires_.size()));
    topo_.set_ends(w.id, src_mod, dst_mod);
    w.src_mod = src_mod;
    w.dst_mod = dst_mod;
    w.src_index = src_stat;
    w.dst_index = dst_stat;
    w.delay = delay;
    w.trig = triggers;
    attrs_->set(w.id, "src stat", static_cast<std::int64_t>(src_stat));
    attrs_->set(w.id, "dest stat", static_cast<std::int64_t>(dst_stat));
    attrs_->set(w.id, "delay", delay.seconds());
    attrs_->set(w.id, "intrpt method", std::string("scheduled"));
    attrs_->set(w.id, "rising edge trigger", Toggle{triggers.rising});
    attrs_->set(w.id, "falling edge trigger", Toggle{triggers.falling});
    attrs_->set(w.id, "repeated value trigger", Toggle{triggers.repeated});
    attrs_->set(w.id, "zero crossing trigger", Toggle{triggers.zero_crossing});
    attrs_->set(w.id, "low threshold trigger", Toggle{triggers.low_threshold});
    attrs_->set(w.id, "high threshold trigger", Toggle{triggers.high_threshold});
    attrs_->set(w.id, "low threshold", triggers.low);
    attrs_->set(w.id, "high threshold", triggers.high);
    auto& so = (*s)->out_statwires;
    if (so.size() <= static_cast<std::size_t>(src_stat)) so.resize(static_cast<std::size_t>(src_stat) + 1);
    so[static_cast<std::size_t>(src_stat)].push_back(w.id);
    auto& di = (*d)->in_statwires;
    if (di.size() <= static_cast<std::size_t>(dst_stat)) {
        di.resize(static_cast<std::size_t>(dst_stat) + 1, kObjidInvalid);
        (*d)->instat.resize(di.size(), 0.0);
    }
    if (di[static_cast<std::size_t>(dst_stat)] != kObjidInvalid)
        return fail(Errc::invalid_argument, "input statistic index already connected");
    di[static_cast<std::size_t>(dst_stat)] = w.id;
    const Objid id = w.id;
    statwires_[id] = std::move(w);
    return id;
}

Status Sim::set_attr(Objid obj, std::string_view name, AttrValue v) {
    if (!topo_.valid(obj)) return fail(Errc::invalid_object, "no object " + std::to_string(obj));
    if (!attrs_->set(obj, name, std::move(v))) return fail(Errc::invalid_argument, "attribute rejected");
    return {};
}

void Sim::schedule_failure(Objid node, SimTime at) { pending_.push_back({node, at, true}); }
void Sim::schedule_recovery(Objid node, SimTime at) { pending_.push_back({node, at, false}); }

// ---------------------------------------------------------------- lookup

Sim::Module* Sim::module(Objid id) {
    auto it = module_by_id_.find(id);
    return it == module_by_id_.end() ? nullptr : modules_[it->second].get();
}
const Sim::Module* Sim::module(Objid id) const {
    auto it = module_by_id_.find(id);
    return it == module_by_id_.end() ? nullptr : modules_[it->second].get();
}

Process* Sim::process_or_null(Prohandle h) const {
    const Module* m = module(h.module);
    if (!m || h.id < 0 || static_cast<std::size_t>(h.id) >= m->processes.size()) return nullptr;
    Process* p = m->processes[static_cast<std::size_t>(h.id)].get();
    return (p && !p->destroyed_) ? p : nullptr;
}
Process* Sim::process(Prohandle h) { return process_or_null(h); }
const Process* Sim::process(Prohandle h) const { return process_or_null(h); }

std::size_t Sim::process_count(Objid mod) const {
    const Module* m = module(mod);
    if (!m) return 0;
    std::size_t n = 0;
    for (const auto& p : m->processes)
        if (p && !p->destroyed_) ++n;
    return n;
}

std::optional<std::string> Sim::abort_reason() const {
    std::lock_guard lk(abort_mu_);
    return abort_reason_;
}

void Sim::abort(std::string message) {
    {
        std::lock_guard lk(abort_mu_);
        if (!abort_reason_) abort_reason_ = message;
    }
    ended_.store(true, std::memory_order_release);
    if (Frame* f = current(); f && f->mod) log(f->mod->id, "ABORT: " + message);
}

void Sim::log(Objid mod, std::string text) {
    Module* m = module(mod);
    if (!m) return;
    m->log.push_back(LogEntry{now_for_log(), mod, std::move(text)});
}

// ---------------------------------------------------------------- configuration

kernel::Priority Sim::kprio(const Module& dst, IntrptType type, int code) const {
    int p = dst.priority;
    auto it = dst.priority_overrides.find({static_cast<int>(type), code});
    if (it != dst.priority_overrides.end()) p = it->second;
    const std::int64_t base = dst.super_priority ? -(std::int64_t{1} << 30) : 0;
    const std::int64_t k = base - p;
    return static_cast<kernel::Priority>(std::clamp<std::int64_t>(k, std::numeric_limits<kernel::Priority>::min() / 2,
                                                                  std::numeric_limits<kernel::Priority>::max() / 2));
}

void Sim::configure_modules() {
    auto toggle = [&](Objid o, const char* n, bool dflt) {
        auto v = attrs_->get(o, n);
        if (!v) return dflt;
        return attr_as_toggle(*v).value_or(dflt);
    };
    auto dbl = [&](Objid o, const char* n, double dflt) {
        auto v = attrs_->get(o, n);
        if (!v) return dflt;
        return attr_as_double(*v).value_or(dflt);
    };
    for (auto& mp : modules_) {
        Module& m = *mp;
        m.begsim = toggle(m.id, "begsim intrpt", true);
        m.endsim = toggle(m.id, "endsim intrpt", false);
        m.fail = toggle(m.id, "failure intrpts", false);
        m.recover = toggle(m.id, "recovery intrpts", false);
        m.super_priority = toggle(m.id, "super priority", false);
        if (auto v = attrs_->get(m.id, "priority")) m.priority = static_cast<int>(attr_as_int(*v).value_or(0));
        const double iv = dbl(m.id, "intrpt interval", -1.0);
        m.intrpt_interval = (std::isfinite(iv) && iv > 0) ? SimTime::from_seconds(iv) : SimTime{};
        // subqueues
        const std::size_t nsub = topo_.child_count(m.id, ObjType::Subq);
        m.queues.configure(nsub);
        for (std::size_t i = 0; i < nsub; ++i) {
            Objid sq = topo_.child(m.id, ObjType::Subq, i);
            const double pc = dbl(sq, "pk capacity", std::numeric_limits<double>::infinity());
            const double bc = dbl(sq, "bit capacity", std::numeric_limits<double>::infinity());
            std::optional<std::uint64_t> pko, bco;
            if (std::isfinite(pc) && pc >= 0) pko = static_cast<std::uint64_t>(pc);
            if (std::isfinite(bc) && bc >= 0) bco = static_cast<std::uint64_t>(bc);
            m.queues.at(static_cast<int>(i)) = Subqueue(pko, bco);
        }
        // root process
        if (m.processes.empty()) {
            auto p = models_.create(m.model);
            if (!p) {
                abort("module " + hname(m.id) + ": unknown process model " + m.model);
                continue;
            }
            p->handle_ = Prohandle{m.id, 0};
            p->parent_ = Prohandle{};
            p->rng_ = rng::Rng(cfg_.seed, (static_cast<std::uint64_t>(static_cast<std::uint32_t>(m.node)) << 32) | m.index, 0);
            p->state_ = p->fsm_->initial_state();
            if (auto v = p->fsm_->validate(); !v) abort(v.error().message);
            m.processes.push_back(std::move(p));
        }
    }
    for (auto& [id, st] : streams_) {
        st.delay = SimTime::from_seconds(std::max(0.0, dbl(id, "delay", st.delay.seconds())));
        if (auto v = attrs_->get(id, "intrpt method")) {
            auto s = attr_as_string(*v).value_or("scheduled");
            st.method = s == "forced" ? IntrptMethod::Forced : s == "quiet" ? IntrptMethod::Quiet : IntrptMethod::Scheduled;
        }
    }
    for (auto& [id, w] : statwires_) {
        w.delay = SimTime::from_seconds(std::max(0.0, dbl(id, "delay", w.delay.seconds())));
        w.trig.rising = toggle(id, "rising edge trigger", w.trig.rising);
        w.trig.falling = toggle(id, "falling edge trigger", w.trig.falling);
        w.trig.repeated = toggle(id, "repeated value trigger", w.trig.repeated);
        w.trig.zero_crossing = toggle(id, "zero crossing trigger", w.trig.zero_crossing);
        w.trig.low_threshold = toggle(id, "low threshold trigger", w.trig.low_threshold);
        w.trig.high_threshold = toggle(id, "high threshold trigger", w.trig.high_threshold);
        w.trig.low = dbl(id, "low threshold", w.trig.low);
        w.trig.high = dbl(id, "high threshold", w.trig.high);
    }
}

Status Sim::post_all(IntrptType type, SimTime at, bool (*enabled)(const Module&), Objid source) {
    for (auto& mp : modules_) {
        Module& m = *mp;
        if (!enabled(m)) continue;
        if (source != kObjidInvalid && m.node != source) continue;
        auto payload = std::make_shared<Payload>();
        payload->source = source == kObjidInvalid ? m.id : source;
        kernel::Message msg;
        msg.kind = static_cast<std::uint32_t>(type);
        msg.payload = payload;
        auto r = kernel_.post(m.kid, at, msg, kprio(m, type, 0));
        if (!r) return fail(Errc::kernel, kernel_message(r.error()));
    }
    return {};
}

Status Sim::run(SimTime duration) {
    if (running_.load()) return fail(Errc::invalid_argument, "already running");
    if (duration < kernel_.now()) return fail(Errc::past_time, "duration before current time");
    if (!configured_) {
        configure_modules();
        configured_ = true;
        if (auto st = post_all(IntrptType::Begsim, SimTime{}, [](const Module& m) { return m.begsim; }, kObjidInvalid); !st)
            return st;
        for (auto& mp : modules_) {
            if (mp->intrpt_interval.ps() <= 0) continue;
            auto payload = std::make_shared<Payload>();
            payload->source = mp->id;
            kernel::Message msg;
            msg.kind = static_cast<std::uint32_t>(IntrptType::Regular);
            msg.payload = payload;
            auto r = kernel_.post(mp->kid, mp->intrpt_interval, msg, kprio(*mp, IntrptType::Regular, 0));
            if (!r) return fail(Errc::kernel, kernel_message(r.error()));
        }
    }
    for (const auto& p : pending_) {
        if (p.at < kernel_.now()) return fail(Errc::past_time, "failure/recovery scheduled in the past");
        auto st = post_all(p.fail ? IntrptType::Fail : IntrptType::Recover, p.at,
                           p.fail ? +[](const Module& m) { return m.fail; } : +[](const Module& m) { return m.recover; },
                           p.node);
        if (!st) return st;
    }
    pending_.clear();
    running_.store(true);
    auto r = kernel_.run_until(duration);
    if (!r) {
        running_.store(false);
        return fail(Errc::kernel, kernel_message(r.error()));
    }
    in_endsim_ = true;
    auto st = post_all(IntrptType::Endsim, duration, [](const Module& m) { return m.endsim; }, kObjidInvalid);
    if (st) r = kernel_.run_until(duration);
    in_endsim_ = false;
    running_.store(false);
    if (!st) return st;
    if (!r) return fail(Errc::kernel, kernel_message(r.error()));
    if (auto reason = abort_reason()) return fail(Errc::transition, *reason);
    return {};
}

// ---------------------------------------------------------------- delivery

void Sim::handler(kernel::Context& ctx, Objid module_id, const kernel::Message& msg) {
    if (ended()) return;
    Module& m = *module(module_id);
    auto p = std::static_pointer_cast<const Payload>(msg.payload);
    Interrupt intr;
    if (msg.kind == kKindQuietStrm) {
        const auto idx = static_cast<std::size_t>(msg.b);
        if (idx >= m.instrm.size()) m.instrm.resize(idx + 1);
        if (p) m.instrm[idx].push_back(p->pk);
        return;
    }
    intr.type = static_cast<IntrptType>(static_cast<int>(msg.kind));
    intr.code = static_cast<int>(static_cast<std::int64_t>(msg.a));
    if (p) {
        intr.source = p->source;
        intr.ici = p->ici;
        intr.target_pid = p->target_pid;
    }
    switch (intr.type) {
        case IntrptType::Strm:
        case IntrptType::Access: {
            intr.strm = static_cast<int>(static_cast<std::int64_t>(msg.b));
            if (intr.type == IntrptType::Strm && p && p->pk.valid()) {
                const auto idx = static_cast<std::size_t>(intr.strm);
                if (idx >= m.instrm.size()) m.instrm.resize(idx + 1);
                m.instrm[idx].push_back(p->pk);
            }
            break;
        }
        case IntrptType::Stat: {
            intr.stat = static_cast<int>(static_cast<std::int64_t>(msg.b));
            const auto idx = static_cast<std::size_t>(intr.stat);
            if (idx >= m.instat.size()) m.instat.resize(idx + 1, 0.0);
            if (p) m.instat[idx] = p->stat_value;
            if (!p || !p->stat_trigger) return;
            break;
        }
        case IntrptType::Regular: {
            if (m.intrpt_interval.ps() > 0) {
                kernel::Message next = msg;
                (void)ctx.send(m.kid, m.intrpt_interval, next, kprio(m, IntrptType::Regular, 0));
            }
            break;
        }
        default: break;
    }
    dispatch(ctx, m, std::move(intr), p ? p->cb_state : nullptr, (p && p->cb) ? &p->cb : nullptr);
}

void Sim::dispatch(kernel::Context& ctx, Module& m, Interrupt intr, void* cb_state, const IntrptCallback* cb) {
    const std::pair<int, int> key{static_cast<int>(intr.type), intr.code};
    if (auto it = m.disabled.find(key); it != m.disabled.end()) {
        if (it->second == 2) m.disabled.erase(it);
        return;
    }
    ++m.invocations;
    if (intr.type == IntrptType::Procedure) {
        Frame f;
        f.sim = this;
        f.ctx = &ctx;
        f.mod = &m;
        f.proc = nullptr;
        f.intr = intr;
        f.cb_state = cb_state;
        FramePush push(&f);
        if (cb) (*cb)(cb_state, intr.code);
        reap(m);
        return;
    }
    std::int32_t pid = intr.target_pid;
    if (pid < 0) {
        pid = 0;
        if (intr.type == IntrptType::Strm || intr.type == IntrptType::Access) {
            auto it = m.port_routes.find({kPortTypeStrm, intr.strm});
            if (it != m.port_routes.end()) pid = it->second;
        } else if (intr.type == IntrptType::Stat) {
            auto it = m.port_routes.find({kPortTypeStat, intr.stat});
            if (it != m.port_routes.end()) pid = it->second;
        }
        if (pid == 0) {
            auto it = m.type_routes.find(static_cast<int>(intr.type));
            if (it != m.type_routes.end()) pid = it->second;
        }
    }
    if (static_cast<std::size_t>(pid) >= m.processes.size()) return;
    Process* p = m.processes[static_cast<std::size_t>(pid)].get();
    if (!p || p->destroyed_) return;
    Frame f;
    f.sim = this;
    f.ctx = &ctx;
    f.mod = &m;
    f.proc = p;
    f.intr = std::move(intr);
    f.mode = InvMode::Indirect;
    p->invoker_ = Prohandle{};
    p->inv_mode_ = InvMode::Indirect;
    {
        FramePush push(&f);
        run_process(f);
    }
    reap(m);
}

void Sim::reap(Module& m) {
    for (auto& up : m.processes) {
        if (!up || !up->destroyed_) continue;
        bool running = false;
        for (Frame* fr : tls_frames)
            if (fr->proc == up.get()) running = true;
        if (!running) up.reset();
    }
}

// The FSM engine (sim/docs/process.md section 2).
void Sim::run_process(Frame& f) {
    Process& p = *f.proc;
    const FsmTable& fsm = p.fsm();
    std::size_t budget = kLivelockBudget;

    auto exec = [&](const ExecFn& fn) {
        if (fn) fn(p);
        return !ended() && !p.destroyed_;
    };
    // Picks the transition out of the current state; returns false (after aborting) on error.
    auto transit = [&]() -> bool {
        const auto& out = fsm.outgoing(p.state_);
        std::size_t n_true = 0, chosen = 0, dflt = static_cast<std::size_t>(-1);
        for (std::size_t ti : out) {
            const TransitionDef& t = fsm.transitions()[ti];
            if (t.is_default) {
                dflt = ti;
                continue;
            }
            bool c = t.cond ? t.cond(p) : true;  // empty condition == always true
            if (ended() || p.destroyed_) return false;
            if (c) {
                ++n_true;
                chosen = ti;
            }
        }
        if (n_true == 0 && dflt != static_cast<std::size_t>(-1)) {
            n_true = 1;
            chosen = dflt;
        }
        if (n_true != 1) {
            abort(fsm.model_name() + ": state (" + std::string(fsm.states()[p.state_].name) + "): " +
                  (n_true == 0 ? "no transition condition evaluated true" : "ambiguous transitions (" + std::to_string(n_true) + " true)"));
            return false;
        }
        const TransitionDef& t = fsm.transitions()[chosen];
        if (!exec(t.exec)) return false;
        p.state_ = t.to;
        return true;
    };

    if (!p.started_) {
        p.started_ = true;
        p.state_ = fsm.initial_state();
    } else {
        // resume in the exit executives of the unforced state we blocked in
        p.blocked_ = false;
        if (!exec(fsm.states()[p.state_].exit)) return;
        if (!transit()) return;
    }
    for (;;) {
        if (budget-- == 0) {
            abort(fsm.model_name() + ": livelock (too many state entries in one invocation)");
            return;
        }
        const StateDef& s = fsm.states()[p.state_];
        if (!exec(s.enter)) return;
        if (!s.forced) {
            p.blocked_ = true;
            return;
        }
        if (!exec(s.exit)) return;
        if (!transit()) return;
    }
}

// ---------------------------------------------------------------- KP support

Result<Evhandle> Sim::schedule(Frame& f, Objid dst_module, SimTime at, Interrupt intr, packet::Packet pk, IntrptCallback cb,
                               void* cb_state) {
    Module* d = module(dst_module);
    if (!d) return fail(Errc::invalid_object, "destination " + std::to_string(dst_module) + " is not a module");
    const SimTime now = f.ctx->now();
    if (at < now) {
        abort("event scheduled in the past (" + std::string(to_string(intr.type)) + " at " + to_string(at) + " < " + to_string(now) + ")");
        return fail(Errc::past_time, "event scheduled in the past");
    }
    auto payload = std::make_shared<Payload>();
    payload->pk = std::move(pk);
    payload->ici = intr.ici ? intr.ici : f.mod->installed_ici;
    payload->cb = std::move(cb);
    payload->cb_state = cb_state;
    payload->target_pid = intr.target_pid;
    payload->source = f.mod->id;
    kernel::Message msg;
    msg.kind = static_cast<std::uint32_t>(intr.type);
    msg.a = static_cast<std::uint64_t>(static_cast<std::int64_t>(intr.code));
    msg.b = static_cast<std::uint64_t>(static_cast<std::int64_t>(intr.type == IntrptType::Stat ? intr.stat : intr.strm));
    msg.payload = payload;
    auto r = f.ctx->send(d->kid, at - now, msg, kprio(*d, intr.type, intr.code));
    if (!r) return fail(r.error() == kernel::Error::NoLink || r.error() == kernel::Error::ZeroLookahead ||
                                r.error() == kernel::Error::LookaheadViolation
                            ? Errc::partition
                            : Errc::kernel,
                        kernel_message(r.error()));
    Evhandle ev;
    ev.h = *r;
    ev.time = at;
    ev.type = intr.type;
    ev.code = intr.code;
    ev.dst = dst_module;
    ev.src = f.mod->id;
    ev.cancellable = r->valid();
    if (f.proc && r->valid()) f.proc->events_.push_back(*r);
    return ev;
}

Status Sim::force(Frame& f, Objid dst_module, Interrupt intr, packet::Packet pk) {
    Module* d = module(dst_module);
    if (!d) return fail(Errc::invalid_object, "destination " + std::to_string(dst_module) + " is not a module");
    if (kernel_.partition_of(d->kid) != f.ctx->partition())
        return fail(Errc::partition, "forced interrupts require the destination in the same partition");
    if (!intr.ici) intr.ici = f.mod->installed_ici;
    intr.source = f.mod->id;
    if (intr.type == IntrptType::Strm && pk.valid()) {
        const auto idx = static_cast<std::size_t>(intr.strm);
        if (idx >= d->instrm.size()) d->instrm.resize(idx + 1);
        d->instrm[idx].push_back(std::move(pk));
    }
    dispatch(*f.ctx, *d, std::move(intr), nullptr, nullptr);
    return {};
}

Status Sim::quiet_deliver(Frame& f, Objid dst_module, int instrm, packet::Packet pk) {
    Module* d = module(dst_module);
    if (!d) return fail(Errc::invalid_object, "destination " + std::to_string(dst_module) + " is not a module");
    if (instrm < 0) return fail(Errc::invalid_argument, "negative stream index");
    if (kernel_.partition_of(d->kid) == f.ctx->partition()) {
        const auto idx = static_cast<std::size_t>(instrm);
        if (idx >= d->instrm.size()) d->instrm.resize(idx + 1);
        d->instrm[idx].push_back(std::move(pk));
        return {};
    }
    auto payload = std::make_shared<Payload>();
    payload->pk = std::move(pk);
    payload->source = f.mod->id;
    kernel::Message msg;
    msg.kind = kKindQuietStrm;
    msg.b = static_cast<std::uint64_t>(instrm);
    msg.payload = payload;
    auto r = f.ctx->send(d->kid, SimTime{}, msg, kprio(*d, IntrptType::Strm, 0));
    if (!r) return fail(Errc::partition, kernel_message(r.error()));
    return {};
}

Status Sim::schedule_stat(Frame& f, Objid src_module, int outstat, double value) {
    Module* s = module(src_module);
    if (!s) return fail(Errc::invalid_object, "not a module");
    if (outstat < 0) return fail(Errc::invalid_argument, "negative statistic index");
    if (static_cast<std::size_t>(outstat) >= s->out_statwires.size()) return {};  // unconnected: nothing to do
    for (Objid wid : s->out_statwires[static_cast<std::size_t>(outstat)]) {
        Statwire& w = statwires_[wid];
        const double prev = w.last;
        bool trig = false;
        if (w.trig.rising && value > prev) trig = true;
        if (w.trig.falling && value < prev) trig = true;
        if (w.trig.repeated && value == prev) trig = true;
        if (w.trig.zero_crossing && ((prev < 0 && value >= 0) || (prev > 0 && value <= 0) || (prev == 0 && value != 0 && w.seen)))
            trig = true;
        if (w.trig.low_threshold && prev >= w.trig.low && value < w.trig.low) trig = true;
        if (w.trig.high_threshold && prev <= w.trig.high && value > w.trig.high) trig = true;
        w.last = value;
        w.seen = true;
        Module* d = module(w.dst_mod);
        auto payload = std::make_shared<Payload>();
        payload->stat_value = value;
        payload->stat_trigger = trig;
        payload->source = src_module;
        payload->ici = f.mod->installed_ici;
        kernel::Message msg;
        msg.kind = static_cast<std::uint32_t>(IntrptType::Stat);
        msg.b = static_cast<std::uint64_t>(w.dst_index);
        msg.payload = payload;
        auto r = f.ctx->send(d->kid, w.delay, msg, kprio(*d, IntrptType::Stat, 0));
        if (!r) return fail(Errc::kernel, kernel_message(r.error()));
    }
    return {};
}

Result<Prohandle> Sim::create_process(Frame& f, std::string_view model, void* parmem) {
    auto p = models_.create(model);
    if (!p) return fail(Errc::invalid_argument, "unknown process model " + std::string(model));
    if (auto v = p->fsm_->validate(); !v) return std::unexpected(v.error());
    Module& m = *f.mod;
    const auto pid = static_cast<std::int32_t>(m.processes.size());
    p->handle_ = Prohandle{m.id, pid};
    p->parent_ = f.proc ? f.proc->self() : Prohandle{m.id, 0};
    p->parmem_ = parmem;
    p->rng_ = rng::Rng(cfg_.seed, (static_cast<std::uint64_t>(static_cast<std::uint32_t>(m.node)) << 32) | m.index,
                       static_cast<std::uint64_t>(pid));
    p->state_ = p->fsm_->initial_state();
    m.processes.push_back(std::move(p));
    return Prohandle{m.id, pid};
}

Status Sim::invoke_process(Frame& f, Prohandle h, void* argmem) {
    Process* p = process_or_null(h);
    if (!p) return fail(Errc::invalid_process, "invalid process handle");
    Module* m = module(h.module);
    if (kernel_.partition_of(m->kid) != f.ctx->partition())
        return fail(Errc::partition, "op_pro_invoke across partitions is not allowed");
    Frame nf;
    nf.sim = this;
    nf.ctx = f.ctx;
    nf.mod = m;
    nf.proc = p;
    nf.intr = f.intr;
    nf.mode = InvMode::Direct;
    nf.invoker = f.proc ? f.proc->self() : Prohandle{};
    nf.argmem = argmem;
    p->invoker_ = nf.invoker;
    p->inv_mode_ = InvMode::Direct;
    {
        FramePush push(&nf);
        run_process(nf);
    }
    reap(*m);
    if (ended()) return fail(Errc::transition, abort_reason().value_or("simulation ended"));
    return {};
}

Status Sim::destroy_process(Frame& f, Prohandle h, int options) {
    Process* p = process_or_null(h);
    if (!p) return fail(Errc::invalid_process, "invalid process handle");
    if (h.id == 0) return fail(Errc::invalid_argument, "the root process cannot be destroyed");
    Module* m = module(h.module);
    if (kernel_.partition_of(m->kid) != f.ctx->partition())
        return fail(Errc::partition, "op_pro_destroy across partitions is not allowed");
    if (!(options & kProDestroyKeepEvents))
        for (const auto& eh : p->events_) (void)f.ctx->cancel(eh);
    p->events_.clear();
    {
        std::lock_guard lk(registry_mu_);
        registry_.erase(h);
    }
    p->destroyed_ = true;
    reap(*m);
    return {};
}

void Sim::set_packet_priority(packet::PacketId id, double prio) {
    std::lock_guard lk(prio_mu_);
    pk_prio_[id] = prio;
}
double Sim::packet_priority(packet::PacketId id) const {
    std::lock_guard lk(prio_mu_);
    auto it = pk_prio_.find(id);
    return it == pk_prio_.end() ? kPrioNotSet : it->second;
}
void Sim::forget_packet(packet::PacketId id) {
    std::lock_guard lk(prio_mu_);
    pk_prio_.erase(id);
}

// ---------------------------------------------------------------- results

RunResults Sim::results() const {
    RunResults out;
    struct GlobalSample {
        SimTime t;
        std::uint32_t mod;
        double v;
    };
    std::map<std::string, std::vector<GlobalSample>> globals;
    for (const auto& mp : modules_) {
        const Module& m = *mp;
        std::string owner;
        for (const auto& n : nodes_)
            if (n.id == m.node) owner = n.name;
        owner += "." + m.name;
        for (const auto& sv : m.stats) {
            if (sv.scope == StatScope::Local) {
                RunResults::Vector v;
                v.owner = owner;
                v.name = sv.name;
                v.samples = sv.samples;
                out.vectors.push_back(std::move(v));
            } else {
                auto& g = globals[sv.name];
                for (const auto& s : sv.samples) g.push_back({s.time, m.index, s.value});
            }
        }
        for (const auto& sc : m.scalars) out.scalars.emplace_back(sc.name, sc.value);
        out.log.insert(out.log.end(), m.log.begin(), m.log.end());
    }
    std::stable_sort(out.vectors.begin(), out.vectors.end(), [](const auto& a, const auto& b) {
        return a.owner != b.owner ? a.owner < b.owner : a.name < b.name;
    });
    for (auto& [name, g] : globals) {
        std::stable_sort(g.begin(), g.end(), [](const GlobalSample& a, const GlobalSample& b) { return a.t < b.t; });
        RunResults::Vector v;
        v.owner = "";
        v.name = name;
        for (const auto& s : g) v.samples.push_back({s.t, s.v});
        out.vectors.push_back(std::move(v));
    }
    std::stable_sort(out.scalars.begin(), out.scalars.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::stable_sort(out.log.begin(), out.log.end(), [this](const LogEntry& a, const LogEntry& b) {
        if (a.time != b.time) return a.time < b.time;
        return module_by_id_.at(a.module) < module_by_id_.at(b.module);
    });
    return out;
}

}  // namespace netlab::process
