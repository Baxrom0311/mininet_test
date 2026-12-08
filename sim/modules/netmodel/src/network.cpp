// Engine: binds the node/link/transceiver object model to the kernel (sim/docs/netmodel.md 2-7).
#include "netlab/netmodel/network.hpp"

#include <algorithm>
#include <cmath>
#include <deque>
#include <map>
#include <mutex>
#include <variant>

#include "netlab/netmodel/partition.hpp"

namespace netlab::netmodel {

std::string_view to_string(Medium m) noexcept {
    switch (m) {
        case Medium::PointToPoint: return "point-to-point";
        case Medium::Bus: return "bus";
        case Medium::Radio: return "radio";
    }
    return "?";
}

std::vector<std::string_view> transmitter_channel_statistics() {
    return {"busy", "overflows", "queue size (bits)", "queue size (packets)", "queuing delay (sec)",
            "throughput (bits/sec)", "throughput (packets/sec)", "utilization"};
}
std::vector<std::string_view> receiver_channel_statistics(Medium m) {
    std::vector<std::string_view> v{"bit error rate", "bit errors per packet", "busy", "packet loss ratio",
                                    "throughput (bits/sec)", "throughput (packets/sec)", "utilization"};
    if (m != Medium::PointToPoint) v.push_back("collision status");
    if (m == Medium::Radio) {
        v.push_back("received power (W)");
        v.push_back("signal/noise ratio (dB)");
    }
    return v;
}

namespace {

enum MsgKind : std::uint32_t { kBegin = 1, kStream, kSelf, kStat, kEndTx, kBeginRx, kEndRx };

using Record = std::variant<PtpRecord, BusRecord, RadioRecord>;

// Payloads travel as shared_ptr<const void>; exactly one handler consumes each, so the packet is
// moved out through `mutable` (the kernel delivers every event once, on one thread).
struct PacketBox {
    mutable packet::Packet pk;
};
struct StatBox {
    double value;
};
// A reception is identified by a per-transmission id (not the packet id: relays forward the same
// packet object, so one receiver channel may hold several arrivals with one packet id).
struct RxBox {
    mutable packet::Packet pk;
    mutable Record rec;
    std::uint64_t rx_id;
};
struct EndRxBox {
    std::uint64_t rx_id;
};

template <class T>
kernel::Message make_msg(std::uint32_t kind, std::uint64_t a, std::uint64_t b, T&& box) {
    kernel::Message m;
    m.kind = kind;
    m.a = a;
    m.b = b;
    m.payload = std::make_shared<const std::decay_t<T>>(std::forward<T>(box));
    return m;
}
kernel::Message make_msg(std::uint32_t kind, std::uint64_t a = 0, std::uint64_t b = 0) {
    kernel::Message m;
    m.kind = kind;
    m.a = a;
    m.b = b;
    return m;
}
template <class T>
const T& box_of(const kernel::Message& m) {
    return *static_cast<const T*>(m.payload.get());
}

std::string trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    return std::string(s);
}

bool formats_allow(const std::string& list, const packet::Packet& pk) {
    const std::string want = pk.format() ? pk.format()->name() : std::string();
    std::size_t pos = 0;
    while (pos <= list.size()) {
        const auto comma = list.find(',', pos);
        const std::string item = trim(std::string_view(list).substr(pos, comma == std::string::npos ? std::string::npos : comma - pos));
        if (want.empty()) {
            if (item == "unformatted") return true;
        } else if (item == "all formatted" || item == want) {
            return true;
        }
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    return false;
}

double secs(SimTime t) { return t.seconds(); }

}  // namespace

// ---- internal state -------------------------------------------------------------------------
struct StreamOut {
    ModuleIndex dst;
    std::uint32_t dst_index;
    SimTime delay;
};
struct WireOut {
    ModuleIndex dst;
    std::uint32_t dst_index;
    StatWireTriggers trig;
};
struct Queued {
    packet::Packet pk;
    SimTime inserted;
};
struct TxStats {
    StatIndex busy = kNoStat, overflows = kNoStat, qbits = kNoStat, qpkts = kNoStat, qdelay = kNoStat,
              thr_bits = kNoStat, thr_pkts = kNoStat, util = kNoStat;
};
struct RxStats {
    StatIndex ber = kNoStat, errs = kNoStat, busy = kNoStat, loss = kNoStat, thr_bits = kNoStat, thr_pkts = kNoStat,
              util = kNoStat, coll = kNoStat, power = kNoStat, snr = kNoStat;
};
struct PtpPeer {
    bool valid = false;
    NodeId rx_node = 0;
    ModuleIndex rx_module = 0;
    LinkId link = 0;
};
struct RadioTarget {
    NodeId node;
    ModuleIndex module;
    ChannelIndex channel;
};
struct TxChannel {
    TxChannelConfig cfg;
    RadioChannelAttrs attrs;  // radio (resolved at start)
    const ModulationTable* table = nullptr;
    std::deque<Queued> queue;
    std::uint64_t queued_bits = 0;
    bool busy = false;
    SimTime busy_since;
    double busy_ps = 0.0;
    std::uint64_t bits_sent = 0, pkts_sent = 0;
    TxStats st;
    std::vector<RadioTarget> group;
};
struct Arrival {
    packet::Packet pk;
    Record rec;
    std::uint64_t rx_id;
};
struct RxChannel {
    RxChannelConfig cfg;
    RadioChannelAttrs attrs;
    const ModulationTable* table = nullptr;
    std::vector<Arrival> arriving;
    RadioRxState state;
    rng::Rng rng;
    bool busy = false;
    SimTime busy_since;
    double busy_ps = 0.0;
    std::uint64_t bits_ok = 0, pkts_ok = 0;
    bool coll = false;
    RxStats st;
};
struct ModuleState {
    std::string name;
    ModuleKind kind = ModuleKind::Processor;
    Medium medium = Medium::PointToPoint;
    ProcessFn fn;
    TransmitterConfig txcfg;
    ReceiverConfig rxcfg;
    std::vector<TxChannel> tx;
    std::vector<RxChannel> rx;
    std::map<std::uint32_t, StreamOut> streams;
    std::map<StatIndex, std::vector<WireOut>> wires;
    std::vector<double> inputs;
    std::map<std::string, StatIndex> local_stats;
    std::vector<PtpPeer> ptp_peer;  // per channel
    std::optional<LinkId> bus;
    double tap_pos = 0.0;
    rng::Rng rng;
};
struct PtpLink {
    PtpLinkConfig cfg;
    SimTime delay;  // resolved
    struct Dir {
        NodeId tx_node;
        ModuleIndex tx;
        NodeId rx_node;
        ModuleIndex rx;
    };
    std::vector<Dir> dirs;
};
struct BusLink {
    BusConfig cfg;
    std::vector<TapConfig> taps;
};
struct LinkRef {
    Medium kind;
    std::size_t index;
};

struct NodeState {
    std::string name;
    Position pos;
    Trajectory traj;
    bool enabled = true;
    std::vector<ModuleState> modules;
    kernel::ModuleId kid = 0;
    kernel::PartitionId part = 0;
    NodeId id = 0;
    std::uint64_t tx_seq = 0;  // transmissions started by this node (reception ids)
    Network* net = nullptr;

    void handle(kernel::Context& ctx, const kernel::Message& m);
    void run_process(kernel::Context& ctx, ModuleState& m, const ProcessEvent& ev) {
        if (!m.fn) return;
        ProcessContext pc(*net, *this, m, ctx);
        m.fn(pc, ev);
    }
    Position position(SimTime t) const noexcept { return traj.empty() ? pos : traj.at(t); }
};

struct Network::Impl {
    std::vector<std::unique_ptr<NodeState>> nodes;
    std::vector<PtpLink> ptp;
    std::vector<BusLink> buses;
    std::vector<LinkRef> links;
    std::vector<std::pair<NodeId, NodeId>> extra_zero;  // radio co-location pairs
    ModulationRegistry mods = ModulationRegistry::builtin();
    double radio_min_distance = 0.0;
    Statistics stats;
    std::unique_ptr<kernel::Simulation> sim;
    std::vector<kernel::PartitionId> assignment;
    std::vector<packet::PacketIdGenerator> ids;  // per node (stream = node id): ids do not depend on partitioning
    std::uint64_t seed = 0;
    bool started = false;
    std::mutex err_mu;
    std::optional<Error> first_error;

    void fail(std::string msg) {
        std::lock_guard<std::mutex> g(err_mu);
        if (!first_error) first_error = Error{std::move(msg)};
    }
    std::vector<NodeId> radio_nodes() const {
        std::vector<NodeId> out;
        for (const auto& n : nodes)
            for (const auto& m : n->modules)
                if ((m.kind == ModuleKind::Transmitter || m.kind == ModuleKind::Receiver) && m.medium == Medium::Radio) {
                    out.push_back(n->id);
                    break;
                }
        return out;
    }
};

// ---- engine helpers (free functions over NodeState) ------------------------------------------
namespace {

void record(NodeState& n, StatIndex idx, SimTime t, double v, ModuleState& m, kernel::Context& ctx) {
    if (idx == kNoStat) return;
    n.net->stats().record(n.part, idx, t, v);
    auto it = m.wires.find(idx);
    if (it == m.wires.end()) return;
    for (const auto& w : it->second) {
        auto r = ctx.schedule_self(SimTime{}, make_msg(kStat, w.dst, w.dst_index, StatBox{v}));
        if (!r) n.net->impl_->fail(std::string("statwire delivery: ") + std::string(kernel::to_string(r.error())));
    }
}

void deliver_stream(NodeState& n, kernel::Context& ctx, ModuleState& src, std::uint32_t out, packet::Packet pk, SimTime extra) {
    auto it = src.streams.find(out);
    if (it == src.streams.end()) return;  // unconnected output: packet dropped
    const StreamOut& s = it->second;
    auto r = ctx.schedule_self(s.delay + extra, make_msg(kStream, s.dst, s.dst_index, PacketBox{std::move(pk)}));
    if (!r) n.net->impl_->fail(std::string("stream delivery: ") + std::string(kernel::to_string(r.error())));
}


void tx_start(NodeState& n, kernel::Context& ctx, ModuleIndex mi, ChannelIndex ci);

void tx_enqueue(NodeState& n, kernel::Context& ctx, ModuleIndex mi, ChannelIndex ci, packet::Packet pk) {
    ModuleState& m = n.modules[mi];
    if (ci >= m.tx.size()) return;
    TxChannel& ch = m.tx[ci];
    const SimTime now = ctx.now();
    const std::uint64_t bits = pk.size_bits();
    const double npk = static_cast<double>(ch.queue.size()) + 1.0;  // the packet in service stays queued
    const double nbits = static_cast<double>(ch.queued_bits + bits);
    if (npk > ch.cfg.pk_capacity || nbits > ch.cfg.bit_capacity) {
        const double ov = std::isnan(n.net->stats().current(ch.st.overflows)) ? 0.0 : n.net->stats().current(ch.st.overflows);
        record(n, ch.st.overflows, now, ov + 1.0, m, ctx);
        return;
    }
    ch.queue.push_back(Queued{std::move(pk), now});
    ch.queued_bits += bits;
    record(n, ch.st.qbits, now, static_cast<double>(ch.queued_bits), m, ctx);
    record(n, ch.st.qpkts, now, npk, m, ctx);
    if (!ch.busy) tx_start(n, ctx, mi, ci);
}

void send_rx(NodeState& n, kernel::Context& ctx, NodeState& rx, ModuleIndex rx_mod, ChannelIndex ch, SimTime begin_delay,
             SimTime end_delay, packet::Packet pk, Record rec, std::uint64_t rx_id) {
    if (end_delay < begin_delay) end_delay = begin_delay;
    auto r1 = ctx.send(rx.kid, begin_delay, make_msg(kBeginRx, rx_mod, ch, RxBox{std::move(pk), std::move(rec), rx_id}));
    if (!r1) {
        n.net->impl_->fail(std::string("reception scheduling: ") + std::string(kernel::to_string(r1.error())));
        return;
    }
    auto r2 = ctx.send(rx.kid, end_delay, make_msg(kEndRx, rx_mod, ch, EndRxBox{rx_id}));
    if (!r2) n.net->impl_->fail(std::string("reception scheduling: ") + std::string(kernel::to_string(r2.error())));
}

void tx_start(NodeState& n, kernel::Context& ctx, ModuleIndex mi, ChannelIndex ci) {
    ModuleState& m = n.modules[mi];
    TxChannel& ch = m.tx[ci];
    Network::Impl& impl = *n.net->impl_;
    const SimTime now = ctx.now();
    // Link consistency: unsupported formats are discarded at the head of the queue.
    while (!ch.queue.empty() && !formats_allow(ch.cfg.packet_formats, ch.queue.front().pk)) {
        ch.queued_bits -= ch.queue.front().pk.size_bits();
        ch.queue.pop_front();
        record(n, ch.st.qbits, now, static_cast<double>(ch.queued_bits), m, ctx);
        record(n, ch.st.qpkts, now, static_cast<double>(ch.queue.size()), m, ctx);
    }
    if (ch.queue.empty()) return;
    Queued& q = ch.queue.front();
    const packet::Packet& pk = q.pk;
    const std::uint64_t size = pk.size_bits();
    const std::uint64_t pid = pk.id();
    // one reception id per transmission; every destination channel sees it at most once
    const std::uint64_t rx_id = (static_cast<std::uint64_t>(n.id) << 32) | (n.tx_seq++ & 0xFFFF'FFFFu);
    SimTime tx_delay;

    if (m.medium == Medium::PointToPoint) {
        const PtpPeer& peer = m.ptp_peer.size() > ci ? m.ptp_peer[ci] : PtpPeer{};
        PtpRecord rec;
        rec.tx_node = n.id;
        rec.tx_module = mi;
        rec.channel = ci;
        rec.packet_id = pid;
        rec.size_bits = size;
        rec.start_tx = now;
        rec.tx_data_rate = ch.cfg.data_rate_bps;
        const PtpPipeline* pl = nullptr;
        if (peer.valid) {
            const PtpLink& link = impl.ptp[impl.links[peer.link].index];
            pl = &link.cfg.pipeline;
            rec.rx_node = peer.rx_node;
            rec.rx_module = peer.rx_module;
            rec.link = peer.link;
            rec.link_delay = link.delay;
            rec.ber = link.cfg.ber;
            rec.ecc_threshold = impl.nodes[peer.rx_node]->modules[peer.rx_module].rxcfg.ecc_threshold;
        }
        if (pl && pl->txdel) pl->txdel(rec);
        tx_delay = rec.tx_delay;
        rec.end_tx = now + tx_delay;
        if (peer.valid) {
            if (pl->propdel) pl->propdel(rec);
            rec.start_rx = now + rec.prop_delay;
            rec.end_rx = rec.end_tx + rec.prop_delay;
            send_rx(n, ctx, *impl.nodes[peer.rx_node], peer.rx_module, ci, rec.prop_delay, tx_delay + rec.prop_delay, pk, rec, rx_id);
        }
    } else if (m.medium == Medium::Bus) {
        BusRecord base;
        base.tx_node = n.id;
        base.tx_module = mi;
        base.channel = ci;
        base.packet_id = pid;
        base.size_bits = size;
        base.start_tx = now;
        base.tx_data_rate = ch.cfg.data_rate_bps;
        const BusLink* bus = m.bus ? &impl.buses[impl.links[*m.bus].index] : nullptr;
        const BusPipeline* pl = bus ? &bus->cfg.pipeline : nullptr;
        if (bus) {
            base.link = *m.bus;
            base.unit_delay_s_per_m = bus->cfg.delay_s_per_m;
            base.ber = bus->cfg.ber;
        }
        if (pl && pl->txdel) pl->txdel(base);
        tx_delay = base.tx_delay;
        base.end_tx = now + tx_delay;
        if (bus) {
            for (const TapConfig& tap : bus->taps) {
                if (!tap.rx) continue;
                NodeState& rxn = *impl.nodes[tap.node];
                ModuleState& rxm = rxn.modules[*tap.rx];
                if (ci >= rxm.rx.size()) continue;
                BusRecord rec = base;
                rec.rx_node = tap.node;
                rec.rx_module = *tap.rx;
                rec.distance_m = std::fabs(tap.position_m - m.tap_pos);
                rec.ecc_threshold = rxm.rxcfg.ecc_threshold;
                if (pl->closure) pl->closure(rec);
                if (!rec.closure) continue;
                if (pl->propdel) pl->propdel(rec);
                rec.start_rx = now + rec.prop_delay;
                rec.end_rx = rec.end_tx + rec.prop_delay;
                send_rx(n, ctx, rxn, *tap.rx, ci, rec.prop_delay, tx_delay + rec.prop_delay, pk, rec, rx_id);
            }
        }
    } else {  // radio
        const RadioTxPipeline& pl = m.txcfg.radio;
        RadioRecord base;
        base.tx_node = n.id;
        base.tx_module = mi;
        base.tx_channel = ci;
        base.packet_id = pid;
        base.size_bits = size;
        base.start_tx = now;
        base.tx = ch.attrs;
        base.tx_table = ch.table;
        if (pl.txdel) pl.txdel(base);
        tx_delay = base.tx_delay;
        base.end_tx = now + tx_delay;
        base.tx_pos_start = n.position(now);
        base.tx_pos_end = n.position(base.end_tx);
        for (const RadioTarget& t : ch.group) {
            NodeState& rxn = *impl.nodes[t.node];
            ModuleState& rxm = rxn.modules[t.module];
            if (t.channel >= rxm.rx.size()) continue;
            const RxChannel& rxc = rxm.rx[t.channel];
            RadioRecord rec = base;
            rec.rx_node = t.node;
            rec.rx_module = t.module;
            rec.rx_channel = t.channel;
            rec.rx = rxc.attrs;
            rec.rx_table = rxc.table;
            rec.processing_gain_db = rxc.attrs.processing_gain_db ? *rxc.attrs.processing_gain_db
                                     : (rxc.attrs.data_rate_bps > 0.0 ? 10.0 * std::log10(rxc.attrs.bandwidth_hz / rxc.attrs.data_rate_bps) : 0.0);
            rec.rx_pos_start = rxn.position(now);
            rec.rx_pos_end = rxn.position(base.end_tx);
            rec.start_dist = distance(rec.tx_pos_start, rec.rx_pos_start);
            rec.end_dist = distance(rec.tx_pos_end, rec.rx_pos_end);
            if (pl.closure) pl.closure(rec);
            if (!rec.closure) continue;
            if (pl.chanmatch) pl.chanmatch(rec);
            if (rec.match == MatchStatus::Ignore) continue;
            if (pl.tagain) pl.tagain(rec);
            if (pl.propdel) pl.propdel(rec);
            rec.start_rx = now + rec.start_propdel;
            rec.end_rx = rec.end_tx + rec.end_propdel;
            if (rec.end_rx < rec.start_rx) rec.end_rx = rec.start_rx;
            send_rx(n, ctx, rxn, t.module, t.channel, rec.start_propdel, tx_delay + rec.end_propdel, pk, rec, rx_id);
        }
    }

    ch.busy = true;
    ch.busy_since = now;
    record(n, ch.st.busy, now, 1.0, m, ctx);
    auto r = ctx.schedule_self(tx_delay, make_msg(kEndTx, mi, ci));
    if (!r) impl.fail(std::string("end of transmission: ") + std::string(kernel::to_string(r.error())));
}

void tx_complete(NodeState& n, kernel::Context& ctx, ModuleIndex mi, ChannelIndex ci) {
    ModuleState& m = n.modules[mi];
    TxChannel& ch = m.tx[ci];
    const SimTime now = ctx.now();
    if (ch.queue.empty()) return;
    Queued q = std::move(ch.queue.front());
    ch.queue.pop_front();
    const std::uint64_t bits = q.pk.size_bits();
    ch.queued_bits -= bits;
    ch.bits_sent += bits;
    ch.pkts_sent += 1;
    ch.busy = false;
    ch.busy_ps += static_cast<double>((now - ch.busy_since).ps());
    const double t = secs(now);
    record(n, ch.st.qbits, now, static_cast<double>(ch.queued_bits), m, ctx);
    record(n, ch.st.thr_bits, now, t > 0 ? static_cast<double>(ch.bits_sent) / t : 0.0, m, ctx);
    record(n, ch.st.busy, now, 0.0, m, ctx);
    record(n, ch.st.qdelay, now, secs(now - q.inserted), m, ctx);
    record(n, ch.st.qpkts, now, static_cast<double>(ch.queue.size()), m, ctx);
    record(n, ch.st.thr_pkts, now, t > 0 ? static_cast<double>(ch.pkts_sent) / t : 0.0, m, ctx);
    record(n, ch.st.util, now, now.ps() > 0 ? 100.0 * ch.busy_ps / static_cast<double>(now.ps()) : 0.0, m, ctx);
    if (!ch.queue.empty()) tx_start(n, ctx, mi, ci);
}

void rx_set_busy(NodeState& n, kernel::Context& ctx, ModuleState& m, RxChannel& ch, bool busy) {
    const SimTime now = ctx.now();
    if (busy && !ch.busy) {
        ch.busy = true;
        ch.busy_since = now;
        record(n, ch.st.busy, now, 1.0, m, ctx);
    } else if (!busy && ch.busy) {
        ch.busy = false;
        ch.busy_ps += static_cast<double>((now - ch.busy_since).ps());
        record(n, ch.st.busy, now, 0.0, m, ctx);
    }
}
void rx_update_coll(NodeState& n, kernel::Context& ctx, ModuleState& m, RxChannel& ch) {
    const bool c = ch.arriving.size() >= 2;
    if (c != ch.coll) {
        ch.coll = c;
        record(n, ch.st.coll, ctx.now(), c ? 1.0 : 0.0, m, ctx);
    }
}
double util_now(const RxChannel& ch, SimTime now) {
    double busy_ps = ch.busy_ps;
    if (ch.busy) busy_ps += static_cast<double>((now - ch.busy_since).ps());
    return now.ps() > 0 ? 100.0 * busy_ps / static_cast<double>(now.ps()) : 0.0;
}

// Reception completed: common statistics and forwarding.
void rx_finish(NodeState& n, kernel::Context& ctx, ModuleIndex mi, ChannelIndex ci, packet::Packet pk, std::uint64_t size,
               std::int64_t errors, double ber_sample, bool accept) {
    ModuleState& m = n.modules[mi];
    RxChannel& ch = m.rx[ci];
    const SimTime now = ctx.now();
    if (accept && !formats_allow(ch.cfg.packet_formats, pk)) accept = false;
    if (accept) {
        ch.bits_ok += size;
        ch.pkts_ok += 1;
    }
    const double t = secs(now);
    record(n, ch.st.ber, now, ber_sample, m, ctx);
    record(n, ch.st.errs, now, static_cast<double>(errors), m, ctx);
    record(n, ch.st.loss, now, accept ? 0.0 : 1.0, m, ctx);
    record(n, ch.st.thr_bits, now, t > 0 ? static_cast<double>(ch.bits_ok) / t : 0.0, m, ctx);
    record(n, ch.st.thr_pkts, now, t > 0 ? static_cast<double>(ch.pkts_ok) / t : 0.0, m, ctx);
    record(n, ch.st.util, now, util_now(ch, now), m, ctx);
    if (accept) deliver_stream(n, ctx, m, ci, std::move(pk), SimTime{});
}

void on_begin_rx(NodeState& n, kernel::Context& ctx, ModuleIndex mi, ChannelIndex ci, const RxBox& box) {
    ModuleState& m = n.modules[mi];
    if (ci >= m.rx.size()) return;
    RxChannel& ch = m.rx[ci];
    const SimTime now = ctx.now();
    Arrival arr{std::move(box.pk), std::move(box.rec), box.rx_id};
    if (auto* pr = std::get_if<PtpRecord>(&arr.rec)) {
        pr->node_failed = !n.enabled;
        ch.arriving.push_back(std::move(arr));
        rx_set_busy(n, ctx, m, ch, true);
        return;
    }
    if (auto* br = std::get_if<BusRecord>(&arr.rec)) {
        br->node_failed = !n.enabled;
        const BusPipeline& pl = n.net->impl_->buses[n.net->impl_->links[br->link].index].cfg.pipeline;
        for (Arrival& prev : ch.arriving) {
            auto& prev_rec = std::get<BusRecord>(prev.rec);
            if (pl.coll) pl.coll(prev_rec, *br, now);
        }
        ch.arriving.push_back(std::move(arr));
        rx_set_busy(n, ctx, m, ch, true);
        rx_update_coll(n, ctx, m, ch);
        return;
    }
    auto& rr = std::get<RadioRecord>(arr.rec);
    const RadioRxPipeline& pl = m.rxcfg.radio;
    rr.node_failed = !n.enabled;
    if (pl.ragain) pl.ragain(rr);
    if (pl.power) {
        pl.power(rr, ch.state);
    } else {
        rr.rcvd_power_w = rr.tx.power_w * std::pow(10.0, rr.tx_gain_db / 10.0) * std::pow(10.0, rr.rx_gain_db / 10.0);
    }
    if (rr.match == MatchStatus::Valid) {
        if (pl.bkgnoise) pl.bkgnoise(rr);
    }
    // interference with every packet already present (one call per pair)
    for (Arrival& prev : ch.arriving) {
        auto& prev_rec = std::get<RadioRecord>(prev.rec);
        if (pl.inoise) pl.inoise(prev_rec, rr, now);
    }
    // packets already arriving: close their segment and open a new one
    for (Arrival& prev : ch.arriving) {
        auto& prev_rec = std::get<RadioRecord>(prev.rec);
        if (prev_rec.match != MatchStatus::Valid) continue;
        if (pl.ber) pl.ber(prev_rec);
        if (pl.error) pl.error(prev_rec, ch.rng, now); else prev_rec.actual_ber = prev_rec.ber;
        record(n, ch.st.ber, now, prev_rec.actual_ber, m, ctx);
        if (pl.snr) pl.snr(prev_rec, now); else { prev_rec.snr_db = 1000.0; prev_rec.snr_calc_time = now; }
        record(n, ch.st.snr, now, prev_rec.snr_db, m, ctx);
    }
    if (rr.match == MatchStatus::Valid) {
        if (pl.snr) pl.snr(rr, now); else { rr.snr_db = 1000.0; rr.snr_calc_time = now; }
    }
    const bool valid = rr.match == MatchStatus::Valid;
    const double power = rr.rcvd_power_w, snr = rr.snr_db;
    ch.arriving.push_back(std::move(arr));
    rx_set_busy(n, ctx, m, ch, true);
    record(n, ch.st.power, now, power, m, ctx);
    if (valid) record(n, ch.st.snr, now, snr, m, ctx);
    record(n, ch.st.util, now, util_now(ch, now), m, ctx);
    rx_update_coll(n, ctx, m, ch);
}

void on_end_rx(NodeState& n, kernel::Context& ctx, ModuleIndex mi, ChannelIndex ci, std::uint64_t rx_id) {
    ModuleState& m = n.modules[mi];
    if (ci >= m.rx.size()) return;
    RxChannel& ch = m.rx[ci];
    const SimTime now = ctx.now();
    auto it = std::find_if(ch.arriving.begin(), ch.arriving.end(), [&](const Arrival& a) { return a.rx_id == rx_id; });
    if (it == ch.arriving.end()) return;
    Arrival arr = std::move(*it);
    ch.arriving.erase(it);

    if (auto* pr = std::get_if<PtpRecord>(&arr.rec)) {
        pr->node_failed = pr->node_failed || !n.enabled;
        const PtpPipeline& pl = n.net->impl_->ptp[n.net->impl_->links[pr->link].index].cfg.pipeline;
        if (pl.error) pl.error(*pr, ch.rng);
        if (pl.ecc) pl.ecc(*pr);
        const double ber = pr->size_bits ? static_cast<double>(pr->num_errors) / static_cast<double>(pr->size_bits) : 0.0;
        if (ch.arriving.empty()) rx_set_busy(n, ctx, m, ch, false);
        rx_finish(n, ctx, mi, ci, std::move(arr.pk), pr->size_bits, pr->num_errors, ber, pr->accept);
        return;
    }
    if (auto* br = std::get_if<BusRecord>(&arr.rec)) {
        br->node_failed = br->node_failed || !n.enabled;
        const BusPipeline& pl = n.net->impl_->buses[n.net->impl_->links[br->link].index].cfg.pipeline;
        if (pl.error) pl.error(*br, ch.rng);
        if (pl.ecc) pl.ecc(*br);
        const double ber = br->size_bits ? static_cast<double>(br->num_errors) / static_cast<double>(br->size_bits) : 0.0;
        if (ch.arriving.empty()) rx_set_busy(n, ctx, m, ch, false);
        rx_update_coll(n, ctx, m, ch);
        rx_finish(n, ctx, mi, ci, std::move(arr.pk), br->size_bits, br->num_errors, ber, br->accept);
        return;
    }
    auto& rr = std::get<RadioRecord>(arr.rec);
    const RadioRxPipeline& pl = m.rxcfg.radio;
    rr.node_failed = rr.node_failed || !n.enabled;
    const bool valid = rr.match == MatchStatus::Valid;
    if (valid) {
        if (pl.ber) pl.ber(rr);
        if (pl.error) pl.error(rr, ch.rng, now); else rr.actual_ber = rr.ber;
        if (pl.ecc) pl.ecc(rr, ch.state); else { rr.accept = true; ch.state.signal_lock = false; }
    }
    // the kernel removes this packet's power from every valid packet still arriving
    for (Arrival& other : ch.arriving) {
        auto& orec = std::get<RadioRecord>(other.rec);
        if (orec.match != MatchStatus::Valid) continue;
        if (pl.ber) pl.ber(orec);
        if (pl.error) pl.error(orec, ch.rng, now); else orec.actual_ber = orec.ber;
        record(n, ch.st.ber, now, orec.actual_ber, m, ctx);
        orec.noise_accum_w = std::max(0.0, orec.noise_accum_w - rr.rcvd_power_w);
        if (pl.snr) pl.snr(orec, now); else { orec.snr_db = 1000.0; orec.snr_calc_time = now; }
        record(n, ch.st.snr, now, orec.snr_db, m, ctx);
    }
    if (ch.arriving.empty()) rx_set_busy(n, ctx, m, ch, false);
    rx_update_coll(n, ctx, m, ch);
    record(n, ch.st.power, now, 0.0, m, ctx);
    if (valid) {
        rx_finish(n, ctx, mi, ci, std::move(arr.pk), rr.size_bits, rr.num_errors, rr.actual_ber, rr.accept);
    }
}

bool trigger_fires(const StatWireTriggers& t, bool had_old, double old_v, double v) {
    if (t.rising_edge && v > old_v) return true;
    if (t.falling_edge && v < old_v) return true;
    if (t.repeated_value && had_old && v == old_v) return true;
    if (t.zero_crossing && ((v > 0 && old_v < 0) || (v < 0 && old_v > 0) || v == 0)) return true;
    if (t.low_threshold && v < *t.low_threshold && old_v >= *t.low_threshold) return true;
    if (t.high_threshold && v > *t.high_threshold && old_v <= *t.high_threshold) return true;
    return false;
}

}  // namespace

void NodeState::handle(kernel::Context& ctx, const kernel::Message& msg) {
    const auto mi = static_cast<ModuleIndex>(msg.a);
    switch (msg.kind) {
        case kBegin:
            for (auto& m : modules)
                if (m.kind == ModuleKind::Processor || m.kind == ModuleKind::Queue) {
                    ProcessEvent ev;
                    ev.kind = ProcessEvent::Kind::Begin;
                    run_process(ctx, m, ev);
                }
            break;
        case kStream: {
            if (mi >= modules.size()) return;
            ModuleState& m = modules[mi];
            packet::Packet pk = std::move(box_of<PacketBox>(msg).pk);
            if (m.kind == ModuleKind::Transmitter) {
                tx_enqueue(*this, ctx, mi, static_cast<ChannelIndex>(msg.b), std::move(pk));
            } else if (m.kind == ModuleKind::Processor || m.kind == ModuleKind::Queue) {
                ProcessEvent ev;
                ev.kind = ProcessEvent::Kind::Stream;
                ev.index = static_cast<std::uint32_t>(msg.b);
                ev.packet = std::move(pk);
                run_process(ctx, m, ev);
            }
            break;
        }
        case kSelf: {
            if (mi >= modules.size()) return;
            ProcessEvent ev;
            ev.kind = ProcessEvent::Kind::Self;
            ev.code = msg.b;
            run_process(ctx, modules[mi], ev);
            break;
        }
        case kStat: {
            if (mi >= modules.size()) return;
            ModuleState& m = modules[mi];
            const auto idx = static_cast<std::uint32_t>(msg.b);
            const double v = box_of<StatBox>(msg).value;
            if (idx >= m.inputs.size()) m.inputs.resize(idx + 1, 0.0);
            const double old = m.inputs[idx];
            m.inputs[idx] = v;
            // triggers of the first wire feeding this input decide (wires onto one input share them)
            bool fire = false;
            for (auto& src : modules)
                for (auto& [si, outs] : src.wires)
                    for (auto& w : outs)
                        if (w.dst == mi && w.dst_index == idx) fire = fire || trigger_fires(w.trig, true, old, v);
            if (fire) {
                ProcessEvent ev;
                ev.kind = ProcessEvent::Kind::Stat;
                ev.index = idx;
                ev.value = v;
                run_process(ctx, m, ev);
            }
            break;
        }
        case kEndTx:
            if (mi < modules.size() && static_cast<ChannelIndex>(msg.b) < modules[mi].tx.size())
                tx_complete(*this, ctx, mi, static_cast<ChannelIndex>(msg.b));
            break;
        case kBeginRx:
            if (mi < modules.size()) on_begin_rx(*this, ctx, mi, static_cast<ChannelIndex>(msg.b), box_of<RxBox>(msg));
            break;
        case kEndRx:
            if (mi < modules.size()) on_end_rx(*this, ctx, mi, static_cast<ChannelIndex>(msg.b), box_of<EndRxBox>(msg).rx_id);
            break;
        default:
            break;
    }
}

// ---- ProcessContext -------------------------------------------------------------------------
SimTime ProcessContext::now() const noexcept { return ctx_->now(); }
NodeId ProcessContext::node() const noexcept { return node_->id; }
ModuleIndex ProcessContext::module() const noexcept {
    return static_cast<ModuleIndex>(mod_ - node_->modules.data());
}
const std::string& ProcessContext::node_name() const noexcept { return node_->name; }
Position ProcessContext::position() const noexcept { return node_->position(ctx_->now()); }
void ProcessContext::send(packet::Packet pk, std::uint32_t out, SimTime extra) {
    deliver_stream(*node_, *ctx_, *mod_, out, std::move(pk), extra);
}
void ProcessContext::stat_write(std::string_view stat, double value) {
    auto it = mod_->local_stats.find(std::string(stat));
    StatIndex idx;
    if (it == mod_->local_stats.end()) {
        idx = net_->stats().add(node_->name + "." + mod_->name, std::string(stat));
        mod_->local_stats.emplace(std::string(stat), idx);
    } else {
        idx = it->second;
    }
    record(*node_, idx, ctx_->now(), value, *mod_, *ctx_);
}
double ProcessContext::stat_input(std::uint32_t index) const noexcept {
    return index < mod_->inputs.size() ? mod_->inputs[index] : 0.0;
}
void ProcessContext::schedule_self(SimTime delay, std::uint64_t code) {
    auto r = ctx_->schedule_self(delay, make_msg(kSelf, module(), code));
    if (!r) net_->impl_->fail(std::string("self event: ") + std::string(kernel::to_string(r.error())));
}
packet::Packet ProcessContext::new_packet(std::uint64_t size_bits, std::shared_ptr<const packet::Format> fmt) {
    auto& ids = net_->impl_->ids[node_->id];
    if (fmt) {
        auto p = packet::Packet::create(ids, ctx_->now(), std::move(fmt));
        p.set_abstract_size(size_bits);
        return p;
    }
    return packet::Packet::abstract(ids, ctx_->now(), size_bits);
}
rng::Rng& ProcessContext::rng() noexcept { return mod_->rng; }

// ---- Network: building ----------------------------------------------------------------------
Network::Network() : impl_(std::make_unique<Impl>()) {}
Network::~Network() = default;

std::string Network::channel_owner(std::string_view node, std::string_view module, ChannelIndex ch) {
    return std::string(node) + "." + std::string(module) + ".channel [" + std::to_string(ch) + "]";
}

NodeId Network::add_node(std::string name, Position pos) {
    auto n = std::make_unique<NodeState>();
    n->name = std::move(name);
    n->pos = pos;
    n->id = static_cast<NodeId>(impl_->nodes.size());
    n->net = this;
    impl_->nodes.push_back(std::move(n));
    return impl_->nodes.back()->id;
}

ModuleIndex Network::add_processor(NodeId node, std::string name, ProcessFn fn) {
    NodeState& n = *impl_->nodes.at(node);
    ModuleState m;
    m.name = std::move(name);
    m.kind = ModuleKind::Processor;
    m.fn = std::move(fn);
    n.modules.push_back(std::move(m));
    return static_cast<ModuleIndex>(n.modules.size() - 1);
}
ModuleIndex Network::add_queue(NodeId node, std::string name, ProcessFn fn) {
    const auto i = add_processor(node, std::move(name), std::move(fn));
    impl_->nodes[node]->modules[i].kind = ModuleKind::Queue;
    return i;
}

ModuleIndex Network::add_transmitter(NodeId node, std::string name, TransmitterConfig cfg) {
    NodeState& n = *impl_->nodes.at(node);
    ModuleState m;
    m.name = std::move(name);
    m.kind = ModuleKind::Transmitter;
    m.medium = cfg.medium;
    m.tx.resize(cfg.channels.size());
    for (std::size_t i = 0; i < cfg.channels.size(); ++i) {
        TxChannel& ch = m.tx[i];
        ch.cfg = cfg.channels[i];
        const std::string owner = channel_owner(n.name, m.name, static_cast<ChannelIndex>(i));
        ch.st.busy = impl_->stats.add(owner, "busy");
        ch.st.overflows = impl_->stats.add(owner, "overflows");
        ch.st.qbits = impl_->stats.add(owner, "queue size (bits)");
        ch.st.qpkts = impl_->stats.add(owner, "queue size (packets)");
        ch.st.qdelay = impl_->stats.add(owner, "queuing delay (sec)");
        ch.st.thr_bits = impl_->stats.add(owner, "throughput (bits/sec)");
        ch.st.thr_pkts = impl_->stats.add(owner, "throughput (packets/sec)");
        ch.st.util = impl_->stats.add(owner, "utilization");
        for (StatIndex s : {ch.st.busy, ch.st.overflows, ch.st.qbits, ch.st.qpkts, ch.st.thr_bits, ch.st.thr_pkts, ch.st.util})
            impl_->stats.set_initial(s, 0.0);
    }
    m.ptp_peer.resize(cfg.channels.size());
    m.txcfg = std::move(cfg);
    n.modules.push_back(std::move(m));
    return static_cast<ModuleIndex>(n.modules.size() - 1);
}

ModuleIndex Network::add_receiver(NodeId node, std::string name, ReceiverConfig cfg) {
    NodeState& n = *impl_->nodes.at(node);
    ModuleState m;
    m.name = std::move(name);
    m.kind = ModuleKind::Receiver;
    m.medium = cfg.medium;
    m.rx.resize(cfg.channels.size());
    for (std::size_t i = 0; i < cfg.channels.size(); ++i) {
        RxChannel& ch = m.rx[i];
        ch.cfg = cfg.channels[i];
        const std::string owner = channel_owner(n.name, m.name, static_cast<ChannelIndex>(i));
        ch.st.ber = impl_->stats.add(owner, "bit error rate");
        ch.st.errs = impl_->stats.add(owner, "bit errors per packet");
        ch.st.busy = impl_->stats.add(owner, "busy");
        ch.st.loss = impl_->stats.add(owner, "packet loss ratio");
        ch.st.thr_bits = impl_->stats.add(owner, "throughput (bits/sec)");
        ch.st.thr_pkts = impl_->stats.add(owner, "throughput (packets/sec)");
        ch.st.util = impl_->stats.add(owner, "utilization");
        if (cfg.medium != Medium::PointToPoint) ch.st.coll = impl_->stats.add(owner, "collision status");
        if (cfg.medium == Medium::Radio) {
            ch.st.power = impl_->stats.add(owner, "received power (W)");
            ch.st.snr = impl_->stats.add(owner, "signal/noise ratio (dB)");
        }
        for (StatIndex s : {ch.st.busy, ch.st.thr_bits, ch.st.thr_pkts, ch.st.util, ch.st.coll, ch.st.power})
            if (s != kNoStat) impl_->stats.set_initial(s, 0.0);
    }
    m.rxcfg = std::move(cfg);
    n.modules.push_back(std::move(m));
    return static_cast<ModuleIndex>(n.modules.size() - 1);
}

Result<void> Network::add_stream(NodeId node, ModuleIndex src, std::uint32_t src_index, ModuleIndex dst,
                                 std::uint32_t dst_index, SimTime delay) {
    if (node >= impl_->nodes.size()) return std::unexpected(Error{"add_stream: unknown node"});
    NodeState& n = *impl_->nodes[node];
    if (src >= n.modules.size() || dst >= n.modules.size()) return std::unexpected(Error{"add_stream: unknown module"});
    if (n.modules[src].kind == ModuleKind::Transmitter) return std::unexpected(Error{"add_stream: a transmitter has no output streams"});
    if (n.modules[dst].kind == ModuleKind::Receiver) return std::unexpected(Error{"add_stream: a receiver has no input streams"});
    if (delay < SimTime{}) return std::unexpected(Error{"add_stream: negative delay"});
    n.modules[src].streams[src_index] = StreamOut{dst, dst_index, delay};
    return {};
}

Result<void> Network::add_statwire(NodeId node, ModuleIndex src, std::string src_stat, ModuleIndex dst,
                                   std::uint32_t dst_index, StatWireTriggers triggers) {
    if (node >= impl_->nodes.size()) return std::unexpected(Error{"add_statwire: unknown node"});
    NodeState& n = *impl_->nodes[node];
    if (src >= n.modules.size() || dst >= n.modules.size()) return std::unexpected(Error{"add_statwire: unknown module"});
    ModuleState& s = n.modules[src];
    if (n.modules[dst].kind != ModuleKind::Processor && n.modules[dst].kind != ModuleKind::Queue)
        return std::unexpected(Error{"add_statwire: destination must be a processor or queue"});
    StatIndex idx = kNoStat;
    if (s.kind == ModuleKind::Transmitter || s.kind == ModuleKind::Receiver) {
        std::string name = trim(src_stat);
        ChannelIndex ch = 0;
        if (name.rfind("channel [", 0) == 0) {
            const auto close = name.find(']');
            if (close == std::string::npos) return std::unexpected(Error{"add_statwire: bad channel prefix"});
            ch = static_cast<ChannelIndex>(std::stoul(name.substr(9, close - 9)));
            name = trim(std::string_view(name).substr(close + 1));
            if (!name.empty() && name.front() == '.') name = trim(std::string_view(name).substr(1));
        }
        const std::string prefix = std::string(to_string(s.medium)) + (s.kind == ModuleKind::Transmitter ? " transmitter." : " receiver.");
        if (name.rfind(prefix, 0) == 0) name = name.substr(prefix.size());
        idx = impl_->stats.find(channel_owner(n.name, s.name, ch), name);
        if (idx == kNoStat) return std::unexpected(Error{"add_statwire: unknown channel statistic '" + src_stat + "'"});
    } else {
        idx = impl_->stats.add(n.name + "." + s.name, src_stat);
        s.local_stats.emplace(src_stat, idx);
    }
    s.wires[idx].push_back(WireOut{dst, dst_index, triggers});
    return {};
}

Result<LinkId> Network::add_ptp_link(PtpLinkConfig cfg) {
    auto check_end = [&](const LinkEnd& e, const char* which) -> std::optional<Error> {
        if (e.node >= impl_->nodes.size()) return Error{std::string("add_ptp_link: unknown node at end ") + which};
        const NodeState& n = *impl_->nodes[e.node];
        if (e.tx) {
            if (*e.tx >= n.modules.size() || n.modules[*e.tx].kind != ModuleKind::Transmitter ||
                n.modules[*e.tx].medium != Medium::PointToPoint)
                return Error{std::string("add_ptp_link: end ") + which + " tx is not a point-to-point transmitter"};
        }
        if (e.rx) {
            if (*e.rx >= n.modules.size() || n.modules[*e.rx].kind != ModuleKind::Receiver ||
                n.modules[*e.rx].medium != Medium::PointToPoint)
                return Error{std::string("add_ptp_link: end ") + which + " rx is not a point-to-point receiver"};
        }
        return std::nullopt;
    };
    if (auto e = check_end(cfg.a, "a")) return std::unexpected(*e);
    if (auto e = check_end(cfg.b, "b")) return std::unexpected(*e);
    if (cfg.a.node == cfg.b.node) return std::unexpected(Error{"add_ptp_link: endpoints must differ"});
    if (cfg.delay < SimTime{}) return std::unexpected(Error{"add_ptp_link: negative delay"});
    if (!(cfg.propagation_speed > 0.0)) return std::unexpected(Error{"add_ptp_link: propagation speed must be > 0"});
    // A transmitter channel feeds exactly one link (checked before anything is bound).
    for (const LinkEnd* e : {&cfg.a, &cfg.b}) {
        if (!e->tx) continue;
        const ModuleState& tm = impl_->nodes[e->node]->modules[*e->tx];
        for (ChannelIndex c = 0; c < cfg.channel_count && c < tm.ptp_peer.size(); ++c)
            if (tm.ptp_peer[c].valid)
                return std::unexpected(Error{"add_ptp_link: transmitter '" + tm.name + "' channel " + std::to_string(c) +
                                             " is already attached to a link"});
    }
    PtpLink link;
    link.delay = cfg.delay;
    const LinkId id = static_cast<LinkId>(impl_->links.size());
    auto bind = [&](const LinkEnd& t, const LinkEnd& r) {
        if (!t.tx || !r.rx) return;
        link.dirs.push_back(PtpLink::Dir{t.node, *t.tx, r.node, *r.rx});
        ModuleState& tm = impl_->nodes[t.node]->modules[*t.tx];
        ModuleState& rm = impl_->nodes[r.node]->modules[*r.rx];
        for (ChannelIndex c = 0; c < cfg.channel_count && c < tm.ptp_peer.size(); ++c)
            tm.ptp_peer[c] = PtpPeer{true, r.node, *r.rx, id};
        if (cfg.data_rate_bps) {
            if (!tm.tx.empty()) tm.tx[0].cfg.data_rate_bps = *cfg.data_rate_bps;
            if (!rm.rx.empty()) rm.rx[0].cfg.data_rate_bps = *cfg.data_rate_bps;
        }
    };
    bind(cfg.a, cfg.b);
    bind(cfg.b, cfg.a);
    if (link.dirs.empty()) return std::unexpected(Error{"add_ptp_link: no transmitter/receiver pair"});
    link.cfg = std::move(cfg);
    impl_->links.push_back(LinkRef{Medium::PointToPoint, impl_->ptp.size()});
    impl_->ptp.push_back(std::move(link));
    return id;
}

Result<LinkId> Network::add_bus(BusConfig cfg) {
    if (cfg.delay_s_per_m < 0.0) return std::unexpected(Error{"add_bus: negative delay"});
    const LinkId id = static_cast<LinkId>(impl_->links.size());
    impl_->links.push_back(LinkRef{Medium::Bus, impl_->buses.size()});
    impl_->buses.push_back(BusLink{std::move(cfg), {}});
    return id;
}

Result<void> Network::add_tap(LinkId bus, TapConfig tap) {
    if (bus >= impl_->links.size() || impl_->links[bus].kind != Medium::Bus) return std::unexpected(Error{"add_tap: not a bus"});
    if (tap.node >= impl_->nodes.size()) return std::unexpected(Error{"add_tap: unknown node"});
    NodeState& n = *impl_->nodes[tap.node];
    BusLink& b = impl_->buses[impl_->links[bus].index];
    auto check = [&](std::optional<ModuleIndex> m, ModuleKind k) -> std::optional<Error> {
        if (!m) return std::nullopt;
        if (*m >= n.modules.size() || n.modules[*m].kind != k || n.modules[*m].medium != Medium::Bus)
            return Error{"add_tap: module is not a bus transceiver of the right kind"};
        if (n.modules[*m].bus) return Error{"add_tap: module '" + n.modules[*m].name + "' is already tapped onto a bus"};
        return std::nullopt;
    };
    if (auto e = check(tap.tx, ModuleKind::Transmitter)) return std::unexpected(*e);
    if (auto e = check(tap.rx, ModuleKind::Receiver)) return std::unexpected(*e);
    auto bind = [&](std::optional<ModuleIndex> m, ModuleKind k) -> std::optional<Error> {
        if (!m) return std::nullopt;
        n.modules[*m].bus = bus;
        n.modules[*m].tap_pos = tap.position_m;
        if (b.cfg.data_rate_bps) {
            if (k == ModuleKind::Transmitter && !n.modules[*m].tx.empty()) n.modules[*m].tx[0].cfg.data_rate_bps = *b.cfg.data_rate_bps;
            if (k == ModuleKind::Receiver && !n.modules[*m].rx.empty()) n.modules[*m].rx[0].cfg.data_rate_bps = *b.cfg.data_rate_bps;
        }
        return std::nullopt;
    };
    if (auto e = bind(tap.tx, ModuleKind::Transmitter)) return std::unexpected(*e);
    if (auto e = bind(tap.rx, ModuleKind::Receiver)) return std::unexpected(*e);
    b.taps.push_back(tap);
    return {};
}

void Network::set_process(NodeId node, ModuleIndex module, ProcessFn fn) {
    impl_->nodes.at(node)->modules.at(module).fn = std::move(fn);
}
void Network::set_trajectory(NodeId node, Trajectory t) { impl_->nodes.at(node)->traj = std::move(t); }
void Network::set_node_enabled(NodeId node, bool enabled) { impl_->nodes.at(node)->enabled = enabled; }
void Network::set_radio_min_distance(double metres) { impl_->radio_min_distance = metres > 0 ? metres : 0.0; }
ModulationRegistry& Network::modulations() { return impl_->mods; }

// ---- introspection --------------------------------------------------------------------------
std::uint32_t Network::node_count() const noexcept { return static_cast<std::uint32_t>(impl_->nodes.size()); }
const std::string& Network::node_name(NodeId n) const { return impl_->nodes.at(n)->name; }
std::optional<NodeId> Network::find_node(std::string_view name) const noexcept {
    for (const auto& n : impl_->nodes)
        if (n->name == name) return n->id;
    return std::nullopt;
}
std::optional<ModuleIndex> Network::find_module(NodeId n, std::string_view name) const noexcept {
    if (n >= impl_->nodes.size()) return std::nullopt;
    const auto& mods = impl_->nodes[n]->modules;
    for (std::size_t i = 0; i < mods.size(); ++i)
        if (mods[i].name == name) return static_cast<ModuleIndex>(i);
    return std::nullopt;
}
ModuleKind Network::module_kind(NodeId n, ModuleIndex m) const { return impl_->nodes.at(n)->modules.at(m).kind; }
Medium Network::module_medium(NodeId n, ModuleIndex m) const { return impl_->nodes.at(n)->modules.at(m).medium; }
const TransmitterConfig& Network::transmitter(NodeId n, ModuleIndex m) const { return impl_->nodes.at(n)->modules.at(m).txcfg; }
const ReceiverConfig& Network::receiver(NodeId n, ModuleIndex m) const { return impl_->nodes.at(n)->modules.at(m).rxcfg; }
Position Network::position(NodeId n, SimTime t) const noexcept {
    return n < impl_->nodes.size() ? impl_->nodes[n]->position(t) : Position{};
}
std::uint32_t Network::link_count() const noexcept { return static_cast<std::uint32_t>(impl_->links.size()); }
SimTime Network::ptp_link_delay(LinkId l) const {
    const LinkRef& r = impl_->links.at(l);
    if (r.kind != Medium::PointToPoint) return SimTime{};
    const PtpLink& link = impl_->ptp[r.index];
    if (link.cfg.distance_based && !impl_->started) {
        const double d = distance(impl_->nodes[link.cfg.a.node]->pos, impl_->nodes[link.cfg.b.node]->pos);
        return SimTime::from_seconds(d / link.cfg.propagation_speed);
    }
    return link.delay;
}
std::vector<std::pair<NodeId, NodeId>> Network::link_edges() const {
    std::vector<std::pair<NodeId, NodeId>> out;
    for (const auto& l : impl_->ptp) out.emplace_back(l.cfg.a.node, l.cfg.b.node);
    for (const auto& b : impl_->buses)
        for (std::size_t i = 0; i < b.taps.size(); ++i)
            for (std::size_t j = i + 1; j < b.taps.size(); ++j) out.emplace_back(b.taps[i].node, b.taps[j].node);
    const auto radio = impl_->radio_nodes();
    for (std::size_t i = 0; i + 1 < radio.size(); ++i) out.emplace_back(radio[i], radio[i + 1]);
    return out;
}
std::vector<std::pair<NodeId, NodeId>> Network::zero_lookahead_pairs() const {
    std::vector<std::pair<NodeId, NodeId>> out;
    for (std::size_t i = 0; i < impl_->ptp.size(); ++i)
        if (ptp_link_delay(static_cast<LinkId>(std::distance(impl_->links.begin(),
                                                             std::find_if(impl_->links.begin(), impl_->links.end(), [&](const LinkRef& r) {
                                                                 return r.kind == Medium::PointToPoint && r.index == i;
                                                             })))).ps() <= 0)
            out.emplace_back(impl_->ptp[i].cfg.a.node, impl_->ptp[i].cfg.b.node);
    for (const auto& b : impl_->buses)
        for (std::size_t i = 0; i < b.taps.size(); ++i)
            for (std::size_t j = i + 1; j < b.taps.size(); ++j)
                if (SimTime::from_seconds(b.cfg.delay_s_per_m * std::fabs(b.taps[i].position_m - b.taps[j].position_m)).ps() <= 0)
                    out.emplace_back(b.taps[i].node, b.taps[j].node);
    if (impl_->radio_min_distance <= 0.0) {
        const auto radio = impl_->radio_nodes();
        for (std::size_t i = 0; i + 1 < radio.size(); ++i) out.emplace_back(radio[i], radio[i + 1]);
    }
    return out;
}
Statistics& Network::stats() noexcept { return impl_->stats; }
const Statistics& Network::stats() const noexcept { return impl_->stats; }

// ---- running --------------------------------------------------------------------------------
Result<void> Network::start(RunOptions opts) {
    Impl& im = *impl_;
    if (im.started) return std::unexpected(Error{"start: already started"});
    if (opts.partitions == 0) opts.partitions = 1;
    if (opts.threads == 0) opts.threads = 1;
    const auto n = static_cast<std::uint32_t>(im.nodes.size());

    // resolve distance-based delays
    for (auto& l : im.ptp)
        if (l.cfg.distance_based) {
            const double d = distance(im.nodes[l.cfg.a.node]->pos, im.nodes[l.cfg.b.node]->pos);
            l.delay = SimTime::from_seconds(d / l.cfg.propagation_speed);
        }

    // partition assignment
    if (opts.assignment.empty()) {
        PartitionGraph g;
        g.nodes = n;
        g.edges = link_edges();
        g.zero_lookahead = zero_lookahead_pairs();
        opts.assignment = assign_partitions(g, opts.partitions);
    } else if (opts.assignment.size() != n) {
        return std::unexpected(Error{"start: assignment size does not match node count"});
    }
    for (auto p : opts.assignment)
        if (p >= opts.partitions) return std::unexpected(Error{"start: assignment refers to a partition out of range"});
    im.assignment = opts.assignment;
    im.seed = opts.seed;
    im.stats.set_partitions(opts.partitions);
    // packet ids: one generator per node (16-bit stream = node id), so ids never depend on the
    // partition layout
    if (n > 0xFFFFu) return std::unexpected(Error{"start: at most 65536 nodes are supported (packet id streams)"});
    im.ids.clear();
    for (std::uint32_t i = 0; i < n; ++i) im.ids.emplace_back(static_cast<std::uint16_t>(i));

    // radio attribute resolution and receiver groups; rngs
    for (auto& node : im.nodes) {
        for (std::size_t mi = 0; mi < node->modules.size(); ++mi) {
            ModuleState& m = node->modules[mi];
            m.rng = rng::Rng(im.seed, (static_cast<std::uint64_t>(node->id) << 20) | (static_cast<std::uint64_t>(mi) << 8), 0);
            for (std::size_t c = 0; c < m.tx.size(); ++c) {
                TxChannel& ch = m.tx[c];
                ch.attrs.data_rate_bps = ch.cfg.data_rate_bps;
                ch.attrs.bandwidth_hz = ch.cfg.bandwidth_khz * 1e3;
                ch.attrs.min_frequency_hz = ch.cfg.min_frequency_mhz * 1e6;
                ch.attrs.power_w = ch.cfg.power_w;
                ch.attrs.spreading_code = ch.cfg.spreading_code;
                ch.attrs.modulation = m.txcfg.modulation;
                ch.table = im.mods.find(m.txcfg.modulation);
                if (m.medium == Medium::Radio && !ch.table)
                    return std::unexpected(Error{"start: unknown modulation '" + m.txcfg.modulation + "'"});
            }
            for (std::size_t c = 0; c < m.rx.size(); ++c) {
                RxChannel& ch = m.rx[c];
                ch.rng = rng::Rng(im.seed, (static_cast<std::uint64_t>(node->id) << 20) | (static_cast<std::uint64_t>(mi) << 8) | c, 1);
                ch.attrs.data_rate_bps = ch.cfg.data_rate_bps;
                ch.attrs.bandwidth_hz = ch.cfg.bandwidth_khz * 1e3;
                ch.attrs.min_frequency_hz = ch.cfg.min_frequency_mhz * 1e6;
                ch.attrs.spreading_code = ch.cfg.spreading_code;
                ch.attrs.processing_gain_db = ch.cfg.processing_gain_db;
                ch.attrs.modulation = m.rxcfg.modulation;
                ch.attrs.noise_figure = m.rxcfg.noise_figure;
                ch.attrs.ecc_threshold = m.rxcfg.ecc_threshold;
                ch.table = im.mods.find(m.rxcfg.modulation);
                ch.state.signal_lock = false;
                if (m.medium == Medium::Radio && !ch.table)
                    return std::unexpected(Error{"start: unknown modulation '" + m.rxcfg.modulation + "'"});
            }
        }
    }
    for (auto& node : im.nodes)
        for (auto& m : node->modules) {
            if (m.kind != ModuleKind::Transmitter || m.medium != Medium::Radio) continue;
            for (auto& ch : m.tx) {
                ch.group.clear();
                if (!m.txcfg.radio.rxgroup) continue;
                for (auto& rn : im.nodes)
                    for (std::size_t rmi = 0; rmi < rn->modules.size(); ++rmi) {
                        ModuleState& rm = rn->modules[rmi];
                        if (rm.kind != ModuleKind::Receiver || rm.medium != Medium::Radio) continue;
                        for (std::size_t rc = 0; rc < rm.rx.size(); ++rc)
                            if (m.txcfg.radio.rxgroup(ch.attrs, node->id, rm.rx[rc].attrs, rn->id))
                                ch.group.push_back(RadioTarget{rn->id, static_cast<ModuleIndex>(rmi), static_cast<ChannelIndex>(rc)});
                    }
            }
        }

    // kernel
    im.sim = std::make_unique<kernel::Simulation>(kernel::Config{opts.partitions, opts.threads});
    for (auto& node : im.nodes) {
        node->part = im.assignment[node->id];
        NodeState* ptr = node.get();
        auto id = im.sim->add_module(node->part, [ptr](kernel::Context& c, const kernel::Message& m) { ptr->handle(c, m); });
        if (!id) return std::unexpected(Error{std::string("start: add_module: ") + std::string(kernel::to_string(id.error()))});
        node->kid = *id;
    }
    // The kernel keeps one lookahead per directed module pair (a later connect replaces it), so
    // every link between two nodes is folded into the pair's minimum before connecting.
    std::map<std::pair<NodeId, NodeId>, SimTime> lookahead;
    auto declare = [&](NodeId a, NodeId b, SimTime la) {
        if (a == b) return;
        auto [it, fresh] = lookahead.try_emplace({a, b}, la);
        if (!fresh && la < it->second) it->second = la;
    };
    for (const auto& l : im.ptp)
        for (const auto& d : l.dirs) declare(d.tx_node, d.rx_node, l.delay);
    for (const auto& b : im.buses)
        for (const auto& ti : b.taps)
            for (const auto& tj : b.taps) {
                if (ti.node == tj.node || !ti.tx || !tj.rx) continue;
                declare(ti.node, tj.node, SimTime::from_seconds(b.cfg.delay_s_per_m * std::fabs(ti.position_m - tj.position_m)));
            }
    {
        const auto radio = im.radio_nodes();
        const SimTime la = SimTime::from_seconds(im.radio_min_distance / kRadioPropagationSpeed);
        for (auto a : radio)
            for (auto b : radio) declare(a, b, la);
    }
    for (const auto& [pair, la] : lookahead) {
        auto r = im.sim->connect(im.nodes[pair.first]->kid, im.nodes[pair.second]->kid, la);
        if (!r)
            return std::unexpected(Error{"start: link " + im.nodes[pair.first]->name + "->" + im.nodes[pair.second]->name + ": " +
                                         std::string(kernel::to_string(r.error()))});
    }
    for (auto& node : im.nodes) {
        auto r = im.sim->post(node->kid, SimTime{}, make_msg(kBegin));
        if (!r) return std::unexpected(Error{std::string("start: post: ") + std::string(kernel::to_string(r.error()))});
    }
    im.started = true;
    return {};
}

Result<void> Network::run_until(SimTime t) {
    Impl& im = *impl_;
    if (!im.started) return std::unexpected(Error{"run_until: start() first"});
    auto r = im.sim->run_until(t);
    im.stats.merge();
    if (!r) return std::unexpected(Error{std::string("run_until: ") + std::string(kernel::to_string(r.error()))});
    return {};
}
SimTime Network::now() const noexcept { return impl_->sim ? impl_->sim->now() : SimTime{}; }
const std::vector<kernel::PartitionId>& Network::assignment() const noexcept { return impl_->assignment; }
std::uint64_t Network::events_executed() const noexcept { return impl_->sim ? impl_->sim->events_executed() : 0; }
const std::optional<Error>& Network::first_error() const noexcept { return impl_->first_error; }
results::Result<void> Network::write_results(results::RunWriter& w) const { return impl_->stats.write_results(w); }

}  // namespace netlab::netmodel
