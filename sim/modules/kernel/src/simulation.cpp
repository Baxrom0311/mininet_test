#include "netlab/kernel/simulation.hpp"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <optional>
#include <utility>

#include "worker_pool.hpp"

namespace netlab::kernel {

namespace {
SimTime sat_add(SimTime a, SimTime b) {
    if (b.ps() > SimTime::max().ps() - a.ps()) return SimTime::max();
    return a + b;
}
}  // namespace

struct Link {
    ModuleId to;
    SimTime lookahead;
};

struct ModuleRec {
    Handler handler;
    PartitionId part = 0;
    std::vector<Link> links;  // outgoing, sorted by insertion
    std::uint64_t seq = 0;    // per-source sequence counter; only touched by the owning partition
};

struct Outgoing {
    EventKey key;
    ModuleId to;
    Message msg;
};

struct Simulation::Impl {
    Config cfg;
    std::vector<ModuleRec> modules;
    std::vector<std::unique_ptr<Partition>> parts;
    std::unique_ptr<WorkerPool> pool;
    std::uint64_t ext_seq = 0;
    std::atomic<bool> running{false};

    SimTime min_cross() const;
};

struct Partition {
    Simulation::Impl& impl;
    PartitionId id;
    Scheduler sched;
    std::vector<std::vector<Outgoing>> outbox;  // indexed by destination partition

    Partition(Simulation::Impl& i, PartitionId pid, std::size_t nparts) : impl(i), id(pid), outbox(nparts) {}

    void deliver(ModuleId to, const Message& msg) {
        Context ctx(*this, to);
        impl.modules[to].handler(ctx, msg);
    }
};

SimTime Simulation::Impl::min_cross() const {
    SimTime m = SimTime::max();
    for (const auto& mod : modules)
        for (const auto& l : mod.links)
            if (modules[l.to].part != mod.part && l.lookahead < m) m = l.lookahead;
    return m;
}

// ---- Context --------------------------------------------------------------------------

PartitionId Context::partition() const { return part_->id; }
SimTime Context::now() const { return part_->sched.now(); }
bool Context::cancel(EventHandle h) { return part_->sched.cancel(h); }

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
    if (dp == p.id) {
        return p.sched.insert(EventKey{at, prio, self_, impl.modules[self_].seq++}, [pp = &p, to, m = std::move(msg)] { pp->deliver(to, m); });
    }
    const Link* link = nullptr;
    for (const auto& l : impl.modules[self_].links)
        if (l.to == to) link = &l;
    if (!link) return std::unexpected(Error::NoLink);
    if (delay < link->lookahead) return std::unexpected(Error::LookaheadViolation);
    p.outbox[dp].push_back(Outgoing{EventKey{at, prio, self_, impl.modules[self_].seq++}, to, std::move(msg)});
    return EventHandle{};
}

// ---- Simulation -----------------------------------------------------------------------

Simulation::Simulation(Config cfg) : impl_(std::make_unique<Impl>()) {
    if (cfg.partitions == 0) cfg.partitions = 1;
    if (cfg.threads == 0) cfg.threads = 1;
    impl_->cfg = cfg;
    for (PartitionId i = 0; i < cfg.partitions; ++i)
        {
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
    return {};
}

std::expected<void, Error> Simulation::connect(ModuleId from, ModuleId to, SimTime lookahead) {
    if (impl_->running) return std::unexpected(Error::Running);
    auto& mods = impl_->modules;
    if (from >= mods.size() || to >= mods.size()) return std::unexpected(Error::InvalidModule);
    if (lookahead < SimTime{}) return std::unexpected(Error::NegativeLookahead);
    if (mods[from].part != mods[to].part && lookahead == SimTime{}) return std::unexpected(Error::ZeroLookahead);
    for (auto& l : mods[from].links)
        if (l.to == to) {
            l.lookahead = lookahead;
            return {};
        }
    mods[from].links.push_back(Link{to, lookahead});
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
    if (impl_->running || h.owner >= impl_->parts.size()) return false;
    return impl_->parts[h.owner]->sched.cancel(h);
}

std::expected<void, Error> Simulation::run_until(SimTime t) {
    Impl& I = *impl_;
    if (I.running) return std::unexpected(Error::Running);
    if (t < now_) return std::unexpected(Error::PastTime);
    I.running = true;

    const SimTime lookahead = I.min_cross();
    const bool cross = lookahead != SimTime::max();
    const std::size_t P = I.parts.size();
    const SimTime bound = (t == SimTime::max()) ? t : t + SimTime::from_ps(1);  // exclusive

    const std::function<void(std::size_t)> merge = [&](std::size_t dp) {
        Partition& dst = *I.parts[dp];
        for (std::size_t s = 0; s < P; ++s) {
            auto& box = I.parts[s]->outbox[dp];
            for (auto& o : box) {
                auto r = dst.sched.insert(o.key, [pp = &dst, to = o.to, m = std::move(o.msg)] { pp->deliver(to, m); });
                if (!r) std::abort();  // lookahead invariant broken: kernel bug
            }
            box.clear();
        }
    };

    for (;;) {
        std::optional<SimTime> tmin;
        for (auto& p : I.parts) {
            auto nt = p->sched.next_time();
            if (nt && (!tmin || *nt < *tmin)) tmin = nt;
        }
        if (!tmin || *tmin >= bound) break;
        const SimTime limit = std::min(sat_add(*tmin, lookahead), bound);
        I.pool->run(P, [&](std::size_t i) { I.parts[i]->sched.run_before(limit); });
        ++windows_;
        if (cross) I.pool->run(P, merge);
    }
    for (auto& p : I.parts) p->sched.advance_to(t);
    now_ = t;
    I.running = false;
    return {};
}

}  // namespace netlab::kernel
