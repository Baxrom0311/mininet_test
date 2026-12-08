// Network: nodes, modules, links and the transceiver pipeline bound to the kernel.
// Every node is one kernel module; all state of a node is touched only by that node's handler.
#include "netlab/netmodel/network.hpp"

#include <algorithm>
#include <bit>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <utility>

namespace netlab::netmodel {

namespace {

enum MsgKind : std::uint32_t { kBegin = 1, kStream, kSelf, kStatwire, kTxEnd, kRxStart, kRxEnd };

// Payloads travelling inside kernel messages. A payload is owned by exactly one node after the
// kernel delivered it, so the receiver may mutate it (const_cast of the immutable kernel view).
struct PacketBox {
    packet::Packet pk;
};
struct Transmission {
    TransmissionData td;
    packet::Packet pk;
    SimTime enqueued;
    std::uint64_t id = 0;  // reception id on the receiving channel
};

constexpr std::uint64_t pack(std::uint32_t hi, std::uint32_t lo) { return (static_cast<std::uint64_t>(hi) << 32) | lo; }
constexpr std::uint32_t hi32(std::uint64_t v) { return static_cast<std::uint32_t>(v >> 32); }
constexpr std::uint32_t lo32(std::uint64_t v) { return static_cast<std::uint32_t>(v & 0xFFFFFFFFu); }

void rec(Statistic* s, SimTime t, double v) {
    if (s) s->record(t, v);
}

std::string format_name(const packet::Packet& pk) {
    if (!pk.valid() || !pk.format()) return "unformatted";
    return pk.format()->name();
}

bool format_allowed(const std::vector<std::string>& allowed, const std::string& fmt) {
    return allowed.empty() || std::find(allowed.begin(), allowed.end(), fmt) != allowed.end();
}

std::string dir_suffix(bool duplex, unsigned dir) {
    if (!duplex) return "";
    return dir == 0 ? " -->" : " <--";
}

// Bits of a reception that have arrived by `now` (integer arithmetic, no float).
std::uint64_t bits_arrived(const TransmissionData& td, SimTime now) {
    if (now >= td.end_rx) return td.size_bits;
    if (now <= td.start_rx) return 0;
    const auto dur = static_cast<std::uint64_t>((td.end_rx - td.start_rx).ps());
    const auto el = static_cast<std::uint64_t>((now - td.start_rx).ps());
    if (dur == 0) return td.size_bits;
    __extension__ typedef unsigned __int128 u128;
    return static_cast<std::uint64_t>(static_cast<u128>(td.size_bits) * el / dur);
}

}  // namespace

// ---- internal state ------------------------------------------------------------------------------

struct TxStats {
    Statistic *busy = nullptr, *thr_bits = nullptr, *thr_pkts = nullptr, *util = nullptr;
    Statistic *qsize_bits = nullptr, *qsize_pkts = nullptr, *qdelay = nullptr;
    Statistic *closure_n = nullptr, *closure_pct = nullptr, *valid_n = nullptr, *valid_pct = nullptr;
    Statistic *noise_n = nullptr, *noise_pct = nullptr, *ignore_n = nullptr, *ignore_pct = nullptr;
};
struct RxStats {
    Statistic *busy = nullptr, *thr_bits = nullptr, *thr_pkts = nullptr, *util = nullptr;
    Statistic *ber = nullptr, *bit_errors = nullptr, *loss = nullptr, *coll = nullptr, *power = nullptr, *snr = nullptr;
};
struct LinkDirStats {
    Statistic *thr_bits = nullptr, *thr_pkts = nullptr, *util = nullptr, *qdelay = nullptr;
    Statistic *ber = nullptr, *bit_errors = nullptr, *loss = nullptr, *busy = nullptr, *coll = nullptr;
};

struct TxChannel {
    TxChannelInfo info;
    ChannelRef peer;                // ptp: the receiving channel
    unsigned dir = 0;               // ptp: 0 = a->b, 1 = b->a
    std::deque<std::pair<packet::Packet, SimTime>> queue;
    std::uint64_t queued_bits = 0;
    bool busy = false;
    std::uint64_t cur_bits = 0;
    std::vector<ChannelRef> rx_group;  // radio candidates
    TxStats st;
    LinkDirStats* lst = nullptr;
};

struct Reception {
    std::shared_ptr<Transmission> t;
    std::uint64_t bits_done = 0;
};

struct RxChannel {
    RxChannelInfo info;
    std::vector<Reception> active;
    std::uint64_t next_id = 1;
    rng::Rng rng;
    RxStats st;
    LinkDirStats* lst = nullptr;
};

struct ModuleState {
    std::string name;
    ModuleType type = ModuleType::Processor;
    LinkKind kind = LinkKind::PointToPoint;
    std::unique_ptr<ProcessBehaviour> proc;
    std::vector<TxChannel> tx;
    std::vector<RxChannel> rx;
    std::map<unsigned, std::pair<ModuleIndex, unsigned>> out_streams;
    std::map<std::string, Statistic*, std::less<>> local_stats;
    std::map<std::string, std::vector<std::size_t>, std::less<>> wires_by_stat;  // local stat -> wire indices
    std::shared_ptr<const RadioPipeline> radio;
};

struct NodeState {
    std::string name;
    Position pos;
    Trajectory traj;
    std::vector<ModuleState> modules;
    std::vector<StatWireSpec> wires;
    kernel::ModuleId kid = 0;
    packet::PacketIdGenerator ids;
    rng::Rng rng;
    std::vector<TraceRecord> trace;
    std::uint64_t trace_seq = 0;
};

struct LinkState {
    std::string name;
    LinkKind kind = LinkKind::PointToPoint;
    LinkAttrs attrs;
    Endpoint a, b;
    bool duplex = true;
    std::vector<Endpoint> taps;
    std::shared_ptr<const PtpPipeline> ptp;
    std::shared_ptr<const BusPipeline> bus;
    LinkDirStats dir_stats[2];
};

struct Network::Impl {
    std::uint64_t seed = 0;
    std::vector<NodeState> nodes;
    std::vector<LinkState> links;
    StatRegistry stats;
    ModulationTable modulations = ModulationTable::standard();
    std::shared_ptr<const RadioPipeline> radio_default = std::make_shared<RadioPipeline>(default_radio_pipeline());
    std::shared_ptr<const PtpPipeline> ptp_default = std::make_shared<PtpPipeline>(default_ptp_pipeline());
    std::shared_ptr<const BusPipeline> bus_default = std::make_shared<BusPipeline>(default_bus_pipeline());
    std::vector<std::pair<std::string, std::string>> vector_requests;
    bool tracing = false;
    bool attached = false;
    std::vector<kernel::PartitionId> partition;
    SimTime run_start, run_end;
    std::mutex err_mutex;
    std::optional<Error> first_error;

    // ---- helpers -----------------------------------------------------------------------------
    Position position(NodeIndex n, SimTime t) const { return nodes[n].traj.at(t, nodes[n].pos); }

    void set_error(Errc c, std::string m) {
        std::lock_guard<std::mutex> g(err_mutex);
        if (!first_error) first_error = Error{c, std::move(m)};
    }

    void trace(NodeIndex n, SimTime t, std::string what, packet::PacketId id) {
        if (!tracing) return;
        auto& ns = nodes[n];
        ns.trace.push_back(TraceRecord{t, n, ns.trace_seq++, std::move(what), id});
    }

    std::string channel_owner(NodeIndex n, ModuleIndex m, std::uint32_t ch) const {
        return nodes[n].name + "." + nodes[n].modules[m].name + ".channel [" + std::to_string(ch) + "]";
    }

    const RadioPipeline& radio_pipeline(const ModuleState& m) const { return m.radio ? *m.radio : *radio_default; }
    const PtpPipeline& ptp_pipeline(LinkIndex l) const { return links[l].ptp ? *links[l].ptp : *ptp_default; }
    const BusPipeline& bus_pipeline(LinkIndex l) const { return links[l].bus ? *links[l].bus : *bus_default; }

    // Local statistic written by module m of node n: statwires + registered Statistic.
    void stat_write(kernel::Context* c, NodeIndex n, ModuleIndex m, std::string_view name, double v) {
        auto& ns = nodes[n];
        auto& ms = ns.modules[m];
        const SimTime now = c ? c->now() : run_end;
        if (auto it = ms.local_stats.find(name); it != ms.local_stats.end()) it->second->record(now, v);
        if (!c) return;
        if (auto it = ms.wires_by_stat.find(name); it != ms.wires_by_stat.end()) {
            for (std::size_t w : it->second) {
                const auto& wire = ns.wires[w];
                kernel::Message msg;
                msg.kind = kStatwire;
                msg.a = pack(wire.dst, wire.dst_index);
                msg.b = std::bit_cast<std::uint64_t>(v);
                (void)c->schedule_self(SimTime{}, std::move(msg));
            }
        }
    }

    // ---- kernel handler ----------------------------------------------------------------------
    void handle(Network& net, NodeIndex n, kernel::Context& c, const kernel::Message& m);
    void deliver_stream(Network& net, NodeIndex n, ModuleIndex dst, unsigned idx, packet::Packet pk, kernel::Context& c);
    void enqueue(Network& net, NodeIndex n, ModuleIndex m, std::uint32_t ch, packet::Packet pk, kernel::Context& c);
    void start_tx(NodeIndex n, ModuleIndex m, std::uint32_t ch, packet::Packet pk, SimTime enqueued, kernel::Context& c);
    void send_transmission(NodeIndex n, const TransmissionData& td, packet::Packet pk, SimTime enqueued, kernel::Context& c);
    void tx_end(NodeIndex n, ModuleIndex m, std::uint32_t ch, kernel::Context& c);
    void rx_start(NodeIndex n, kernel::Context& c, const kernel::Message& m);
    void rx_end(NodeIndex n, ModuleIndex m, std::uint32_t ch, std::uint64_t id, kernel::Context& c);
    void close_segment(NodeIndex n, ModuleIndex m, RxChannel& r, Reception& rc, SimTime now);
    void recompute_noise(RxChannel& r);
    void register_statistics();
};

// ---- handler ------------------------------------------------------------------------------------

void Network::Impl::handle(Network& net, NodeIndex n, kernel::Context& c, const kernel::Message& m) {
    auto& ns = nodes[n];
    switch (m.kind) {
        case kBegin:
            for (ModuleIndex i = 0; i < ns.modules.size(); ++i) {
                if (!ns.modules[i].proc) continue;
                ModuleContext ctx = net.make_context(&c, n, i);
                ns.modules[i].proc->begin(ctx);
            }
            break;
        case kStream: {
            auto* box = const_cast<PacketBox*>(static_cast<const PacketBox*>(m.payload.get()));
            if (!box) break;
            deliver_stream(net, n, hi32(m.a), lo32(m.a), std::move(box->pk), c);
            break;
        }
        case kSelf: {
            const ModuleIndex mod = hi32(m.a);
            if (mod >= ns.modules.size() || !ns.modules[mod].proc) break;
            ModuleContext ctx = net.make_context(&c, n, mod);
            ns.modules[mod].proc->on_self(ctx, lo32(m.a), m.b);
            break;
        }
        case kStatwire: {
            const ModuleIndex mod = hi32(m.a);
            if (mod >= ns.modules.size() || !ns.modules[mod].proc) break;
            ModuleContext ctx = net.make_context(&c, n, mod);
            ns.modules[mod].proc->on_statwire(ctx, lo32(m.a), std::bit_cast<double>(m.b));
            break;
        }
        case kTxEnd: tx_end(n, hi32(m.a), lo32(m.a), c); break;
        case kRxStart: rx_start(n, c, m); break;
        case kRxEnd: rx_end(n, hi32(m.a), lo32(m.a), m.b, c); break;
        default: break;
    }
}

void Network::Impl::deliver_stream(Network& net, NodeIndex n, ModuleIndex dst, unsigned idx, packet::Packet pk, kernel::Context& c) {
    auto& ns = nodes[n];
    if (dst >= ns.modules.size()) return;
    auto& ms = ns.modules[dst];
    switch (ms.type) {
        case ModuleType::Processor:
            if (ms.proc) {
                ModuleContext ctx = net.make_context(&c, n, dst);
                ms.proc->on_packet(ctx, idx, std::move(pk));
            }
            break;
        case ModuleType::Transmitter: enqueue(net, n, dst, idx, std::move(pk), c); break;
        case ModuleType::Receiver: break;  // streams never end in a receiver (rejected at add_stream)
    }
}

void Network::Impl::enqueue(Network&, NodeIndex n, ModuleIndex m, std::uint32_t ch, packet::Packet pk, kernel::Context& c) {
    auto& ms = nodes[n].modules[m];
    if (ch >= ms.tx.size() || !pk.valid()) return;
    auto& t = ms.tx[ch];
    const SimTime now = c.now();
    const std::string fmt = format_name(pk);
    bool ok = format_allowed(t.info.attrs.packet_formats, fmt);
    if (ok && t.info.link != kNone) ok = format_allowed(links[t.info.link].attrs.packet_formats, fmt);
    if (!ok) {
        ++t.info.packets_dropped;
        if (tracing) trace(n, now, "tx drop (format " + fmt + ") " + ms.name + "[" + std::to_string(ch) + "]", pk.id());
        return;
    }
    if (t.busy) {
        t.queued_bits += pk.size_bits();
        t.queue.emplace_back(std::move(pk), now);
        rec(t.st.qsize_bits, now, static_cast<double>(t.queued_bits));
        rec(t.st.qsize_pkts, now, static_cast<double>(t.queue.size()));
        return;
    }
    start_tx(n, m, ch, std::move(pk), now, c);
}

void Network::Impl::start_tx(NodeIndex n, ModuleIndex m, std::uint32_t ch, packet::Packet pk, SimTime enqueued, kernel::Context& c) {
    auto& ms = nodes[n].modules[m];
    auto& t = ms.tx[ch];
    const SimTime now = c.now();

    TransmissionData td;
    td.kind = ms.kind;
    td.link = t.info.link;
    td.tx = ChannelRef{n, m, ch};
    td.size_bits = pk.size_bits();
    td.start_tx = now;
    td.tx_attrs = &t.info.attrs;
    td.link_attrs = td.link != kNone ? &links[td.link].attrs : nullptr;
    td.tx_pos = position(n, now);
    StageContext sc{now, nullptr, &pk, &modulations};

    if (tracing) trace(n, now, "tx start " + ms.name + "[" + std::to_string(ch) + "]", pk.id());

    switch (ms.kind) {
        case LinkKind::PointToPoint: {
            if (td.link == kNone) return;  // unconnected transmitter: packet vanishes
            const auto& pipe = ptp_pipeline(td.link);
            pipe.txdel(td, sc);
            td.end_tx = now + td.tx_delay;
            td.tx_pos_end = position(n, td.end_tx);
            td.rx = t.peer;
            td.rx_attrs = &nodes[td.rx.node].modules[td.rx.module].rx[td.rx.channel].info.attrs;
            td.rx_pos = position(td.rx.node, now);
            td.rx_pos_end = position(td.rx.node, td.end_tx);
            td.distance_m = distance(td.tx_pos, td.rx_pos);
            pipe.propdel(td, sc);
            td.start_rx = now + td.prop_delay;
            td.end_rx = td.end_tx + td.prop_delay;
            send_transmission(n, td, std::move(pk), enqueued, c);
            break;
        }
        case LinkKind::Bus: {
            if (td.link == kNone) return;
            const auto& pipe = bus_pipeline(td.link);
            pipe.txdel(td, sc);
            td.end_tx = now + td.tx_delay;
            td.tx_pos_end = position(n, td.end_tx);
            for (const auto& tap : links[td.link].taps) {
                if (tap.rx == kNone) continue;
                const auto& rxm = nodes[tap.node].modules[tap.rx];
                if (ch >= rxm.rx.size()) continue;
                TransmissionData d = td;
                d.rx = ChannelRef{tap.node, tap.rx, ch};
                d.rx_attrs = &rxm.rx[ch].info.attrs;
                d.rx_pos = position(tap.node, now);
                d.rx_pos_end = position(tap.node, d.end_tx);
                d.distance_m = distance(d.tx_pos, d.rx_pos);
                pipe.closure(d, sc);
                if (!d.closure) continue;
                pipe.propdel(d, sc);
                d.start_rx = now + d.prop_delay;
                d.end_rx = d.end_tx + d.prop_delay;
                send_transmission(n, d, pk, enqueued, c);
            }
            break;
        }
        case LinkKind::Radio: {
            const auto& pipe = radio_pipeline(ms);
            pipe.txdel(td, sc);
            td.end_tx = now + td.tx_delay;
            td.tx_pos_end = position(n, td.end_tx);
            std::uint64_t n_closure = 0, n_valid = 0, n_noise = 0, n_ignore = 0;
            for (const auto& cand : t.rx_group) {
                const auto& rxm = nodes[cand.node].modules[cand.module];
                TransmissionData d = td;
                d.rx = cand;
                d.rx_attrs = &rxm.rx[cand.channel].info.attrs;
                d.rx_pos = position(cand.node, now);
                d.rx_pos_end = position(cand.node, d.end_tx);
                d.distance_m = distance(d.tx_pos, d.rx_pos);
                pipe.closure(d, sc);
                if (!d.closure) continue;
                ++n_closure;
                pipe.chanmatch(d, sc);
                if (d.match == MatchStatus::Ignore) {
                    ++n_ignore;
                    continue;
                }
                if (d.match == MatchStatus::Valid) ++n_valid; else ++n_noise;
                pipe.tagain(d, sc);
                pipe.propdel(d, sc);
                d.start_rx = now + d.prop_delay;
                d.end_rx = d.end_tx + d.end_prop_delay;
                if (d.end_rx < d.start_rx) d.end_rx = d.start_rx;
                send_transmission(n, d, pk, enqueued, c);
            }
            const double total = static_cast<double>(t.rx_group.size());
            rec(t.st.closure_n, now, static_cast<double>(n_closure));
            rec(t.st.valid_n, now, static_cast<double>(n_valid));
            rec(t.st.noise_n, now, static_cast<double>(n_noise));
            rec(t.st.ignore_n, now, static_cast<double>(n_ignore));
            if (total > 0.0) {
                rec(t.st.closure_pct, now, 100.0 * static_cast<double>(n_closure) / total);
                rec(t.st.valid_pct, now, 100.0 * static_cast<double>(n_valid) / total);
                rec(t.st.noise_pct, now, 100.0 * static_cast<double>(n_noise) / total);
                rec(t.st.ignore_pct, now, 100.0 * static_cast<double>(n_ignore) / total);
            }
            break;
        }
    }

    t.busy = true;
    t.cur_bits = td.size_bits;
    const double qd = (now - enqueued).seconds();
    rec(t.st.busy, now, 1.0);
    rec(t.st.util, now, 100.0);
    rec(t.st.qdelay, now, qd);
    if (t.lst) {
        rec(t.lst->busy, now, 1.0);
        rec(t.lst->util, now, 100.0);
        rec(t.lst->qdelay, now, qd);
    }
    stat_write(&c, n, m, "channel [" + std::to_string(ch) + "] " + std::string(to_string(ms.kind)) + " transmitter.busy", 1.0);
    kernel::Message msg;
    msg.kind = kTxEnd;
    msg.a = pack(m, ch);
    (void)c.schedule_self(td.tx_delay, std::move(msg));
}

void Network::Impl::send_transmission(NodeIndex n, const TransmissionData& td, packet::Packet pk, SimTime enqueued, kernel::Context& c) {
    auto tr = std::make_shared<Transmission>();
    tr->td = td;
    tr->pk = std::move(pk);
    tr->enqueued = enqueued;
    kernel::Message msg;
    msg.kind = kRxStart;
    msg.a = pack(td.rx.module, td.rx.channel);
    msg.payload = std::shared_ptr<const void>(std::move(tr));
    auto r = c.send(nodes[td.rx.node].kid, td.prop_delay, std::move(msg));
    if (!r) {
        set_error(Errc::Kernel, "send " + nodes[n].name + " -> " + nodes[td.rx.node].name + ": " + std::string(kernel::to_string(r.error())));
    }
}

void Network::Impl::tx_end(NodeIndex n, ModuleIndex m, std::uint32_t ch, kernel::Context& c) {
    auto& ms = nodes[n].modules[m];
    if (ch >= ms.tx.size()) return;
    auto& t = ms.tx[ch];
    const SimTime now = c.now();
    t.busy = false;
    ++t.info.packets_sent;
    t.info.bits_sent += t.cur_bits;
    rec(t.st.thr_bits, now, static_cast<double>(t.cur_bits));
    rec(t.st.thr_pkts, now, 1.0);
    if (t.lst) {
        rec(t.lst->thr_bits, now, static_cast<double>(t.cur_bits));
        rec(t.lst->thr_pkts, now, 1.0);
    }
    if (!t.queue.empty()) {
        auto [pk, enq] = std::move(t.queue.front());
        t.queue.pop_front();
        t.queued_bits -= pk.size_bits();
        rec(t.st.qsize_bits, now, static_cast<double>(t.queued_bits));
        rec(t.st.qsize_pkts, now, static_cast<double>(t.queue.size()));
        start_tx(n, m, ch, std::move(pk), enq, c);
        return;
    }
    rec(t.st.busy, now, 0.0);
    rec(t.st.util, now, 0.0);
    if (t.lst) {
        rec(t.lst->busy, now, 0.0);
        rec(t.lst->util, now, 0.0);
    }
    stat_write(&c, n, m, "channel [" + std::to_string(ch) + "] " + std::string(to_string(ms.kind)) + " transmitter.busy", 0.0);
}

void Network::Impl::recompute_noise(RxChannel& r) {
    for (std::size_t i = 0; i < r.active.size(); ++i) {
        double sum = 0.0;
        for (std::size_t j = 0; j < r.active.size(); ++j)
            if (j != i) sum += r.active[j].t->td.rcvd_power_w;
        r.active[i].t->td.noise_accum_w = sum;
    }
}

void Network::Impl::close_segment(NodeIndex n, ModuleIndex m, RxChannel& r, Reception& rc, SimTime now) {
    auto& td = rc.t->td;
    if (td.match != MatchStatus::Valid) return;
    const std::uint64_t so_far = bits_arrived(td, now);
    if (so_far < rc.bits_done) return;
    td.segment_bits = so_far - rc.bits_done;
    const auto& pipe = radio_pipeline(nodes[n].modules[m]);
    StageContext sc{now, &r.rng, &rc.t->pk, &modulations};
    pipe.inoise(td, sc);
    pipe.snr(td, sc);
    pipe.ber(td, sc);
    pipe.error(td, sc);
    rc.bits_done = so_far;
    rec(r.st.snr, now, td.snr_db);
}

void Network::Impl::rx_start(NodeIndex n, kernel::Context& c, const kernel::Message& m) {
    const ModuleIndex mod = hi32(m.a);
    const std::uint32_t ch = lo32(m.a);
    auto& ns = nodes[n];
    if (mod >= ns.modules.size()) return;
    auto& ms = ns.modules[mod];
    if (ch >= ms.rx.size()) return;
    auto& r = ms.rx[ch];
    auto tr = std::const_pointer_cast<Transmission>(std::static_pointer_cast<const Transmission>(m.payload));
    if (!tr) return;
    const SimTime now = c.now();
    auto& td = tr->td;
    td.rx_attrs = &r.info.attrs;
    td.link_attrs = td.link != kNone ? &links[td.link].attrs : nullptr;
    StageContext sc{now, &r.rng, &tr->pk, &modulations};
    const std::string chname = "channel [" + std::to_string(ch) + "] " + std::string(to_string(ms.kind)) + " receiver.";

    if (tracing) trace(n, now, "rx start " + ms.name + "[" + std::to_string(ch) + "]", tr->pk.id());

    switch (ms.kind) {
        case LinkKind::PointToPoint: break;
        case LinkKind::Bus: {
            if (td.link == kNone) break;
            const auto& pipe = bus_pipeline(td.link);
            bool collided = false;
            for (auto& a : r.active) {
                const int before = td.num_colls;
                pipe.coll(a.t->td, td, sc);
                if (td.num_colls != before) collided = true;
            }
            if (collided) {
                ++r.info.collisions;
                stat_write(&c, n, mod, chname + "collision status", 1.0);
            }
            break;
        }
        case LinkKind::Radio: {
            const auto& pipe = radio_pipeline(ms);
            pipe.ragain(td, sc);
            pipe.power(td, sc);
            pipe.bkgnoise(td, sc);
            for (auto& a : r.active) close_segment(n, mod, r, a, now);
            if (td.match == MatchStatus::Valid) {
                rec(r.st.power, now, td.rcvd_power_w);
                stat_write(&c, n, mod, chname + "received power (W)", td.rcvd_power_w);
            }
            break;
        }
    }

    tr->id = r.next_id++;
    r.active.push_back(Reception{tr, 0});
    if (ms.kind == LinkKind::Radio) recompute_noise(r);
    if (r.active.size() == 1) {
        rec(r.st.busy, now, 1.0);
        rec(r.st.util, now, 100.0);
        stat_write(&c, n, mod, chname + "busy", 1.0);
    }
    kernel::Message msg;
    msg.kind = kRxEnd;
    msg.a = pack(mod, ch);
    msg.b = tr->id;
    const SimTime delay = td.end_rx > now ? td.end_rx - now : SimTime{};
    (void)c.schedule_self(delay, std::move(msg));
}

void Network::Impl::rx_end(NodeIndex n, ModuleIndex m, std::uint32_t ch, std::uint64_t id, kernel::Context& c) {
    auto& ns = nodes[n];
    if (m >= ns.modules.size()) return;
    auto& ms = ns.modules[m];
    if (ch >= ms.rx.size()) return;
    auto& r = ms.rx[ch];
    auto it = std::find_if(r.active.begin(), r.active.end(), [id](const Reception& x) { return x.t->id == id; });
    if (it == r.active.end()) return;
    Reception rc = std::move(*it);
    r.active.erase(it);
    const SimTime now = c.now();
    auto& td = rc.t->td;
    StageContext sc{now, &r.rng, &rc.t->pk, &modulations};
    const std::string chname = "channel [" + std::to_string(ch) + "] " + std::string(to_string(ms.kind)) + " receiver.";

    switch (ms.kind) {
        case LinkKind::PointToPoint: {
            if (td.link == kNone) break;
            const auto& pipe = ptp_pipeline(td.link);
            pipe.error(td, sc);
            pipe.ecc(td, sc);
            break;
        }
        case LinkKind::Bus: {
            if (td.link == kNone) break;
            const auto& pipe = bus_pipeline(td.link);
            pipe.error(td, sc);
            pipe.ecc(td, sc);
            break;
        }
        case LinkKind::Radio: {
            const auto& pipe = radio_pipeline(ms);
            if (td.match == MatchStatus::Valid) {
                close_segment(n, m, r, rc, now);
                pipe.ecc(td, sc);
            } else {
                td.accept = false;
            }
            for (auto& a : r.active) close_segment(n, m, r, a, now);
            recompute_noise(r);
            break;
        }
    }

    const bool valid = ms.kind != LinkKind::Radio || td.match == MatchStatus::Valid;
    if (valid) {
        ++r.info.packets_received;
        r.info.bit_errors += static_cast<std::uint64_t>(std::max<std::int64_t>(td.num_errors, 0));
        const double ber = td.size_bits ? static_cast<double>(td.num_errors) / static_cast<double>(td.size_bits) : 0.0;
        rec(r.st.thr_bits, now, static_cast<double>(td.size_bits));
        rec(r.st.thr_pkts, now, 1.0);
        rec(r.st.ber, now, ber);
        rec(r.st.bit_errors, now, static_cast<double>(td.num_errors));
        rec(r.st.loss, now, td.accept ? 0.0 : 1.0);
        rec(r.st.coll, now, td.num_colls > 0 ? 1.0 : 0.0);
        if (r.lst) {
            rec(r.lst->ber, now, ber);
            rec(r.lst->bit_errors, now, static_cast<double>(td.num_errors));
            rec(r.lst->loss, now, td.accept ? 0.0 : 1.0);
            rec(r.lst->coll, now, td.num_colls > 0 ? 1.0 : 0.0);
        }
        if (td.accept) ++r.info.packets_accepted; else ++r.info.packets_rejected;
    }

    if (r.active.empty()) {
        rec(r.st.busy, now, 0.0);
        rec(r.st.util, now, 0.0);
        stat_write(&c, n, m, chname + "busy", 0.0);
        if (ms.kind == LinkKind::Bus) stat_write(&c, n, m, chname + "collision status", 0.0);
    }

    if (!valid) {
        if (tracing) trace(n, now, "rx end noise " + ms.name + "[" + std::to_string(ch) + "]", rc.t->pk.id());
        return;
    }
    if (!td.accept) {
        if (tracing) trace(n, now, "rx reject " + ms.name + "[" + std::to_string(ch) + "] errors=" + std::to_string(td.num_errors) +
                          " colls=" + std::to_string(td.num_colls),
              rc.t->pk.id());
        return;
    }
    if (tracing) trace(n, now, "rx accept " + ms.name + "[" + std::to_string(ch) + "] errors=" + std::to_string(td.num_errors), rc.t->pk.id());
    auto out = ms.out_streams.find(ch);
    if (out == ms.out_streams.end()) return;  // no stream leaving this channel: packet discarded
    auto box = std::make_shared<PacketBox>();
    box->pk = std::move(rc.t->pk);
    kernel::Message msg;
    msg.kind = kStream;
    msg.a = pack(out->second.first, out->second.second);
    msg.payload = std::shared_ptr<const void>(std::move(box));
    (void)c.schedule_self(SimTime{}, std::move(msg));
}

// ---- statistic registration ----------------------------------------------------------------------

void Network::Impl::register_statistics() {
    // Links.
    for (auto& l : links) {
        const std::string k(to_string(l.kind));
        auto reg_dir = [&](LinkDirStats& d, const std::string& sfx) {
            d.thr_bits = &stats.add(l.name, k + ".throughput (bits/sec)" + sfx, StatKind::SumPerTime);
            d.thr_pkts = &stats.add(l.name, k + ".throughput (packets/sec)" + sfx, StatKind::SumPerTime);
            d.util = &stats.add(l.name, k + ".utilization" + sfx, StatKind::TimeAverage);
            d.qdelay = &stats.add(l.name, k + ".queuing delay (sec)" + sfx, StatKind::Sample);
            d.ber = &stats.add(l.name, "low-level " + k + ".bit error rate" + sfx, StatKind::Sample);
            d.bit_errors = &stats.add(l.name, "low-level " + k + ".bit errors per packet" + sfx, StatKind::Sample);
            d.loss = &stats.add(l.name, "low-level " + k + ".packet loss ratio" + sfx, StatKind::Sample);
            d.busy = &stats.add(l.name, "low-level " + k + ".busy" + sfx, StatKind::TimeAverage);
            if (l.kind == LinkKind::Bus) d.coll = &stats.add(l.name, "low-level bus.collision status", StatKind::Sample);
        };
        if (l.kind == LinkKind::PointToPoint) {
            reg_dir(l.dir_stats[0], dir_suffix(l.duplex, 0));
            if (l.duplex) reg_dir(l.dir_stats[1], dir_suffix(l.duplex, 1));
        } else if (l.kind == LinkKind::Bus) {
            reg_dir(l.dir_stats[0], "");
        }
    }
    // Channels.
    for (NodeIndex n = 0; n < nodes.size(); ++n) {
        auto& ns = nodes[n];
        for (ModuleIndex m = 0; m < ns.modules.size(); ++m) {
            auto& ms = ns.modules[m];
            const std::string k(to_string(ms.kind));
            for (std::uint32_t ch = 0; ch < ms.tx.size(); ++ch) {
                auto& t = ms.tx[ch];
                const std::string o = channel_owner(n, m, ch);
                const std::string p = k + " transmitter.";
                t.st.busy = &stats.add(o, p + "busy", StatKind::TimeAverage);
                t.st.thr_bits = &stats.add(o, p + "throughput (bits/sec)", StatKind::SumPerTime);
                t.st.thr_pkts = &stats.add(o, p + "throughput (packets/sec)", StatKind::SumPerTime);
                t.st.util = &stats.add(o, p + "utilization", StatKind::TimeAverage);
                t.st.qsize_bits = &stats.add(o, p + "queue size (bits)", StatKind::TimeAverage);
                t.st.qsize_pkts = &stats.add(o, p + "queue size (packets)", StatKind::TimeAverage);
                t.st.qdelay = &stats.add(o, p + "queuing delay (sec)", StatKind::Sample);
                if (ms.kind == LinkKind::Radio) {
                    t.st.closure_n = &stats.add(o, p + "# of receiver channels passing closure stage", StatKind::Sample);
                    t.st.closure_pct = &stats.add(o, p + "% of receiver channels passing closure stage", StatKind::Sample);
                    t.st.valid_n = &stats.add(o, p + "# of receiver channels marked \"valid\" by channel match stage", StatKind::Sample);
                    t.st.valid_pct = &stats.add(o, p + "% of receiver channels marked \"valid\" by channel match stage", StatKind::Sample);
                    t.st.noise_n = &stats.add(o, p + "# of receiver channels marked \"noise\" by channel match stage", StatKind::Sample);
                    t.st.noise_pct = &stats.add(o, p + "% of receiver channels marked \"noise\" by channel match stage", StatKind::Sample);
                    t.st.ignore_n = &stats.add(o, p + "# of receiver channels marked \"ignore\" by channel match stage", StatKind::Sample);
                    t.st.ignore_pct = &stats.add(o, p + "% of receiver channels marked \"ignore\" by channel match stage", StatKind::Sample);
                }
                if (t.info.link != kNone) t.lst = &links[t.info.link].dir_stats[ms.kind == LinkKind::PointToPoint ? t.dir : 0];
            }
            for (std::uint32_t ch = 0; ch < ms.rx.size(); ++ch) {
                auto& r = ms.rx[ch];
                const std::string o = channel_owner(n, m, ch);
                const std::string p = k + " receiver.";
                r.st.busy = &stats.add(o, p + "busy", StatKind::TimeAverage);
                r.st.thr_bits = &stats.add(o, p + "throughput (bits/sec)", StatKind::SumPerTime);
                r.st.thr_pkts = &stats.add(o, p + "throughput (packets/sec)", StatKind::SumPerTime);
                r.st.util = &stats.add(o, p + "utilization", StatKind::TimeAverage);
                r.st.ber = &stats.add(o, p + "bit error rate", StatKind::Sample);
                r.st.bit_errors = &stats.add(o, p + "bit errors per packet", StatKind::Sample);
                r.st.loss = &stats.add(o, p + "packet loss ratio", StatKind::Sample);
                if (ms.kind == LinkKind::Bus) r.st.coll = &stats.add(o, p + "collision status", StatKind::Sample);
                if (ms.kind == LinkKind::Radio) {
                    r.st.power = &stats.add(o, p + "received power (W)", StatKind::Sample);
                    r.st.snr = &stats.add(o, p + "signal/noise ratio (dB)", StatKind::Sample);
                }
                if (r.info.link != kNone) {
                    unsigned dir = 0;
                    if (ms.kind == LinkKind::PointToPoint) {
                        const auto& l = links[r.info.link];
                        dir = (l.b.node == n && l.b.rx == m) ? 0 : 1;
                    }
                    r.lst = &links[r.info.link].dir_stats[dir];
                }
            }
        }
    }
}

// ---- ModuleSetup / ModuleContext -----------------------------------------------------------------

Statistic& ModuleSetup::stat(std::string name, StatKind kind) {
    auto& impl = *net_->impl_;
    auto& ms = impl.nodes[node_].modules[module_];
    Statistic& s = impl.stats.add(impl.nodes[node_].name + "." + ms.name, name, kind);
    ms.local_stats[std::move(name)] = &s;
    return s;
}
const std::string& ModuleSetup::node_name() const { return net_->impl_->nodes[node_].name; }
const std::string& ModuleSetup::module_name() const { return net_->impl_->nodes[node_].modules[module_].name; }
NodeIndex ModuleSetup::node() const { return node_; }
ModuleIndex ModuleSetup::module() const { return module_; }

SimTime ModuleContext::now() const { return kctx_ ? kctx_->now() : net_->impl_->run_end; }
const std::string& ModuleContext::node_name() const { return net_->impl_->nodes[node_].name; }
const std::string& ModuleContext::module_name() const { return net_->impl_->nodes[node_].modules[module_].name; }
packet::PacketIdGenerator& ModuleContext::ids() { return net_->impl_->nodes[node_].ids; }
rng::Rng& ModuleContext::rng() { return net_->impl_->nodes[node_].rng; }
Position ModuleContext::position() const { return net_->impl_->position(node_, now()); }

Result<void> ModuleContext::send(unsigned out_stream, packet::Packet pk) {
    if (!kctx_) return fail(Errc::Kernel, "send outside the simulation run");
    auto& ms = net_->impl_->nodes[node_].modules[module_];
    auto it = ms.out_streams.find(out_stream);
    if (it == ms.out_streams.end()) return fail(Errc::Topology, "no output stream " + std::to_string(out_stream) + " on " + ms.name);
    if (!pk.valid()) return fail(Errc::InvalidArgument, "empty packet");
    auto box = std::make_shared<PacketBox>();
    box->pk = std::move(pk);
    kernel::Message msg;
    msg.kind = kStream;
    msg.a = pack(it->second.first, it->second.second);
    msg.payload = std::shared_ptr<const void>(std::move(box));
    auto r = kctx_->schedule_self(SimTime{}, std::move(msg));
    if (!r) return fail(Errc::Kernel, std::string(kernel::to_string(r.error())));
    return {};
}

kernel::EventHandle ModuleContext::schedule_self(SimTime delay, std::uint32_t code, std::uint64_t arg) {
    if (!kctx_) return {};
    kernel::Message msg;
    msg.kind = kSelf;
    msg.a = pack(module_, code);
    msg.b = arg;
    auto r = kctx_->schedule_self(delay, std::move(msg));
    return r ? *r : kernel::EventHandle{};
}

bool ModuleContext::cancel(kernel::EventHandle h) { return kctx_ ? kctx_->cancel(h) : false; }

void ModuleContext::stat_write(std::string_view local_stat, double value) {
    net_->impl_->stat_write(kctx_, node_, module_, local_stat, value);
}

// ---- Network: construction -----------------------------------------------------------------------

Network::Network(std::uint64_t seed) : impl_(std::make_unique<Impl>()) { impl_->seed = seed; }
Network::~Network() = default;

NodeIndex Network::add_node(std::string name, Position pos, Trajectory trajectory) {
    auto& I = *impl_;
    const auto idx = static_cast<NodeIndex>(I.nodes.size());
    NodeState ns;
    ns.name = std::move(name);
    ns.pos = pos;
    ns.traj = std::move(trajectory);
    ns.ids = packet::PacketIdGenerator(static_cast<std::uint16_t>(idx & 0xFFFFu));
    ns.rng = rng::Rng(I.seed, 0, idx);
    I.nodes.push_back(std::move(ns));
    return idx;
}

namespace {
Result<ModuleIndex> add_module_common(std::vector<NodeState>& nodes, NodeIndex n, ModuleState ms, bool attached) {
    if (attached) return fail(Errc::InvalidArgument, "network already attached");
    if (n >= nodes.size()) return fail(Errc::UnknownName, "no such node");
    for (const auto& m : nodes[n].modules)
        if (m.name == ms.name) return fail(Errc::Duplicate, "module '" + ms.name + "' already exists in node " + nodes[n].name);
    nodes[n].modules.push_back(std::move(ms));
    return static_cast<ModuleIndex>(nodes[n].modules.size() - 1);
}
}  // namespace

Result<ModuleIndex> Network::add_processor(NodeIndex n, std::string name, std::unique_ptr<ProcessBehaviour> b) {
    ModuleState ms;
    ms.name = std::move(name);
    ms.type = ModuleType::Processor;
    ms.proc = std::move(b);
    return add_module_common(impl_->nodes, n, std::move(ms), impl_->attached);
}

Result<ModuleIndex> Network::add_transmitter(NodeIndex n, std::string name, LinkKind kind, std::vector<TxChannelAttrs> channels) {
    if (channels.empty()) return fail(Errc::InvalidArgument, "transmitter needs at least one channel");
    ModuleState ms;
    ms.name = std::move(name);
    ms.type = ModuleType::Transmitter;
    ms.kind = kind;
    for (auto& ca : channels) {
        TxChannel t;
        t.info.attrs = std::move(ca);
        ms.tx.push_back(std::move(t));
    }
    return add_module_common(impl_->nodes, n, std::move(ms), impl_->attached);
}

Result<ModuleIndex> Network::add_receiver(NodeIndex n, std::string name, LinkKind kind, std::vector<RxChannelAttrs> channels) {
    if (channels.empty()) return fail(Errc::InvalidArgument, "receiver needs at least one channel");
    ModuleState ms;
    ms.name = std::move(name);
    ms.type = ModuleType::Receiver;
    ms.kind = kind;
    for (auto& ca : channels) {
        RxChannel r;
        r.info.attrs = std::move(ca);
        ms.rx.push_back(std::move(r));
    }
    auto res = add_module_common(impl_->nodes, n, std::move(ms), impl_->attached);
    if (!res) return res;
    // Receiver-channel random streams depend only on (seed, node, module, channel): identical for any partitioning.
    auto& mod = impl_->nodes[n].modules[*res];
    for (std::uint32_t ch = 0; ch < mod.rx.size(); ++ch)
        mod.rx[ch].rng = rng::Rng(impl_->seed, 1, (static_cast<std::uint64_t>(n) << 32) | (static_cast<std::uint64_t>(*res) << 16) | ch);
    return res;
}

Result<void> Network::add_stream(NodeIndex n, StreamSpec s) {
    auto& I = *impl_;
    if (I.attached) return fail(Errc::InvalidArgument, "network already attached");
    if (n >= I.nodes.size()) return fail(Errc::UnknownName, "no such node");
    auto& ns = I.nodes[n];
    if (s.src >= ns.modules.size() || s.dst >= ns.modules.size()) return fail(Errc::UnknownName, "stream endpoint module does not exist");
    auto& src = ns.modules[s.src];
    auto& dst = ns.modules[s.dst];
    if (src.type == ModuleType::Transmitter) return fail(Errc::Topology, "a stream cannot leave a transmitter");
    if (dst.type == ModuleType::Receiver) return fail(Errc::Topology, "a stream cannot enter a receiver");
    if (src.type == ModuleType::Receiver && s.src_index >= src.rx.size()) return fail(Errc::Topology, "receiver stream index exceeds channel count");
    if (dst.type == ModuleType::Transmitter && s.dst_index >= dst.tx.size()) return fail(Errc::Topology, "transmitter stream index exceeds channel count");
    if (src.out_streams.count(s.src_index)) return fail(Errc::Duplicate, "output stream " + std::to_string(s.src_index) + " of " + src.name + " already connected");
    src.out_streams[s.src_index] = {s.dst, s.dst_index};
    return {};
}

Result<void> Network::add_statwire(NodeIndex n, StatWireSpec w) {
    auto& I = *impl_;
    if (I.attached) return fail(Errc::InvalidArgument, "network already attached");
    if (n >= I.nodes.size()) return fail(Errc::UnknownName, "no such node");
    auto& ns = I.nodes[n];
    if (w.src >= ns.modules.size() || w.dst >= ns.modules.size()) return fail(Errc::UnknownName, "statwire endpoint module does not exist");
    if (ns.modules[w.dst].type != ModuleType::Processor) return fail(Errc::Topology, "a statwire must end in a processor");
    if (w.dst_index == kAutoWireIndex) {
        unsigned k = 0;
        for (const auto& x : ns.wires)
            if (x.dst == w.dst) ++k;
        w.dst_index = k;
    }
    ns.modules[w.src].wires_by_stat[w.src_stat].push_back(ns.wires.size());
    ns.wires.push_back(std::move(w));
    return {};
}

namespace {
Result<void> check_tx(const std::vector<NodeState>& nodes, NodeIndex n, ModuleIndex m, LinkKind kind, const char* what) {
    if (n >= nodes.size()) return fail(Errc::UnknownName, std::string(what) + ": no such node");
    if (m >= nodes[n].modules.size()) return fail(Errc::UnknownName, std::string(what) + ": no such module");
    const auto& ms = nodes[n].modules[m];
    if (ms.type != ModuleType::Transmitter) return fail(Errc::Topology, std::string(what) + ": '" + ms.name + "' is not a transmitter");
    if (ms.kind != kind) return fail(Errc::Topology, std::string(what) + ": '" + ms.name + "' is not a " + std::string(to_string(kind)) + " transmitter");
    for (const auto& t : ms.tx)
        if (t.info.link != kNone) return fail(Errc::Topology, std::string(what) + ": '" + ms.name + "' is already connected");
    return {};
}
Result<void> check_rx(const std::vector<NodeState>& nodes, NodeIndex n, ModuleIndex m, LinkKind kind, const char* what) {
    if (n >= nodes.size()) return fail(Errc::UnknownName, std::string(what) + ": no such node");
    if (m >= nodes[n].modules.size()) return fail(Errc::UnknownName, std::string(what) + ": no such module");
    const auto& ms = nodes[n].modules[m];
    if (ms.type != ModuleType::Receiver) return fail(Errc::Topology, std::string(what) + ": '" + ms.name + "' is not a receiver");
    if (ms.kind != kind) return fail(Errc::Topology, std::string(what) + ": '" + ms.name + "' is not a " + std::string(to_string(kind)) + " receiver");
    for (const auto& r : ms.rx)
        if (r.info.link != kNone) return fail(Errc::Topology, std::string(what) + ": '" + ms.name + "' is already connected");
    return {};
}
}  // namespace

Result<LinkIndex> Network::add_ptp_link(std::string name, Endpoint a, Endpoint b, LinkAttrs attrs, bool duplex) {
    auto& I = *impl_;
    if (I.attached) return fail(Errc::InvalidArgument, "network already attached");
    for (const auto& l : I.links)
        if (l.name == name) return fail(Errc::Duplicate, "link '" + name + "' already exists");
    if (a.node == b.node) return fail(Errc::Topology, "link endpoints must be different nodes");
    if (auto r = check_tx(I.nodes, a.node, a.tx, LinkKind::PointToPoint, "endpoint a"); !r) return std::unexpected(r.error());
    if (auto r = check_rx(I.nodes, b.node, b.rx, LinkKind::PointToPoint, "endpoint b"); !r) return std::unexpected(r.error());
    if (duplex) {
        if (auto r = check_tx(I.nodes, b.node, b.tx, LinkKind::PointToPoint, "endpoint b"); !r) return std::unexpected(r.error());
        if (auto r = check_rx(I.nodes, a.node, a.rx, LinkKind::PointToPoint, "endpoint a"); !r) return std::unexpected(r.error());
    }
    const auto& atx = I.nodes[a.node].modules[a.tx];
    const auto& brx = I.nodes[b.node].modules[b.rx];
    if (atx.tx.size() != brx.rx.size()) return fail(Errc::Topology, "channel count mismatch between " + atx.name + " and " + brx.name);
    if (duplex) {
        const auto& btx = I.nodes[b.node].modules[b.tx];
        const auto& arx = I.nodes[a.node].modules[a.rx];
        if (btx.tx.size() != arx.rx.size()) return fail(Errc::Topology, "channel count mismatch between " + btx.name + " and " + arx.name);
    }
    if (attrs.ber < 0.0 || attrs.ber > 1.0) return fail(Errc::InvalidArgument, "ber must be in [0,1]");
    if (attrs.delay.ps() < 0) return fail(Errc::InvalidArgument, "delay must be >= 0");

    const auto idx = static_cast<LinkIndex>(I.links.size());
    LinkState ls;
    ls.name = std::move(name);
    ls.kind = LinkKind::PointToPoint;
    ls.attrs = std::move(attrs);
    ls.a = a;
    ls.b = b;
    ls.duplex = duplex;
    I.links.push_back(std::move(ls));

    auto wire = [&](Endpoint from, Endpoint to, unsigned dir) {
        auto& tx = I.nodes[from.node].modules[from.tx];
        auto& rx = I.nodes[to.node].modules[to.rx];
        for (std::uint32_t ch = 0; ch < tx.tx.size(); ++ch) {
            tx.tx[ch].info.link = idx;
            tx.tx[ch].dir = dir;
            tx.tx[ch].peer = ChannelRef{to.node, to.rx, ch};
            rx.rx[ch].info.link = idx;
        }
    };
    wire(a, b, 0);
    if (duplex) wire(b, a, 1);
    return idx;
}

Result<LinkIndex> Network::add_bus(std::string name, LinkAttrs attrs) {
    auto& I = *impl_;
    if (I.attached) return fail(Errc::InvalidArgument, "network already attached");
    for (const auto& l : I.links)
        if (l.name == name) return fail(Errc::Duplicate, "link '" + name + "' already exists");
    if (attrs.ber < 0.0 || attrs.ber > 1.0) return fail(Errc::InvalidArgument, "ber must be in [0,1]");
    if (attrs.bus_delay_s_per_m < 0.0) return fail(Errc::InvalidArgument, "bus delay must be >= 0");
    LinkState ls;
    ls.name = std::move(name);
    ls.kind = LinkKind::Bus;
    ls.attrs = std::move(attrs);
    ls.duplex = false;
    I.links.push_back(std::move(ls));
    return static_cast<LinkIndex>(I.links.size() - 1);
}

Result<void> Network::add_bus_tap(LinkIndex bus, Endpoint tap) {
    auto& I = *impl_;
    if (I.attached) return fail(Errc::InvalidArgument, "network already attached");
    if (bus >= I.links.size() || I.links[bus].kind != LinkKind::Bus) return fail(Errc::UnknownName, "no such bus");
    if (tap.node >= I.nodes.size()) return fail(Errc::UnknownName, "tap: no such node");
    if (tap.tx == kNone && tap.rx == kNone) return fail(Errc::Topology, "tap needs a transmitter or a receiver");
    for (const auto& t : I.links[bus].taps)
        if (t.node == tap.node) return fail(Errc::Duplicate, "node already tapped on this bus");
    if (tap.tx != kNone)
        if (auto r = check_tx(I.nodes, tap.node, tap.tx, LinkKind::Bus, "tap"); !r) return r;
    if (tap.rx != kNone)
        if (auto r = check_rx(I.nodes, tap.node, tap.rx, LinkKind::Bus, "tap"); !r) return r;
    if (tap.tx != kNone)
        for (auto& t : I.nodes[tap.node].modules[tap.tx].tx) t.info.link = bus;
    if (tap.rx != kNone)
        for (auto& r : I.nodes[tap.node].modules[tap.rx].rx) r.info.link = bus;
    I.links[bus].taps.push_back(tap);
    return {};
}

void Network::set_ptp_pipeline(LinkIndex l, PtpPipeline p) {
    if (l < impl_->links.size()) impl_->links[l].ptp = std::make_shared<PtpPipeline>(std::move(p));
}
void Network::set_bus_pipeline(LinkIndex l, BusPipeline p) {
    if (l < impl_->links.size()) impl_->links[l].bus = std::make_shared<BusPipeline>(std::move(p));
}
void Network::set_radio_pipeline(RadioPipeline p) { impl_->radio_default = std::make_shared<RadioPipeline>(std::move(p)); }
Result<void> Network::set_module_radio_pipeline(NodeIndex n, ModuleIndex m, RadioPipeline p) {
    if (n >= impl_->nodes.size() || m >= impl_->nodes[n].modules.size()) return fail(Errc::UnknownName, "no such module");
    if (impl_->nodes[n].modules[m].kind != LinkKind::Radio) return fail(Errc::Topology, "module is not a radio transceiver");
    impl_->nodes[n].modules[m].radio = std::make_shared<RadioPipeline>(std::move(p));
    return {};
}
ModulationTable& Network::modulations() { return impl_->modulations; }
void Network::enable_trace(bool on) { impl_->tracing = on; }
void Network::request_vectors(std::string owner_pattern, std::string name_pattern) {
    if (impl_->attached) impl_->stats.enable_vectors(owner_pattern, name_pattern, true);
    impl_->vector_requests.emplace_back(std::move(owner_pattern), std::move(name_pattern));
}

// ---- lookups --------------------------------------------------------------------------------------

std::size_t Network::node_count() const { return impl_->nodes.size(); }
const std::string& Network::node_name(NodeIndex n) const { return impl_->nodes.at(n).name; }
std::optional<NodeIndex> Network::find_node(std::string_view name) const {
    for (NodeIndex i = 0; i < impl_->nodes.size(); ++i)
        if (impl_->nodes[i].name == name) return i;
    return std::nullopt;
}
std::size_t Network::module_count(NodeIndex n) const { return impl_->nodes.at(n).modules.size(); }
const std::string& Network::module_name(NodeIndex n, ModuleIndex m) const { return impl_->nodes.at(n).modules.at(m).name; }
ModuleType Network::module_type(NodeIndex n, ModuleIndex m) const { return impl_->nodes.at(n).modules.at(m).type; }
LinkKind Network::module_kind(NodeIndex n, ModuleIndex m) const { return impl_->nodes.at(n).modules.at(m).kind; }
std::optional<ModuleIndex> Network::find_module(NodeIndex n, std::string_view name) const {
    if (n >= impl_->nodes.size()) return std::nullopt;
    const auto& mods = impl_->nodes[n].modules;
    for (ModuleIndex i = 0; i < mods.size(); ++i)
        if (mods[i].name == name) return i;
    return std::nullopt;
}
std::size_t Network::link_count() const { return impl_->links.size(); }
const std::string& Network::link_name(LinkIndex l) const { return impl_->links.at(l).name; }
LinkKind Network::link_kind(LinkIndex l) const { return impl_->links.at(l).kind; }
const LinkAttrs& Network::link_attrs(LinkIndex l) const { return impl_->links.at(l).attrs; }
std::optional<LinkIndex> Network::find_link(std::string_view name) const {
    for (LinkIndex i = 0; i < impl_->links.size(); ++i)
        if (impl_->links[i].name == name) return i;
    return std::nullopt;
}
Position Network::position(NodeIndex n, SimTime t) const { return impl_->position(n, t); }
const TxChannelInfo& Network::tx_channel(NodeIndex n, ModuleIndex m, std::uint32_t ch) const {
    return impl_->nodes.at(n).modules.at(m).tx.at(ch).info;
}
const RxChannelInfo& Network::rx_channel(NodeIndex n, ModuleIndex m, std::uint32_t ch) const {
    return impl_->nodes.at(n).modules.at(m).rx.at(ch).info;
}
std::uint32_t Network::channel_count(NodeIndex n, ModuleIndex m) const {
    const auto& ms = impl_->nodes.at(n).modules.at(m);
    return static_cast<std::uint32_t>(ms.type == ModuleType::Transmitter ? ms.tx.size() : ms.rx.size());
}
std::uint64_t Network::seed() const { return impl_->seed; }
StatRegistry& Network::stats() { return impl_->stats; }
const StatRegistry& Network::stats() const { return impl_->stats; }
SimTime Network::run_start() const { return impl_->run_start; }
SimTime Network::run_end() const { return impl_->run_end; }

std::vector<PartitionConstraint> Network::partition_constraints() const {
    const auto& I = *impl_;
    std::vector<PartitionConstraint> out;
    for (const auto& l : I.links) {
        if (l.kind == LinkKind::PointToPoint) {
            SimTime d;
            if (l.attrs.distance_based) {
                const bool mobile = !I.nodes[l.a.node].traj.empty() || !I.nodes[l.b.node].traj.empty();
                if (!mobile) {
                    const double speed = l.attrs.propagation_speed_mps > 0.0 ? l.attrs.propagation_speed_mps : kSpeedOfLight;
                    d = SimTime::from_seconds(distance(I.nodes[l.a.node].pos, I.nodes[l.b.node].pos) / speed);
                }
            } else {
                d = l.attrs.delay;
            }
            if (!l.ptp) {
                out.push_back(PartitionConstraint{l.a.node, l.b.node, d});
            } else {
                // Custom pipelines may compute any delay: keep both ends together.
                out.push_back(PartitionConstraint{l.a.node, l.b.node, SimTime{}});
            }
        } else if (l.kind == LinkKind::Bus) {
            for (std::size_t i = 1; i < l.taps.size(); ++i) out.push_back(PartitionConstraint{l.taps[i - 1].node, l.taps[i].node, SimTime{}});
        }
    }
    std::optional<NodeIndex> prev;
    for (NodeIndex n = 0; n < I.nodes.size(); ++n) {
        const bool radio = std::any_of(I.nodes[n].modules.begin(), I.nodes[n].modules.end(),
                                       [](const ModuleState& m) { return m.type != ModuleType::Processor && m.kind == LinkKind::Radio; });
        if (!radio) continue;
        if (prev) out.push_back(PartitionConstraint{*prev, n, SimTime{}});
        prev = n;
    }
    return out;
}

// ---- kernel binding ------------------------------------------------------------------------------

Result<void> Network::attach(kernel::Simulation& sim, std::span<const kernel::PartitionId> node_partition) {
    auto& I = *impl_;
    if (I.attached) return fail(Errc::InvalidArgument, "network already attached");
    if (node_partition.size() != I.nodes.size()) return fail(Errc::InvalidArgument, "node_partition size != node count");
    for (auto p : node_partition)
        if (p >= sim.partitions()) return fail(Errc::Kernel, "partition id out of range");
    const auto constraints = partition_constraints();
    for (const auto& c : constraints)
        if (c.min_delay.ps() <= 0 && node_partition[c.a] != node_partition[c.b])
            return fail(Errc::Kernel, "nodes " + I.nodes[c.a].name + " and " + I.nodes[c.b].name + " are joined by a zero-lookahead connection but placed in different partitions");

    I.partition.assign(node_partition.begin(), node_partition.end());
    for (NodeIndex n = 0; n < I.nodes.size(); ++n) {
        Network* self = this;
        auto r = sim.add_module(node_partition[n], [self, n](kernel::Context& c, const kernel::Message& m) { self->impl_->handle(*self, n, c, m); });
        if (!r) return fail(Errc::Kernel, std::string(kernel::to_string(r.error())));
        I.nodes[n].kid = *r;
    }
    for (const auto& c : constraints) {
        if (node_partition[c.a] == node_partition[c.b]) continue;
        if (auto r = sim.connect(I.nodes[c.a].kid, I.nodes[c.b].kid, c.min_delay); !r) return fail(Errc::Kernel, std::string(kernel::to_string(r.error())));
        if (auto r = sim.connect(I.nodes[c.b].kid, I.nodes[c.a].kid, c.min_delay); !r) return fail(Errc::Kernel, std::string(kernel::to_string(r.error())));
    }

    // Radio receiver groups: every radio receiver channel of the network, in (node, module, channel) order.
    std::vector<ChannelRef> all_rx;
    for (NodeIndex n = 0; n < I.nodes.size(); ++n)
        for (ModuleIndex m = 0; m < I.nodes[n].modules.size(); ++m) {
            const auto& ms = I.nodes[n].modules[m];
            if (ms.type == ModuleType::Receiver && ms.kind == LinkKind::Radio)
                for (std::uint32_t ch = 0; ch < ms.rx.size(); ++ch) all_rx.push_back(ChannelRef{n, m, ch});
        }
    for (NodeIndex n = 0; n < I.nodes.size(); ++n)
        for (ModuleIndex m = 0; m < I.nodes[n].modules.size(); ++m) {
            auto& ms = I.nodes[n].modules[m];
            if (ms.type != ModuleType::Transmitter || ms.kind != LinkKind::Radio) continue;
            const auto& pipe = I.radio_pipeline(ms);
            for (std::uint32_t ch = 0; ch < ms.tx.size(); ++ch) {
                auto& t = ms.tx[ch];
                t.rx_group = pipe.rxgroup ? pipe.rxgroup(ChannelRef{n, m, ch}, all_rx) : all_rx;
                std::sort(t.rx_group.begin(), t.rx_group.end());
            }
        }

    I.register_statistics();
    I.attached = true;
    for (NodeIndex n = 0; n < I.nodes.size(); ++n)
        for (ModuleIndex m = 0; m < I.nodes[n].modules.size(); ++m)
            if (I.nodes[n].modules[m].proc) {
                ModuleSetup s = make_setup(n, m);
                I.nodes[n].modules[m].proc->setup(s);
            }
    for (const auto& [o, nm] : I.vector_requests) I.stats.enable_vectors(o, nm, true);
    return {};
}

Result<void> Network::run(kernel::Simulation& sim, SimTime until) {
    auto& I = *impl_;
    if (!I.attached) return fail(Errc::InvalidArgument, "attach() first");
    I.run_start = sim.now();
    I.run_end = until;
    for (const auto& s : I.stats.all()) s->start(I.run_start);
    for (const auto& ns : I.nodes) {
        kernel::Message msg;
        msg.kind = kBegin;
        if (auto r = sim.post(ns.kid, I.run_start, std::move(msg)); !r) return fail(Errc::Kernel, std::string(kernel::to_string(r.error())));
    }
    if (auto r = sim.run_until(until); !r) return fail(Errc::Kernel, std::string(kernel::to_string(r.error())));
    for (NodeIndex n = 0; n < I.nodes.size(); ++n)
        for (ModuleIndex m = 0; m < I.nodes[n].modules.size(); ++m)
            if (I.nodes[n].modules[m].proc) {
                ModuleContext ctx = make_context(nullptr, n, m);
                I.nodes[n].modules[m].proc->end(ctx);
            }
    std::lock_guard<std::mutex> g(I.err_mutex);
    if (I.first_error) return std::unexpected(*I.first_error);
    return {};
}

Result<void> Network::write_results(results::RunWriter& w) const { return impl_->stats.write(w, impl_->run_start, impl_->run_end); }

const std::vector<TraceRecord>& Network::trace(NodeIndex n) const { return impl_->nodes.at(n).trace; }

std::vector<TraceRecord> Network::merged_trace() const {
    std::vector<TraceRecord> out;
    for (const auto& ns : impl_->nodes) out.insert(out.end(), ns.trace.begin(), ns.trace.end());
    std::sort(out.begin(), out.end(), [](const TraceRecord& x, const TraceRecord& y) {
        return std::tie(x.time, x.node, x.seq) < std::tie(y.time, y.node, y.seq);
    });
    return out;
}

}  // namespace netlab::netmodel
