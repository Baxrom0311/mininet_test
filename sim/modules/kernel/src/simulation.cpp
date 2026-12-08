#include "netlab/kernel/simulation.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdlib>
#include <functional>
#include <optional>
#include <utility>

#include "worker_pool.hpp"

namespace netlab::kernel {

namespace {
SimTime sat_add(SimTime a, SimTime b) {
    if (b.ps() > SimTime::max().ps() - a.ps()) return SimTime::max();
    return a + b;
}
constexpr ModuleId kNoModule = 0xFFFFFFFFu;
}  // namespace

struct Link {
    ModuleId to;
    SimTime lookahead;
};

struct ModuleRec {
    Handler handler;
    PartitionId part = 0;
    std::vector<Link> links;  // outgoing, sorted by `to` (binary search in Context::send)
    std::uint64_t seq = 0;    // per-source sequence counter; only touched by the owning partition
};

// One entry of a partition's outbox: a cross-partition event, or a tombstone that cancels one.
struct Outgoing {
    EventKey key;
    ModuleId to = kNoModule;  // kNoModule => tombstone for `key`
    Message msg;
};

// Sender-side record of a cancellable cross-partition event.
struct RemoteRec {
    EventKey key;
    SimTime deadline;  // latest sender time at which a cancel is still accepted (= time - L)
    PartitionId dest = 0;
    std::uint32_t gen = 1;
    bool live = false;
};

struct CrossLink {
    PartitionId other;
    SimTime lookahead;  // minimum over all module links between the two partitions
};

struct Simulation::Impl {
    Config cfg;
    std::vector<ModuleRec> modules;
    std::vector<std::unique_ptr<Partition>> parts;
    std::unique_ptr<WorkerPool> pool;
    std::uint64_t ext_seq = 0;
    std::atomic<bool> running{false};
    std::unique_ptr<EventTrace> trace;
    std::uint32_t cur = 0;  // outbox buffer written by the current window; 1-cur is merged
    // Partition graph, rebuilt lazily from module links.
    bool graph_dirty = true;
    std::vector<std::vector<CrossLink>> out_adj, in_adj;
    // scratch for the window computation
    std::vector<SimTime> earliest, activity, bound_of;
    std::vector<bool> settled;

    SimTime min_cross() const;
    void rebuild_graph();
    void merge_all();
};

struct Partition {
    Simulation::Impl& impl;
    PartitionId id;
    Scheduler sched;
    // outbox[buf][dest]: written during window w into buf == w%2, merged by dest in window w+1.
    std::array<std::vector<std::vector<Outgoing>>, 2> outbox;
    std::array<std::vector<SimTime>, 2> outbox_min;  // earliest event time per outbox (tombstones excluded)
    // remote-cancel bookkeeping
    std::vector<RemoteRec> rrec;
    std::vector<std::uint32_t> rfree;
    struct RHeap {
        SimTime deadline;
        std::uint32_t slot, gen;
    };
    std::vector<RHeap> rheap;  // min-heap by deadline
    static bool rlater(const RHeap& a, const RHeap& b) { return a.deadline > b.deadline; }

    Partition(Simulation::Impl& i, PartitionId pid, std::size_t nparts) : impl(i), id(pid) {
        for (auto& b : outbox) b.resize(nparts);
        for (auto& m : outbox_min) m.assign(nparts, SimTime::max());
    }

    void deliver(ModuleId to, const Message& msg) {
        Context ctx(*this, to);
        impl.modules[to].handler(ctx, msg);
    }

    static void exec_hook(void* ctx, const EventKey& key, std::uint32_t tag) {
        auto* p = static_cast<Partition*>(ctx);
        if (p->impl.trace) p->impl.trace->record(p->id, TraceRecord{key, tag, TraceKind::Execute});
    }
    void trace_record(TraceKind k, const EventKey& key, ModuleId dest) {
        if (impl.trace && impl.trace->wants(k)) impl.trace->record(id, TraceRecord{key, dest, k});
    }

    void push_out(PartitionId dp, Outgoing o) {
        auto& box = outbox[impl.cur][dp];
        if (o.to != kNoModule && o.key.time < outbox_min[impl.cur][dp]) outbox_min[impl.cur][dp] = o.key.time;
        box.push_back(std::move(o));
    }

    // Merge everything other partitions wrote for us into buffer `buf`. Events first, then
    // tombstones, so that after a merge every tombstone's event is present in the heap.
    void merge_from(std::uint32_t buf) {
        const std::size_t P = impl.parts.size();
        for (std::size_t s = 0; s < P; ++s) {
            Partition& src = *impl.parts[s];
            auto& box = src.outbox[buf][id];
            if (box.empty()) continue;
            for (auto& o : box) {
                if (o.to == kNoModule) continue;
                auto r = sched.insert(o.key, [pp = this, to = o.to, m = std::move(o.msg)] { pp->deliver(to, m); }, o.to);
                if (!r) std::abort();  // lookahead invariant broken: kernel bug
            }
            for (auto& o : box)
                if (o.to == kNoModule) sched.cancel_key(o.key);
            box.clear();
            src.outbox_min[buf][id] = SimTime::max();
        }
    }

    // ---- remote (cross-partition) cancellable events ------------------------------------
    void sweep_remote(SimTime now) {
        // Records whose cancel deadline has passed can never be touched again: recycle them.
        while (!rheap.empty() && rheap.front().deadline < now) {
            const RHeap top = rheap.front();
            std::pop_heap(rheap.begin(), rheap.end(), rlater);
            rheap.pop_back();
            RemoteRec& r = rrec[top.slot];
            if (r.gen == top.gen && r.live) release_remote(top.slot);
        }
    }
    void release_remote(std::uint32_t slot) {
        RemoteRec& r = rrec[slot];
        r.live = false;
        if (++r.gen == 0) r.gen = 1;
        rfree.push_back(slot);
    }
    EventHandle add_remote(const EventKey& key, SimTime lookahead, PartitionId dest) {
        sweep_remote(sched.now());
        std::uint32_t s;
        if (!rfree.empty()) {
            s = rfree.back();
            rfree.pop_back();
        } else {
            s = static_cast<std::uint32_t>(rrec.size());
            rrec.emplace_back();
        }
        RemoteRec& r = rrec[s];
        r.key = key;
        r.deadline = key.time - lookahead;  // key.time >= now + lookahead, so deadline >= now
        r.dest = dest;
        r.live = true;
        rheap.push_back(RHeap{r.deadline, s, r.gen});
        std::push_heap(rheap.begin(), rheap.end(), rlater);
        return EventHandle{s, r.gen, id | kRemoteHandleFlag};
    }
    const RemoteRec* remote_pending(EventHandle h, SimTime now) const {
        if (!h.valid() || !h.remote() || h.owner_partition() != id || h.slot >= rrec.size()) return nullptr;
        const RemoteRec& r = rrec[h.slot];
        if (r.gen != h.gen || !r.live || now > r.deadline) return nullptr;
        return &r;
    }
    bool cancel_remote(EventHandle h, SimTime now) {
        const RemoteRec* r = remote_pending(h, now);
        if (!r) return false;
        push_out(r->dest, Outgoing{r->key, kNoModule, {}});
        trace_record(TraceKind::Cancel, r->key, kNoModule);
        release_remote(h.slot);  // the heap entry becomes stale (gen mismatch)
        return true;
    }
    bool cancel_any(EventHandle h, SimTime now) {
        if (h.remote()) return cancel_remote(h, now);
        if (impl.trace && impl.trace->wants(TraceKind::Cancel)) {
            auto k = sched.key(h);
            if (k && sched.cancel(h)) {
                trace_record(TraceKind::Cancel, *k, kNoModule);
                return true;
            }
            return false;
        }
        return sched.cancel(h);
    }
    bool pending_any(EventHandle h, SimTime now) const {
        if (h.remote()) return remote_pending(h, now) != nullptr;
        return sched.pending(h);
    }
};

SimTime Simulation::Impl::min_cross() const {
    SimTime m = SimTime::max();
    for (const auto& mod : modules)
        for (const auto& l : mod.links)
            if (modules[l.to].part != mod.part && l.lookahead < m) m = l.lookahead;
    return m;
}

void Simulation::Impl::rebuild_graph() {
    const std::size_t P = parts.size();
    out_adj.assign(P, {});
    in_adj.assign(P, {});
    for (const auto& mod : modules)
        for (const auto& l : mod.links) {
            const PartitionId a = mod.part, b = modules[l.to].part;
            if (a == b) continue;
            auto& v = out_adj[a];
            auto it = std::find_if(v.begin(), v.end(), [b](const CrossLink& c) { return c.other == b; });
            if (it == v.end()) v.push_back(CrossLink{b, l.lookahead});
            else if (l.lookahead < it->lookahead) it->lookahead = l.lookahead;
        }
    for (PartitionId a = 0; a < P; ++a) {
        std::sort(out_adj[a].begin(), out_adj[a].end(), [](const CrossLink& x, const CrossLink& y) { return x.other < y.other; });
        for (const auto& c : out_adj[a]) in_adj[c.other].push_back(CrossLink{a, c.lookahead});
    }
    graph_dirty = false;
}

void Simulation::Impl::merge_all() {
    for (std::uint32_t buf = 0; buf < 2; ++buf)
        for (auto& p : parts) p->merge_from(buf);
}

// ---- Context --------------------------------------------------------------------------

PartitionId Context::partition() const { return part_->id; }
SimTime Context::now() const { return part_->sched.now(); }
bool Context::cancel(EventHandle h) { return part_->cancel_any(h, part_->sched.now()); }
bool Context::pending(EventHandle h) const { return part_->pending_any(h, part_->sched.now()); }

std::expected<EventHandle, Error> Context::schedule_self(SimTime delay, Message msg, Priority prio) {
    return send(self_, delay, std::move(msg), prio);
}

namespace {
// Shared body of Context::send / send_cancellable.
std::expected<EventHandle, Error> do_send(Partition& p, ModuleId self, ModuleId to, SimTime delay, Message msg,
                                          Priority prio, bool cancellable) {
    auto& impl = p.impl;
    if (delay < SimTime{}) return std::unexpected(Error::NegativeDelay);
    if (to >= impl.modules.size()) return std::unexpected(Error::InvalidModule);
    msg.from = self;
    const SimTime at = sat_add(p.sched.now(), delay);
    const PartitionId dp = impl.modules[to].part;
    if (dp == p.id) {
        const EventKey key{at, prio, self, impl.modules[self].seq++};
        p.trace_record(TraceKind::Schedule, key, to);
        return p.sched.insert(key, [pp = &p, to, m = std::move(msg)] { pp->deliver(to, m); }, to);
    }
    const auto& links = impl.modules[self].links;
    auto it = std::lower_bound(links.begin(), links.end(), to, [](const Link& l, ModuleId t) { return l.to < t; });
    if (it == links.end() || it->to != to) return std::unexpected(Error::NoLink);
    if (delay < it->lookahead) return std::unexpected(Error::LookaheadViolation);
    const EventKey key{at, prio, self, impl.modules[self].seq++};
    p.trace_record(TraceKind::Schedule, key, to);
    p.push_out(dp, Outgoing{key, to, std::move(msg)});
    if (!cancellable) return EventHandle{};
    return p.add_remote(key, it->lookahead, dp);
}
}  // namespace

std::expected<EventHandle, Error> Context::send(ModuleId to, SimTime delay, Message msg, Priority prio) {
    return do_send(*part_, self_, to, delay, std::move(msg), prio, false);
}

std::expected<EventHandle, Error> Context::send_cancellable(ModuleId to, SimTime delay, Message msg, Priority prio) {
    return do_send(*part_, self_, to, delay, std::move(msg), prio, true);
}

// ---- Simulation -----------------------------------------------------------------------

Simulation::Simulation(Config cfg) : impl_(std::make_unique<Impl>()) {
    if (cfg.partitions == 0) cfg.partitions = 1;
    if (cfg.threads == 0) cfg.threads = 1;
    impl_->cfg = cfg;
    for (PartitionId i = 0; i < cfg.partitions; ++i) {
        impl_->parts.push_back(std::make_unique<Partition>(*impl_, i, cfg.partitions));
        impl_->parts.back()->sched.set_owner(i);
    }
    impl_->pool = std::make_unique<WorkerPool>(std::min(cfg.threads, cfg.partitions));
}

Simulation::~Simulation() = default;

std::uint32_t Simulation::partitions() const { return impl_->cfg.partitions; }
std::uint32_t Simulation::threads() const { return impl_->cfg.threads; }
std::size_t Simulation::module_count() const { return impl_->modules.size(); }
PartitionId Simulation::partition_of(ModuleId m) const { return impl_->modules.at(m).part; }
SimTime Simulation::min_cross_lookahead() const { return impl_->min_cross(); }

std::uint64_t Simulation::events_executed() const {
    std::uint64_t n = 0;
    for (const auto& p : impl_->parts) n += p->sched.executed();
    return n;
}

std::size_t Simulation::pending_events() const {
    std::size_t n = 0;
    // Between runs every outbox has been merged except tombstones pushed by Simulation::cancel,
    // whose targets still sit in a queue: subtract them.
    for (const auto& p : impl_->parts) {
        n += p->sched.size() - p->sched.tombstones();
        for (const auto& buf : p->outbox)
            for (const auto& box : buf)
                for (const auto& o : box) n -= (o.to == kNoModule) ? 1 : 0;
    }
    return n;
}

std::expected<ModuleId, Error> Simulation::add_module(PartitionId partition, Handler handler) {
    if (impl_->running) return std::unexpected(Error::Running);
    if (partition >= impl_->cfg.partitions) return std::unexpected(Error::InvalidPartition);
    impl_->modules.push_back(ModuleRec{std::move(handler), partition, {}, 0});
    return static_cast<ModuleId>(impl_->modules.size() - 1);
}

std::expected<void, Error> Simulation::reassign(ModuleId m, PartitionId partition) {
    if (impl_->running) return std::unexpected(Error::Running);
    if (m >= impl_->modules.size()) return std::unexpected(Error::InvalidModule);
    if (partition >= impl_->cfg.partitions) return std::unexpected(Error::InvalidPartition);
    impl_->merge_all();
    for (const auto& p : impl_->parts) {
        p->sweep_remote(now_);
        if (p->sched.size() != 0) return std::unexpected(Error::Running);
    }
    auto& mods = impl_->modules;
    const PartitionId old = mods[m].part;
    mods[m].part = partition;
    for (const auto& mod : mods)
        for (const auto& l : mod.links)
            if (mods[l.to].part != mod.part && l.lookahead <= SimTime{}) {
                mods[m].part = old;  // roll back: a zero-lookahead link would cross partitions
                return std::unexpected(Error::ZeroLookahead);
            }
    impl_->graph_dirty = true;
    return {};
}

std::expected<void, Error> Simulation::connect(ModuleId from, ModuleId to, SimTime lookahead) {
    if (impl_->running) return std::unexpected(Error::Running);
    auto& mods = impl_->modules;
    if (from >= mods.size() || to >= mods.size()) return std::unexpected(Error::InvalidModule);
    if (lookahead < SimTime{}) return std::unexpected(Error::NegativeLookahead);
    if (mods[from].part != mods[to].part && lookahead == SimTime{}) return std::unexpected(Error::ZeroLookahead);
    auto& links = mods[from].links;
    auto it = std::lower_bound(links.begin(), links.end(), to, [](const Link& l, ModuleId t) { return l.to < t; });
    if (it != links.end() && it->to == to) it->lookahead = lookahead;
    else links.insert(it, Link{to, lookahead});
    impl_->graph_dirty = true;
    return {};
}

std::expected<EventHandle, Error> Simulation::post(ModuleId to, SimTime at, Message msg, Priority prio) {
    if (impl_->running) return std::unexpected(Error::Running);
    if (to >= impl_->modules.size()) return std::unexpected(Error::InvalidModule);
    if (at < now_) return std::unexpected(Error::PastTime);
    msg.from = kExternalSource;
    Partition* p = impl_->parts[impl_->modules[to].part].get();
    const EventKey key{at, prio, kExternalSource, impl_->ext_seq++};
    p->trace_record(TraceKind::Schedule, key, to);
    return p->sched.insert(key, [p, to, m = std::move(msg)] { p->deliver(to, m); }, to);
}

bool Simulation::cancel(EventHandle h) {
    if (impl_->running || h.owner_partition() >= impl_->parts.size()) return false;
    return impl_->parts[h.owner_partition()]->cancel_any(h, now_);
}

bool Simulation::pending(EventHandle h) const {
    if (impl_->running || h.owner_partition() >= impl_->parts.size()) return false;
    return impl_->parts[h.owner_partition()]->pending_any(h, now_);
}

std::expected<void, Error> Simulation::enable_trace(TraceOptions opts) {
    if (impl_->running) return std::unexpected(Error::Running);
    impl_->trace = std::make_unique<EventTrace>(opts, impl_->cfg.partitions);
    for (auto& p : impl_->parts) p->sched.set_exec_hook(&Partition::exec_hook, p.get());
    return {};
}

void Simulation::disable_trace() {
    if (impl_->running) return;
    for (auto& p : impl_->parts) p->sched.set_exec_hook(nullptr, nullptr);
    impl_->trace.reset();
}

const EventTrace* Simulation::trace() const { return impl_->trace.get(); }

// Core window loop: runs every event with time < bound. Caller holds `running`.
std::expected<void, Error> Simulation::run_windows(SimTime bound) {
    Impl& I = *impl_;
    const std::size_t P = I.parts.size();
    if (I.graph_dirty) I.rebuild_graph();
    I.merge_all();  // tombstones from Simulation::cancel between runs, etc.
    I.earliest.assign(P, SimTime::max());
    I.activity.assign(P, SimTime::max());
    I.bound_of.assign(P, SimTime::max());
    I.settled.assign(P, false);

    for (;;) {
        // 1. earliest pending per partition (queue + inbox awaiting merge in buffer 1-cur).
        const std::uint32_t prev = 1 - I.cur;
        bool any = false;
        for (std::size_t p = 0; p < P; ++p) {
            auto nt = I.parts[p]->sched.next_time();
            SimTime e = nt ? *nt : SimTime::max();
            for (std::size_t q = 0; q < P; ++q) e = std::min(e, I.parts[q]->outbox_min[prev][p]);
            I.earliest[p] = e;
            if (e < bound) any = true;
        }
        if (!any) break;
        // 2. earliest possible activity A_q: multi-source shortest path over cross links.
        for (std::size_t p = 0; p < P; ++p) {
            I.activity[p] = I.earliest[p];
            I.settled[p] = false;
        }
        for (;;) {  // P is small: simple selection Dijkstra, O(P^2 + edges)
            std::size_t u = P;
            for (std::size_t p = 0; p < P; ++p)
                if (!I.settled[p] && (u == P || I.activity[p] < I.activity[u])) u = p;
            if (u == P || I.activity[u] == SimTime::max()) break;
            I.settled[u] = true;
            for (const auto& c : I.out_adj[u]) {
                const SimTime via = sat_add(I.activity[u], c.lookahead);
                if (via < I.activity[c.other]) I.activity[c.other] = via;
            }
        }
        // 3. per-partition safe bound B_p.
        for (std::size_t p = 0; p < P; ++p) {
            SimTime b = bound;
            for (const auto& c : I.in_adj[p]) b = std::min(b, sat_add(I.activity[c.other], c.lookahead));
            I.bound_of[p] = b;
        }
        // 4. one parallel phase: merge inbox (previous window), run to B_p; one barrier.
        I.pool->run(P, [&](std::size_t i) {
            Partition& part = *I.parts[i];
            part.merge_from(prev);
            part.sched.run_before(I.bound_of[i]);
        });
        ++windows_;
        I.cur = prev;
    }
    I.merge_all();  // leave no event or tombstone in flight between runs
    return {};
}

std::expected<void, Error> Simulation::run_until(SimTime t) {
    Impl& I = *impl_;
    if (I.running) return std::unexpected(Error::Running);
    if (t < now_) return std::unexpected(Error::PastTime);
    I.running = true;
    const SimTime bound = (t == SimTime::max()) ? t : t + SimTime::from_ps(1);  // exclusive
    auto r = run_windows(bound);
    for (auto& p : I.parts) p->sched.advance_to(t);
    now_ = t;
    I.running = false;
    return r;
}

std::expected<SimTime, Error> Simulation::run_to_completion() {
    Impl& I = *impl_;
    if (I.running) return std::unexpected(Error::Running);
    I.running = true;
    auto r = run_windows(SimTime::max());
    SimTime last = now_;
    for (auto& p : I.parts) last = std::max(last, p->sched.now());  // time of the last executed event
    for (auto& p : I.parts) p->sched.advance_to(last);
    now_ = last;
    I.running = false;
    if (!r) return std::unexpected(r.error());
    return last;
}

}  // namespace netlab::kernel
