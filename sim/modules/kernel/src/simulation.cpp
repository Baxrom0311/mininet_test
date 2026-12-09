#include "netlab/kernel/simulation.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <functional>
#include <optional>
#include <utility>

#include "trace_file.hpp"
#include "worker_pool.hpp"

namespace netlab::kernel {

namespace {
constexpr std::int64_t kInf = INT64_MAX;  // "no event" / unreachable (== SimTime::max().ps())
// Partition counts up to this use exact all-pairs lookahead distances (Floyd-Warshall, P^3 once per
// link change); above it the global minimum lookahead is used for every pair (always a valid bound).
constexpr std::uint32_t kExactDistanceLimit = 512;

SimTime sat_add(SimTime a, SimTime b) {
    if (b.ps() > SimTime::max().ps() - a.ps()) return SimTime::max();
    return a + b;
}
std::int64_t sat_add_ps(std::int64_t a, std::int64_t b) {
    if (a == kInf || b == kInf || b > kInf - a) return kInf;
    return a + b;
}
std::uint64_t mix64(std::uint64_t h, std::uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        h ^= (v >> (8 * i)) & 0xFF;
        h *= 0x100000001B3ull;
    }
    return h;
}
}  // namespace

struct Link {
    ModuleId to;
    SimTime lookahead;
    // Index of the destination *partition* in the sending partition's outbox arrays, -1 for a
    // link that stays inside one partition. Recomputed with the topology (see rebuild_topology).
    std::int32_t out_slot = -1;
};

struct ModuleRec {
    Handler handler;
    PartitionId part = 0;
    std::vector<Link> links;  // outgoing, sorted by `to`
    std::uint64_t seq = 0;    // per-source sequence counter; only touched by the owning partition
};

// One cross-partition event waiting in a sender's outbox buffer.
struct Outgoing {
    EventKey key;
    ModuleId to;
    Message msg;
    bool dead = false;  // cancelled before it was handed over
};
// Cancellation of an event handed over in an earlier window: (batch, position) at the destination.
struct AntiMessage {
    std::uint64_t batch;
    std::uint32_t index;
};
struct OutBuf {
    std::vector<Outgoing> events;
    std::vector<AntiMessage> cancels;
    SimTime min_time = SimTime::max();  // over `events`; read by the caller thread between windows
    // Id of the batch this buffer forms at the destination: the number of the window it is filled
    // in. Both ends derive it from the same buffer, so neither keeps a counter that would have to
    // survive a topology change, and ids are unique for the lifetime of the simulation.
    std::uint64_t batch_id = 0;
    void clear(std::uint64_t id) {
        events.clear();
        cancels.clear();
        min_time = SimTime::max();
        batch_id = id;
    }
};

// Sender-side record behind a remote EventHandle. In strict-link-cancel mode the same record also
// guards events that stay inside one partition but travel over a declared link: `qh` is then the
// queue handle and `dp` is the own partition.
struct RemoteRec {
    PartitionId dp = 0;
    SimTime time{};            // event time; cancellable while now + D(sender, dp) <= time
    std::uint64_t batch = 0;   // per-destination batch the event was handed over in
    ModuleId from = 0, to = 0; // the link the event travelled over (for the strict rule)
    EventHandle qh{};          // set iff this is a guarded intra-partition event
    std::uint32_t index = 0;   // position inside that batch
    std::uint32_t gen = 1;
    bool live = false;
};
struct RemoteExpiry {
    SimTime time;
    std::uint32_t slot;
    std::uint32_t gen;
};
// Destination-side table of handed-over remote events of one sender. Each non-empty outbox buffer
// becomes one batch, keyed by the id both sides count independently, so an AntiMessage{batch,index}
// resolves to a queue handle by one lookup. A batch is dropped as soon as all its events lie in the
// past (they have run or been cancelled, and the cancellation rule guarantees no anti-message can
// still refer to them). Batches are dropped in *max_time* order, not in id order: a single event far
// in the future - a long remote timer, or the "never" idiom at SimTime::max() - must not keep the
// batches behind it alive, or the table would grow with the length of the run.
struct Batch {
    SimTime max_time{};
    std::vector<EventHandle> handles;  // invalid for entries that were dead on arrival
};
struct BatchRelease {  // min-heap entry by max_time
    SimTime max_time;
    std::uint64_t id;
};
struct InBox {
    std::map<std::uint64_t, Batch> live;  // ordered by batch id (deterministic iteration)
    std::vector<BatchRelease> release;    // min-heap over live batches by max_time

    static bool later(const BatchRelease& a, const BatchRelease& b) { return a.max_time > b.max_time; }
    void add(std::uint64_t id, Batch&& b) {
        release.push_back(BatchRelease{b.max_time, id});
        std::push_heap(release.begin(), release.end(), later);
        live.emplace(id, std::move(b));
    }
    void drop_past(SimTime now) {
        while (!release.empty() && release.front().max_time < now) {
            const std::uint64_t id = release.front().id;
            std::pop_heap(release.begin(), release.end(), later);
            release.pop_back();
            live.erase(id);
        }
    }
};

struct Simulation::Impl {
    Config cfg;
    std::vector<ModuleRec> modules;
    std::vector<std::unique_ptr<Partition>> parts;
    std::unique_ptr<WorkerPool> pool;
    std::uint64_t ext_seq = 0;
    std::atomic<bool> running{false};

    // Partition graph and per-partition lookahead distances, rebuilt lazily after any structural
    // change. Everything here is proportional to the number of *linked partition pairs*, except
    // `dist` (P^2, and only below kExactDistanceLimit partitions).
    bool dist_dirty = true;
    bool any_cross = false;
    bool dist_uniform = false;          // dist == lmin for every pair (large partition counts)
    std::int64_t lmin = kInf;           // smallest cross-partition link lookahead
    std::vector<std::int64_t> dist;     // dist[q*P+p] in ps, kInf = unreachable; empty if uniform
    std::uint64_t window_id = 0;        // monotone window counter, used as the batch id

    // Event trace.
    bool trace_on = false, trace_file_on = false;
    TraceConfig trace_cfg;
    TraceFile trace_file;
    std::vector<std::uint64_t> mod_hash;  // per destination module; written only by its partition
    std::vector<TraceRecord> trace_merge;

    // Window bookkeeping (caller thread).
    std::uint32_t parity = 0;  // outbox buffer being filled in the current window
    std::vector<std::int64_t> t_eff, bound;
    std::int64_t run_ahead = 0;  // high-water mark of (highest executed time - Tmin) over windows

    SimTime min_cross() const;
    void rebuild_dist();
    void rebuild_topology();
    void refresh() {
        if (dist_dirty) {
            rebuild_topology();
            rebuild_dist();
        }
    }
    // Current lookahead of the declared link from -> to, 0 if there is none (strict mode only).
    std::int64_t link_lookahead(ModuleId from, ModuleId to) const {
        if (from >= modules.size()) return 0;
        const auto& ls = modules[from].links;
        const auto it = std::lower_bound(ls.begin(), ls.end(), to, [](const Link& l, ModuleId t) { return l.to < t; });
        return (it != ls.end() && it->to == to) ? it->lookahead.ps() : 0;
    }
    std::int64_t dist_at(PartitionId q, PartitionId p) const {
        if (!any_cross) return kInf;
        if (dist_uniform) return lmin;
        const std::size_t i = q * parts.size() + p;
        return i < dist.size() ? dist[i] : kInf;
    }
    void flush_trace();
};

struct Partition {
    Simulation::Impl& impl;
    PartitionId id;
    Scheduler sched;
    // Outgoing cross-partition edges: destination partitions this partition has a link to, sorted,
    // with one double-buffered outbox each. Only linked pairs exist (not P of them per partition),
    // and Link::out_slot indexes them, so send() needs no lookup.
    std::vector<PartitionId> out_dest;
    std::vector<std::array<OutBuf, 2>> out_buf;  // parallel to out_dest, [parity]
    // Incoming cross-partition edges: {sender, slot of this partition in the sender's out arrays}.
    struct InEdge {
        PartitionId sp;
        std::uint32_t slot;
    };
    std::vector<InEdge> ins;                 // sorted by sender
    std::vector<RemoteRec> rrecs;            // sender side: remote-handle records
    std::vector<std::uint32_t> rfree;
    std::vector<RemoteExpiry> rexp;          // min-heap by event time
    std::map<PartitionId, InBox> inbox;      // destination side, created per sender with traffic
    std::vector<TraceRecord> tbuf;
    std::uint64_t traced = 0;
    std::uint64_t remote_cancels = 0;
    std::uint64_t anti_failures = 0;
    std::uint64_t late_cancels = 0;
    std::size_t max_outbox = 0;  // high-water mark over all (destination, window) buffers
    bool sends_cross = false;    // has at least one outgoing cross-partition link

    Partition(Simulation::Impl& i, PartitionId pid) : impl(i), id(pid) {}

    std::int32_t out_slot_of(PartitionId dp) const {
        const auto it = std::lower_bound(out_dest.begin(), out_dest.end(), dp);
        if (it == out_dest.end() || *it != dp) return -1;
        return static_cast<std::int32_t>(it - out_dest.begin());
    }

    void deliver(ModuleId to, const Message& msg) {
        if (impl.trace_on) trace(to);
        Context ctx(*this, to);
        impl.modules[to].handler(ctx, msg);
    }

    void trace(ModuleId to) {
        const EventKey& k = sched.current_key();
        if (k.time < impl.trace_cfg.start || k.time >= impl.trace_cfg.end) return;
        const TraceRecord r{k.time, k.priority, k.source, k.seq, to, 0};
        impl.mod_hash[to] = trace_hash_mix(impl.mod_hash[to], r);
        ++traced;
        if (impl.trace_file_on) tbuf.push_back(r);
    }

    // ---- sender side: remote handles -------------------------------------------------------
    EventHandle add_remote(PartitionId dp, std::uint64_t batch, SimTime at, std::uint32_t index, ModuleId from, ModuleId to,
                           EventHandle qh = EventHandle{}) {
        std::uint32_t s;
        if (!rfree.empty()) {
            s = rfree.back();
            rfree.pop_back();
        } else {
            s = static_cast<std::uint32_t>(rrecs.size());
            rrecs.emplace_back();
        }
        RemoteRec& r = rrecs[s];
        r.dp = dp;
        r.time = at;
        r.batch = batch;
        r.from = from;
        r.to = to;
        r.qh = qh;
        r.index = index;
        r.live = true;
        rexp.push_back(RemoteExpiry{at, s, r.gen});
        std::push_heap(rexp.begin(), rexp.end(), [](const RemoteExpiry& a, const RemoteExpiry& b) { return a.time > b.time; });
        return EventHandle{s, r.gen, id | kRemoteHandleBit};
    }
    void release_remote(std::uint32_t s) {
        RemoteRec& r = rrecs[s];
        r.live = false;
        if (++r.gen == 0) r.gen = 1;
        rfree.push_back(s);
    }
    const RemoteRec* find_remote(EventHandle h) const {
        if (!h.valid() || !h.remote() || h.owner_partition() != id || h.slot >= rrecs.size()) return nullptr;
        const RemoteRec& r = rrecs[h.slot];
        return (r.live && r.gen == h.gen) ? &r : nullptr;
    }
    // A cancellation travels like the event itself and is merged by the destination only at the
    // next window boundary, while the destination may already have run up to
    // B(dest) <= T(sender) + D(sender, dest) <= now + D(sender, dest). The event is therefore
    // provably still pending exactly while now + D <= event time. D is the *current* partition
    // distance (connect() may have changed a lookahead between runs), which is the same quantity
    // the window bound uses - a value frozen at send time would not be safe.
    bool cancellable(const RemoteRec& r, SimTime now) const {
        // A guarded intra-partition event needs no margin for the window structure (we cancel it
        // in our own queue); a handed-over one needs the distance the window bound is built from.
        std::int64_t need = r.qh.valid() ? 0 : impl.dist_at(id, r.dp);
        if (impl.cfg.strict_link_cancel) need = std::max(need, impl.link_lookahead(r.from, r.to));
        return sat_add_ps(now.ps(), need) <= r.time.ps();
    }
    bool remote_pending(EventHandle h, SimTime now) const {
        const RemoteRec* r = find_remote(h);
        if (!r || !cancellable(*r, now)) return false;
        return r->qh.valid() ? sched.pending(r->qh) : true;
    }
    // in_run: called from a handler (outboxes active); otherwise between runs (outboxes drained).
    bool cancel_remote(EventHandle h, SimTime now, bool in_run) {
        const RemoteRec* r = find_remote(h);
        if (!r) return false;
        if (!cancellable(*r, now)) {  // too late: a cancellation cannot overtake the event
            ++late_cancels;
            return false;
        }
        if (r->qh.valid()) {  // guarded intra-partition event: cancel it in our own queue
            const EventHandle qh = r->qh;
            release_remote(h.slot);
            if (!sched.cancel(qh)) return false;
            ++remote_cancels;
            return true;
        }
        // The slot is looked up (not cached in the record): a record can outlive a topology
        // change, and a stale index would send the anti-message to the wrong destination.
        const std::int32_t slot = in_run ? out_slot_of(r->dp) : -1;
        if (in_run && slot < 0) return false;
        if (in_run && r->batch == out_buf[static_cast<std::size_t>(slot)][impl.parity].batch_id) {
            out_buf[static_cast<std::size_t>(slot)][impl.parity].events[r->index].dead = true;  // still in our open outbox
        } else if (in_run) {
            out_buf[static_cast<std::size_t>(slot)][impl.parity].cancels.push_back(AntiMessage{r->batch, r->index});
        } else if (!impl.parts[r->dp]->cancel_merged(id, r->batch, r->index)) {
            release_remote(h.slot);
            return false;
        }
        release_remote(h.slot);
        ++remote_cancels;
        return true;
    }
    // Records of events that lie before any time at which this partition could still cancel
    // (cancelling needs now + D <= event time with D > 0, so event time < now is hopeless).
    void expire_remote(std::int64_t threshold_ps) {
        auto later = [](const RemoteExpiry& a, const RemoteExpiry& b) { return a.time > b.time; };
        while (!rexp.empty() && rexp.front().time.ps() < threshold_ps) {
            const RemoteExpiry e = rexp.front();
            std::pop_heap(rexp.begin(), rexp.end(), later);
            rexp.pop_back();
            if (e.slot < rrecs.size() && rrecs[e.slot].live && rrecs[e.slot].gen == e.gen) release_remote(e.slot);
        }
    }

    // ---- destination side --------------------------------------------------------------------
    bool cancel_merged(PartitionId s, std::uint64_t batch, std::uint32_t index) {
        const auto box = inbox.find(s);
        if (box == inbox.end()) return false;
        const auto it = box->second.live.find(batch);
        if (it == box->second.live.end()) return false;  // all its events are in the past
        const Batch& b = it->second;
        return index < b.handles.size() && sched.cancel(b.handles[index]);
    }

    // ---- window tasks (run on a pool thread, one task per partition per window) ----------------
    // Buffers of parity `cur` were handed over one window ago and are free again; buffers of the
    // other parity were filled in the last window and are being merged by their destinations now
    // (we only read their size here), so the batch they form gets its id.
    void prologue(std::uint32_t cur) {
        for (auto& bufs : out_buf) {
            // bufs[cur] was filled two windows ago and merged in the last one: its final size is
            // the buffer high-water mark (measured here, so send() stays free of bookkeeping).
            max_outbox = std::max(max_outbox, bufs[cur].events.size());
            bufs[cur].clear(impl.window_id);
        }
    }
    void merge_inbound(std::uint32_t prev) {
        const SimTime now = sched.now();
        for (auto& [sender, box] : inbox) box.drop_past(now);  // independent of inbound traffic
        for (const InEdge& e : ins) {
            OutBuf& buf = impl.parts[e.sp]->out_buf[e.slot][prev];
            if (buf.events.empty() && buf.cancels.empty()) continue;
            InBox& in = inbox[e.sp];
            if (!buf.events.empty()) {
                Batch b;
                b.handles.reserve(buf.events.size());
                for (Outgoing& o : buf.events) {
                    if (o.dead) {
                        b.handles.push_back(EventHandle{});
                        continue;
                    }
                    auto r = sched.insert(o.key, [pp = this, to = o.to, m = std::move(o.msg)] { pp->deliver(to, m); });
                    if (!r) std::abort();  // lookahead invariant broken: kernel bug
                    b.handles.push_back(*r);
                    if (o.key.time > b.max_time) b.max_time = o.key.time;
                }
                in.add(buf.batch_id, std::move(b));
            }
            for (const AntiMessage& a : buf.cancels)
                if (!cancel_merged(e.sp, a.batch, a.index)) ++anti_failures;
        }
    }
};

SimTime Simulation::Impl::min_cross() const {
    SimTime m = SimTime::max();
    for (const auto& mod : modules)
        for (const auto& l : mod.links)
            if (modules[l.to].part != mod.part && l.lookahead < m) m = l.lookahead;
    return m;
}

// Partition graph: one outbox per *linked* partition pair instead of P per partition, plus the
// matching incoming-edge lists, so every per-window loop costs O(edges) rather than O(P^2).
// Only called between runs: outboxes are empty then, and the batch ids of events still in flight
// are window numbers, so no per-pair counter has to survive the change.
void Simulation::Impl::rebuild_topology() {
    const std::size_t P = parts.size();
    any_cross = false;
    lmin = kInf;
    for (auto& p : parts) {
        p->out_dest.clear();
        p->out_buf.clear();
        p->ins.clear();
        p->sends_cross = false;
    }
    for (const auto& mod : modules)
        for (const auto& l : mod.links) {
            const PartitionId dp = modules[l.to].part;
            if (dp == mod.part) continue;
            any_cross = true;
            lmin = std::min(lmin, l.lookahead.ps());
            auto& dests = parts[mod.part]->out_dest;
            const auto it = std::lower_bound(dests.begin(), dests.end(), dp);
            if (it == dests.end() || *it != dp) dests.insert(it, dp);
        }
    for (auto& p : parts) {
        p->out_buf.resize(p->out_dest.size());
        p->sends_cross = !p->out_dest.empty();
        for (auto& bufs : p->out_buf)
            for (auto& b : bufs) b.clear(window_id);
    }
    for (PartitionId q = 0; q < P; ++q)  // incoming edges, in sender order
        for (std::size_t k = 0; k < parts[q]->out_dest.size(); ++k)
            parts[parts[q]->out_dest[k]]->ins.push_back(Partition::InEdge{q, static_cast<std::uint32_t>(k)});
    // Cache the outbox slot in every cross-partition link, so send() needs no lookup at all.
    for (auto& mod : modules)
        for (auto& l : mod.links) {
            const PartitionId dp = modules[l.to].part;
            l.out_slot = (dp == mod.part) ? -1 : parts[mod.part]->out_slot_of(dp);
        }
    // Drop the batch tables of senders that no longer have a link here (their events are gone
    // too: reassign() requires empty queues).
    for (auto& p : parts) {
        auto linked = [&p](PartitionId s) {
            return std::any_of(p->ins.begin(), p->ins.end(), [s](const Partition::InEdge& e) { return e.sp == s; });
        };
        for (auto it = p->inbox.begin(); it != p->inbox.end();) it = linked(it->first) ? std::next(it) : p->inbox.erase(it);
    }
}

// All-pairs lookahead distances over the partition graph (Floyd-Warshall, P^3 once per structural
// change). Above kExactDistanceLimit partitions every pair uses the global minimum lookahead,
// which is always a valid bound and needs no P^2 matrix at all.
void Simulation::Impl::rebuild_dist() {
    const std::size_t P = parts.size();
    dist.clear();
    dist_uniform = true;
    if (any_cross && P <= kExactDistanceLimit) {
        dist_uniform = false;
        dist.assign(P * P, kInf);
        for (const auto& mod : modules)
            for (const auto& l : mod.links) {
                const PartitionId dp = modules[l.to].part;
                if (dp == mod.part) continue;
                std::int64_t& d = dist[mod.part * P + dp];
                d = std::min(d, l.lookahead.ps());
            }
        // Shortest non-empty walks (diagonal starts at infinity, so dist[p][p] = shortest cycle).
        for (std::size_t k = 0; k < P; ++k)
            for (std::size_t i = 0; i < P; ++i) {
                const std::int64_t ik = dist[i * P + k];
                if (ik == kInf) continue;
                for (std::size_t j = 0; j < P; ++j) {
                    const std::int64_t nd = sat_add_ps(ik, dist[k * P + j]);
                    if (nd < dist[i * P + j]) dist[i * P + j] = nd;
                }
            }
    }
    dist_dirty = false;
}

void Simulation::Impl::flush_trace() {
    if (!trace_file_on) return;
    trace_merge.clear();
    for (auto& p : parts) {
        trace_merge.insert(trace_merge.end(), p->tbuf.begin(), p->tbuf.end());
        p->tbuf.clear();
    }
    if (trace_merge.empty()) return;
    std::sort(trace_merge.begin(), trace_merge.end(),
              [](const TraceRecord& a, const TraceRecord& b) { return a.key() < b.key(); });
    trace_file.write(trace_merge);
}

// ---- Context --------------------------------------------------------------------------

PartitionId Context::partition() const { return part_->id; }
SimTime Context::now() const { return part_->sched.now(); }
bool Context::cancel(EventHandle h) {
    if (h.remote()) return part_->cancel_remote(h, part_->sched.now(), true);
    return part_->sched.cancel(h);
}
bool Context::pending(EventHandle h) const {
    if (h.remote()) return part_->remote_pending(h, part_->sched.now());
    return part_->sched.pending(h);
}

std::optional<Context> Context::rebind(ModuleId other) const {
    const auto& mods = part_->impl.modules;
    if (other >= mods.size() || mods[other].part != part_->id) return std::nullopt;
    return Context(*part_, other);
}

std::expected<EventHandle, Error> Context::schedule_self(SimTime delay, Message msg, Priority prio) {
    return send(self_, delay, std::move(msg), prio);
}

std::expected<EventHandle, Error> Context::send(ModuleId to, SimTime delay, Message msg, Priority prio) {
    Partition& p = *part_;
    auto& impl = p.impl;
    if (delay < SimTime{}) return std::unexpected(Error::NegativeDelay);
    if (to >= impl.modules.size()) return std::unexpected(Error::InvalidModule);
    msg.from = self_;
    const SimTime at = sat_add(p.sched.now(), delay);
    const PartitionId dp = impl.modules[to].part;
    ModuleRec& me = impl.modules[self_];
    if (dp == p.id) {
        if (!impl.cfg.strict_link_cancel || to == self_) {
            return p.sched.insert(EventKey{at, prio, self_, me.seq++}, [pp = &p, to, m = std::move(msg)] { pp->deliver(to, m); });
        }
        // Strict mode: a send between two different modules obeys the declared link even when both
        // ends happen to share a partition, so the model behaves the same under any partitioning.
        const auto lit = std::lower_bound(me.links.begin(), me.links.end(), to, [](const Link& l, ModuleId t) { return l.to < t; });
        if (lit == me.links.end() || lit->to != to) return std::unexpected(Error::NoLink);
        if (delay < lit->lookahead) return std::unexpected(Error::LookaheadViolation);
        auto r = p.sched.insert(EventKey{at, prio, self_, me.seq++}, [pp = &p, to, m = std::move(msg)] { pp->deliver(to, m); });
        if (!r) return r;
        return p.add_remote(dp, 0, at, 0, self_, to, *r);
    }
    const auto it = std::lower_bound(me.links.begin(), me.links.end(), to, [](const Link& l, ModuleId t) { return l.to < t; });
    if (it == me.links.end() || it->to != to || it->out_slot < 0) return std::unexpected(Error::NoLink);
    if (delay < it->lookahead) return std::unexpected(Error::LookaheadViolation);
    OutBuf& buf = p.out_buf[static_cast<std::size_t>(it->out_slot)][impl.parity];
    const auto index = static_cast<std::uint32_t>(buf.events.size());
    buf.events.push_back(Outgoing{EventKey{at, prio, self_, me.seq++}, to, std::move(msg), false});
    if (at < buf.min_time) buf.min_time = at;
    return p.add_remote(dp, buf.batch_id, at, index, self_, to);
}

// ---- Simulation -----------------------------------------------------------------------

Simulation::Simulation(Config cfg) : impl_(std::make_unique<Impl>()) {
    if (cfg.partitions == 0) cfg.partitions = 1;
    if (cfg.threads == 0) cfg.threads = 1;
    cfg.partitions = std::min(cfg.partitions, kRemoteHandleBit - 1);
    if (cfg.max_run_ahead < SimTime{}) cfg.max_run_ahead = SimTime{};  // a negative cap would stall
    impl_->cfg = cfg;
    for (PartitionId i = 0; i < cfg.partitions; ++i) {
        impl_->parts.push_back(std::make_unique<Partition>(*impl_, i));
        impl_->parts.back()->sched.set_owner(i);
    }
    impl_->pool = std::make_unique<WorkerPool>(std::min(cfg.threads, cfg.partitions));
}

Simulation::~Simulation() = default;

std::uint32_t Simulation::partitions() const { return impl_->cfg.partitions; }
std::uint32_t Simulation::threads() const { return impl_->cfg.threads; }
std::uint32_t Simulation::effective_threads() const {
    return impl_->pool ? impl_->pool->threads() : 1u;
}
std::size_t Simulation::module_count() const { return impl_->modules.size(); }
PartitionId Simulation::partition_of(ModuleId m) const { return impl_->modules.at(m).part; }
SimTime Simulation::min_cross_lookahead() const { return impl_->min_cross(); }
SimTime Simulation::max_run_ahead() const { return impl_->cfg.max_run_ahead; }
SimTime Simulation::observed_run_ahead() const { return SimTime::from_ps(std::max<std::int64_t>(0, impl_->run_ahead)); }

SimTime Simulation::partition_distance(PartitionId from, PartitionId to) const {
    if (from >= impl_->parts.size() || to >= impl_->parts.size()) return SimTime::max();
    impl_->refresh();
    return SimTime::from_ps(impl_->dist_at(from, to));
}

std::uint64_t Simulation::events_executed() const {
    std::uint64_t n = 0;
    for (const auto& p : impl_->parts) n += p->sched.executed();
    return n;
}

std::uint64_t Simulation::remote_cancels() const {
    std::uint64_t n = 0;
    for (const auto& p : impl_->parts) n += p->remote_cancels;
    return n;
}

std::uint64_t Simulation::remote_cancel_failures() const {
    std::uint64_t n = 0;
    for (const auto& p : impl_->parts) n += p->anti_failures;
    return n;
}

std::uint64_t Simulation::late_cancels() const {
    std::uint64_t n = 0;
    for (const auto& p : impl_->parts) n += p->late_cancels;
    return n;
}

std::size_t Simulation::remote_batches_live() const {
    std::size_t n = 0;
    for (const auto& p : impl_->parts)
        for (const auto& [sender, box] : p->inbox) n += box.live.size();
    return n;
}

std::size_t Simulation::max_outbox_events() const {
    std::size_t n = 0;
    for (const auto& p : impl_->parts) n = std::max(n, p->max_outbox);
    return n;
}

std::size_t Simulation::remote_records_live() const {
    std::size_t n = 0;
    for (const auto& p : impl_->parts)
        for (const auto& r : p->rrecs) n += r.live ? 1 : 0;
    return n;
}

std::expected<ModuleId, Error> Simulation::add_module(PartitionId partition, Handler handler) {
    if (impl_->running) return std::unexpected(Error::Running);
    if (partition >= impl_->cfg.partitions) return std::unexpected(Error::InvalidPartition);
    impl_->modules.push_back(ModuleRec{std::move(handler), partition, {}, 0});
    impl_->dist_dirty = true;
    return static_cast<ModuleId>(impl_->modules.size() - 1);
}

std::expected<void, Error> Simulation::reassign(ModuleId m, PartitionId partition) {
    if (impl_->running) return std::unexpected(Error::Running);
    if (m >= impl_->modules.size()) return std::unexpected(Error::InvalidModule);
    if (partition >= impl_->cfg.partitions) return std::unexpected(Error::InvalidPartition);
    for (const auto& p : impl_->parts)
        if (p->sched.size() != 0) return std::unexpected(Error::Running);
    auto& mods = impl_->modules;
    const PartitionId old = mods[m].part;
    mods[m].part = partition;
    for (const auto& mod : mods)
        for (const auto& l : mod.links)
            if (mods[l.to].part != mod.part && l.lookahead <= SimTime{}) {
                mods[m].part = old;  // roll back: a zero-lookahead link would cross partitions
                return std::unexpected(Error::ZeroLookahead);
            }
    impl_->dist_dirty = true;
    return {};
}

std::expected<void, Error> Simulation::connect(ModuleId from, ModuleId to, SimTime lookahead) {
    if (impl_->running) return std::unexpected(Error::Running);
    auto& mods = impl_->modules;
    if (from >= mods.size() || to >= mods.size()) return std::unexpected(Error::InvalidModule);
    if (lookahead < SimTime{}) return std::unexpected(Error::NegativeLookahead);
    if (mods[from].part != mods[to].part && lookahead == SimTime{}) return std::unexpected(Error::ZeroLookahead);
    auto& links = mods[from].links;
    const auto it = std::lower_bound(links.begin(), links.end(), to, [](const Link& l, ModuleId t) { return l.to < t; });
    if (it != links.end() && it->to == to) it->lookahead = lookahead;
    else links.insert(it, Link{to, lookahead});
    impl_->dist_dirty = true;
    return {};
}

std::expected<EventHandle, Error> Simulation::post(ModuleId to, SimTime at, Message msg, Priority prio) {
    if (impl_->running) return std::unexpected(Error::Running);
    if (to >= impl_->modules.size()) return std::unexpected(Error::InvalidModule);
    if (at < now_) return std::unexpected(Error::PastTime);
    msg.from = kExternalSource;
    Partition* p = impl_->parts[impl_->modules[to].part].get();
    return p->sched.insert(EventKey{at, prio, kExternalSource, impl_->ext_seq++},
                           [p, to, m = std::move(msg)] { p->deliver(to, m); });
}

bool Simulation::cancel(EventHandle h) {
    if (impl_->running || !h.valid()) return false;
    const std::uint32_t owner = h.owner_partition();
    if (owner >= impl_->parts.size()) return false;
    if (h.remote()) {
        impl_->refresh();
        return impl_->parts[owner]->cancel_remote(h, now_, false);
    }
    return impl_->parts[owner]->sched.cancel(h);
}

bool Simulation::pending(EventHandle h) const {
    if (impl_->running || !h.valid()) return false;
    const std::uint32_t owner = h.owner_partition();
    if (owner >= impl_->parts.size()) return false;
    if (h.remote()) {
        impl_->refresh();
        return impl_->parts[owner]->remote_pending(h, now_);
    }
    return impl_->parts[owner]->sched.pending(h);
}

std::expected<void, Error> Simulation::set_trace(TraceConfig cfg) {
    Impl& I = *impl_;
    if (I.running) return std::unexpected(Error::Running);
    (void)I.trace_file.close();
    I.trace_on = false;
    I.trace_file_on = false;
    I.trace_cfg = std::move(cfg);
    I.mod_hash.assign(I.modules.size(), kTraceHashSeed);
    trace_events_ = 0;
    for (auto& p : I.parts) {
        p->traced = 0;
        p->tbuf.clear();
    }
    if (!I.trace_cfg.file.empty()) {
        if (auto r = I.trace_file.open(I.trace_cfg.file); !r) return r;
        I.trace_file_on = true;
    }
    I.trace_on = true;
    return {};
}

std::expected<void, Error> Simulation::close_trace() {
    if (impl_->running) return std::unexpected(Error::Running);
    impl_->trace_file_on = false;
    return impl_->trace_file.close();
}

bool Simulation::trace_enabled() const { return impl_->trace_on; }

std::uint64_t Simulation::trace_hash() const {
    const Impl& I = *impl_;
    if (!I.trace_on) return 0;
    std::uint64_t h = kTraceHashSeed;
    for (std::size_t m = 0; m < I.mod_hash.size(); ++m) {
        h = mix64(h, m);
        h = mix64(h, I.mod_hash[m]);
    }
    return h;
}

std::expected<void, Error> Simulation::run_until(SimTime t) { return run_loop(t, false); }

std::expected<SimTime, Error> Simulation::run_to_completion() {
    if (auto r = run_loop(SimTime::max(), true); !r) return std::unexpected(r.error());
    return now_;
}

std::expected<void, Error> Simulation::run_loop(SimTime t, bool to_completion) {
    Impl& I = *impl_;
    if (I.running) return std::unexpected(Error::Running);
    if (t < now_) return std::unexpected(Error::PastTime);
    I.running = true;
    I.refresh();
    if (I.trace_on) I.mod_hash.resize(I.modules.size(), kTraceHashSeed);

    const std::size_t P = I.parts.size();
    const std::int64_t bound_ps = (t == SimTime::max()) ? kInf : t.ps() + 1;  // exclusive
    const std::int64_t t_ps = t.ps();
    const std::int64_t run_ahead_cap = I.cfg.max_run_ahead.ps();  // kInf == unbounded
    auto& te = I.t_eff;
    auto& bd = I.bound;
    te.assign(P, kInf);
    bd.assign(P, kInf);
    // Window event budget for partitions that can fill an outbox (see Config).
    const std::size_t budget = I.cfg.max_events_per_window == 0
                                   ? 0
                                   : static_cast<std::size_t>(std::min<std::uint64_t>(I.cfg.max_events_per_window, SIZE_MAX));
    I.parity = 0;  // outboxes are empty between runs

    for (;;) {
        const std::uint32_t cur = I.parity, prev = cur ^ 1u;
        I.flush_trace();
        // T(p): earliest event p will execute = own queue + messages handed over last window.
        // Only partitions with a direct link to p can have handed anything over, so this costs
        // O(cross-partition links), not O(P^2).
        std::int64_t tmin = kInf;
        for (std::size_t p = 0; p < P; ++p) {
            const auto nt = I.parts[p]->sched.next_time();
            std::int64_t v = nt ? nt->ps() : kInf;
            for (const Partition::InEdge& e : I.parts[p]->ins)
                v = std::min(v, I.parts[e.sp]->out_buf[e.slot][prev].min_time.ps());
            te[p] = v;
            tmin = std::min(tmin, v);
        }
        if (tmin >= bound_ps) break;
        {  // run-ahead actually used so far, for the invariant the cap below promises
            std::int64_t hi = 0;
            for (std::size_t p = 0; p < P; ++p) hi = std::max(hi, I.parts[p]->sched.now().ps());
            I.run_ahead = std::max(I.run_ahead, hi - tmin);
        }
        // B(p) = min_q T(q) + D(q,p): nothing can reach p before that.
        if (!I.any_cross) {
            std::fill(bd.begin(), bd.end(), bound_ps);
        } else if (I.dist_uniform) {  // every pair is Lmin apart: the old global rule, O(P)
            std::fill(bd.begin(), bd.end(), std::min(bound_ps, sat_add_ps(tmin, I.lmin)));
        } else {
            std::fill(bd.begin(), bd.end(), bound_ps);
            for (std::size_t q = 0; q < P; ++q) {  // q outer: one contiguous sweep of row q per q
                const std::int64_t tq = te[q];
                if (tq == kInf) continue;
                const std::int64_t* row = &I.dist[q * P];
                for (std::size_t p = 0; p < P; ++p) {
                    if (row[p] == kInf) continue;
                    const std::int64_t v = sat_add_ps(tq, row[p]);
                    if (v < bd[p]) bd[p] = v;
                }
            }
        }
        // Run-ahead cap (Config::max_run_ahead): no partition may execute an event later than
        // Tmin + cap, so a decision taken at any simulation time E >= Tmin is invalidated by at
        // most `cap` of already-executed events. The partition holding Tmin keeps running (its
        // events at Tmin are <= the cap), so windows still make progress.
        if (P > 1 && run_ahead_cap != kInf) {
            const std::int64_t cap = sat_add_ps(sat_add_ps(tmin, run_ahead_cap), 1);  // exclusive
            for (std::size_t p = 0; p < P; ++p) bd[p] = std::min(bd[p], cap);
        }
        ++I.window_id;
        I.pool->run(P, [&, cur, prev](std::size_t i) {
            Partition& p = *I.parts[i];
            p.prologue(cur);
            p.merge_inbound(prev);
            p.expire_remote(std::min({te[i], bd[i], t_ps}));
            p.sched.run_before(SimTime::from_ps(bd[i]), p.sends_cross ? budget : 0);
        });
        I.parity ^= 1u;
        ++windows_;
    }
    {  // hand over what the last window produced, then reset the buffers for the next run
        const std::uint32_t cur = I.parity, prev = cur ^ 1u;
        ++I.window_id;
        I.pool->run(P, [&, cur, prev](std::size_t i) {
            I.parts[i]->prologue(cur);
            I.parts[i]->merge_inbound(prev);
        });
        ++I.window_id;
        for (auto& p : I.parts)
            for (auto& bufs : p->out_buf)
                for (auto& b : bufs) b.clear(I.window_id);
        I.parity = 0;
    }
    I.flush_trace();
    if (I.trace_on) {
        trace_events_ = 0;
        for (auto& p : I.parts) trace_events_ += p->traced;
    }
    if (to_completion) {
        SimTime last = now_;
        for (auto& p : I.parts) last = std::max(last, p->sched.now());
        now_ = last;
    } else {
        now_ = t;
    }
    for (auto& p : I.parts) p->sched.advance_to(now_);
    I.running = false;
    return {};
}

}  // namespace netlab::kernel
