// Network: nodes, modules, links and the transceiver pipeline bound to the kernel.
// Every node is one kernel module; all state of a node is touched only by that node's handler.
#include "netlab/netmodel/network.hpp"

#include <algorithm>
#include <bit>
#include <cassert>
#include <deque>
#include <initializer_list>
#include <map>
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
    // When the packet now in transmission reached this transmitter. `queuing delay` is written at
    // the LAST bit of that packet (`tx_end`) and is `tx_end - cur_enqueued`, so it carries the
    // packet's own transmission time as well as its wait - issue N-V2 in sim/docs/netmodel.md.
    SimTime cur_enqueued;
    std::vector<ChannelRef> rx_group;  // radio candidates
    std::vector<std::size_t> busy_wires;  // statwires fed by "channel [i] <kind> transmitter.busy" (resolved at attach)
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
    std::vector<std::size_t> busy_wires, coll_wires, power_wires;  // statwires per published channel statistic (resolved at attach)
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
    std::optional<Error> error;  // first error hit by this node's handler (written only by that node)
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
    // Duplex links publish one "low-level ... bit error rate / bit errors per packet / packet loss
    // ratio" (no direction suffix, as the kernel does); each direction records into its own
    // shadow statistic here (single writer) and run() merges them into the published one.
    std::vector<std::unique_ptr<Statistic>> shadows;
    Statistic *merged_ber = nullptr, *merged_bit_errors = nullptr, *merged_loss = nullptr;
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
    bool ran = false;  // run() is one-shot (it posts the begin interrupts and folds the duplex statistics)
    std::optional<Error> setup_error;  // owner collision seen by ModuleSetup::stat during attach
    std::vector<kernel::PartitionId> partition;
    SimTime run_start, run_end;
    // Name -> index, so add_* and the public find_* lookups stay O(log n) on large networks.
    // Keys are owned copies: NodeState/LinkState live in vectors that reallocate, so a view into
    // their names would dangle for short (SSO) strings.
    std::map<std::string, NodeIndex, std::less<>> node_by_name;
    std::map<std::string, LinkIndex, std::less<>> link_by_name;

    // ---- helpers -----------------------------------------------------------------------------
    Position position(NodeIndex n, SimTime t) const { return nodes[n].traj.at(t, nodes[n].pos); }

    // Index lookups with asserted preconditions (see network.hpp).
    const NodeState& node(NodeIndex n) const {
        assert(n < nodes.size() && "NodeIndex out of range");
        return nodes[n];
    }
    const ModuleState& module(NodeIndex n, ModuleIndex m) const {
        const auto& ns = node(n);
        assert(m < ns.modules.size() && "ModuleIndex out of range");
        return ns.modules[m];
    }
    const LinkState& link(LinkIndex l) const {
        assert(l < links.size() && "LinkIndex out of range");
        return links[l];
    }

    // Recorded by the handler of node n only: no shared state, and run() reports the error of the
    // lowest node index, so the diagnostic does not depend on thread timing.
    void set_error(NodeIndex n, Errc c, std::string m) {
        if (!nodes[n].error) nodes[n].error = Error{c, std::move(m)};
    }

    // Deliver `v` on the given statwires of node n (same simulation time, new events).
    void fire_wires(kernel::Context& c, NodeIndex n, const std::vector<std::size_t>& wires, double v) {
        for (std::size_t w : wires) {
            const auto& wire = nodes[n].wires[w];
            kernel::Message msg;
            msg.kind = kStatwire;
            msg.a = pack(wire.dst, wire.dst_index);
            msg.b = std::bit_cast<std::uint64_t>(v);
            (void)c.schedule_self(SimTime{}, std::move(msg));
        }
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
        if (auto it = ms.wires_by_stat.find(name); it != ms.wires_by_stat.end()) fire_wires(*c, n, it->second, v);
    }

    // ---- kernel handler ----------------------------------------------------------------------
    void handle(Network& net, NodeIndex n, kernel::Context& c, const kernel::Message& m);
    void deliver_stream(Network& net, NodeIndex n, ModuleIndex dst, unsigned idx, packet::Packet pk, kernel::Context& c);
    void enqueue(Network& net, NodeIndex n, ModuleIndex m, std::uint32_t ch, packet::Packet pk, kernel::Context& c);
    void start_tx(NodeIndex n, ModuleIndex m, std::uint32_t ch, packet::Packet pk, SimTime enqueued, kernel::Context& c);
    void send_transmission(NodeIndex n, const TransmissionData& td, packet::Packet pk, kernel::Context& c);
    void tx_end(NodeIndex n, ModuleIndex m, std::uint32_t ch, kernel::Context& c);
    void rx_start(NodeIndex n, kernel::Context& c, const kernel::Message& m);
    void rx_end(NodeIndex n, ModuleIndex m, std::uint32_t ch, std::uint64_t id, kernel::Context& c);
    void close_segment(NodeIndex n, ModuleIndex m, RxChannel& r, Reception& rc, SimTime now);
    void recompute_noise(RxChannel& r);
    Result<void> register_statistics();
    void resolve_wires();
    void merge_duplex_stats();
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
            if (td.link == kNone) {  // unconnected transmitter: counted and traced as a drop
                ++t.info.packets_dropped;
                if (tracing) trace(n, now, "tx drop (unconnected) " + ms.name + "[" + std::to_string(ch) + "]", pk.id());
                return;
            }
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
            send_transmission(n, td, std::move(pk), c);
            break;
        }
        case LinkKind::Bus: {
            if (td.link == kNone) {
                ++t.info.packets_dropped;
                if (tracing) trace(n, now, "tx drop (unconnected) " + ms.name + "[" + std::to_string(ch) + "]", pk.id());
                return;
            }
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
                send_transmission(n, d, pk, c);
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
                send_transmission(n, d, pk, c);
            }
            // "% passing closure" is relative to the receiver group; the channel-match percentages
            // are relative to the channels that passed closure (only those reach chanmatch).
            const double total = static_cast<double>(t.rx_group.size());
            const double closed = static_cast<double>(n_closure);
            rec(t.st.closure_n, now, closed);
            rec(t.st.valid_n, now, static_cast<double>(n_valid));
            rec(t.st.noise_n, now, static_cast<double>(n_noise));
            rec(t.st.ignore_n, now, static_cast<double>(n_ignore));
            if (total > 0.0) rec(t.st.closure_pct, now, 100.0 * closed / total);
            if (n_closure > 0) {
                rec(t.st.valid_pct, now, 100.0 * static_cast<double>(n_valid) / closed);
                rec(t.st.noise_pct, now, 100.0 * static_cast<double>(n_noise) / closed);
                rec(t.st.ignore_pct, now, 100.0 * static_cast<double>(n_ignore) / closed);
            }
            break;
        }
    }

    t.busy = true;
    t.cur_bits = td.size_bits;
    // `queuing delay` is NOT written here. It is the interval from this packet reaching the
    // transmitter to its LAST bit leaving, so it is not known until `tx_end` and is written there.
    // See issue N-V2 in sim/docs/netmodel.md: the reference's statistic of this name carries the
    // packet's OWN transmission time as well as its wait, measured packet by packet to 1.8e-15 s
    // over 30 406 transmitted packets at rho = 0.8 with a random packet size, and is written at
    // exactly the instant that packet's last bit leaves.
    t.cur_enqueued = enqueued;
    rec(t.st.busy, now, 1.0);
    rec(t.st.util, now, 100.0);
    // Throughput is written HERE, at the first bit, and returned to zero at the last one in
    // `tx_end`: a held level, the same shape as `util` and `busy` beside it, and the shape the
    // reference product writes (issue N-V1 in sim/docs/netmodel.md measured both sides over the
    // same 100.005 s run). It used to be written only at the END, as a single impulse per
    // packet, which left this module internally inconsistent - `util` already had the level
    // shape - and made `count`, `mean` and the time average of the series incomparable with the
    // reference's. `sum` and `sum/time` were and remain identical either way, which is why the
    // validation case that found this compares those two and nothing else.
    rec(t.st.thr_bits, now, static_cast<double>(t.cur_bits));
    rec(t.st.thr_pkts, now, 1.0);
    if (t.lst) {
        rec(t.lst->busy, now, 1.0);
        rec(t.lst->util, now, 100.0);
        // A link's throughput is a different quantity on the two kinds of link, and issue E-V9
        // in sim/docs/ethernet.md is what measuring that cost. On a POINT-TO-POINT link it is
        // the transmitter's: the reference writes it at the first bit of a transmission, which
        // is here (measured - 1000 at exactly k*10 ms, where an accepted reception would have
        // landed a transmission time later). On a BUS it is the union over the medium's
        // RECEIVERS of ACCEPTED receptions, so it is written in `rx_end` instead and nothing is
        // written here. The two definitions coincide exactly on a lossless medium, which is why
        // the difference stayed invisible until a case was built in which most packets die.
        if (ms.kind != LinkKind::Bus) {
            rec(t.lst->thr_bits, now, static_cast<double>(t.cur_bits));
            rec(t.lst->thr_pkts, now, 1.0);
        }
    }
    fire_wires(c, n, t.busy_wires, 1.0);
    kernel::Message msg;
    msg.kind = kTxEnd;
    msg.a = pack(m, ch);
    (void)c.schedule_self(td.tx_delay, std::move(msg));
}

void Network::Impl::send_transmission(NodeIndex n, const TransmissionData& td, packet::Packet pk, kernel::Context& c) {
    // The enqueue instant used to ride along here, for a `queuing delay` the receiving side never
    // looked at: the statistic belongs to the TRANSMITTER and is now written in `tx_end`, which
    // has it on the channel. One fewer field in a payload that a bus or radio transmission copies
    // once per receiver.
    auto tr = std::make_shared<Transmission>();
    tr->td = td;
    tr->pk = std::move(pk);
    kernel::Message msg;
    msg.kind = kRxStart;
    msg.a = pack(td.rx.module, td.rx.channel);
    msg.payload = std::shared_ptr<const void>(std::move(tr));
    auto r = c.send(nodes[td.rx.node].kid, td.prop_delay, std::move(msg));
    if (!r) {
        set_error(n, Errc::Kernel, "send " + nodes[n].name + " -> " + nodes[td.rx.node].name + ": " + std::string(kernel::to_string(r.error())));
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
    // `queuing delay`: ONE sample per transmitted packet, written at the instant its last bit
    // leaves the transmitter, worth `that instant - the instant the packet reached the
    // transmitter` - the packet's wait PLUS its own transmission time. This is the reference's
    // definition and its write instant, both measured (issue N-V2 in sim/docs/netmodel.md). It
    // must be written BEFORE the dequeue below, which tail-calls `start_tx` and returns: a write
    // placed after it would be skipped for every packet followed by a queued one, which is every
    // packet that matters. `now - cur_enqueued` is integer picosecond arithmetic, so the service
    // term is exact rather than a sum of two rounded doubles.
    const double qd = (now - t.cur_enqueued).seconds();
    rec(t.st.qdelay, now, qd);
    if (t.lst) rec(t.lst->qdelay, now, qd);
    if (!t.queue.empty()) {
        auto [pk, enq] = std::move(t.queue.front());
        t.queue.pop_front();
        t.queued_bits -= pk.size_bits();
        rec(t.st.qsize_bits, now, static_cast<double>(t.queued_bits));
        rec(t.st.qsize_pkts, now, static_cast<double>(t.queue.size()));
        start_tx(n, m, ch, std::move(pk), enq, c);
        return;
    }
    // The transmitter is going idle, so every level it holds returns to zero at this instant.
    // When the queue is NOT empty this is skipped and the next transmission writes its own level
    // at this same instant instead - which is how `util` and `busy` have always behaved here,
    // and it keeps a back-to-back sequence from dipping through zero between two packets. The
    // reference's behaviour between back-to-back packets is NOT measured: the operating point
    // that measured N-V1 offers one packet per 10 ms against a 1 ms service time, so its queue
    // is never occupied and its series never shows the case. Recorded in sim/docs/netmodel.md.
    rec(t.st.busy, now, 0.0);
    rec(t.st.util, now, 0.0);
    rec(t.st.thr_bits, now, 0.0);
    rec(t.st.thr_pkts, now, 0.0);
    if (t.lst) {
        rec(t.lst->busy, now, 0.0);
        rec(t.lst->util, now, 0.0);
        // Only the level this transmitter actually raised is lowered. On a bus the link's
        // throughput was never raised here - see `start_tx` and issue E-V9.
        if (ms.kind != LinkKind::Bus) {
            rec(t.lst->thr_bits, now, 0.0);
            rec(t.lst->thr_pkts, now, 0.0);
        }
    }
    fire_wires(c, n, t.busy_wires, 0.0);
}

void Network::Impl::recompute_noise(RxChannel& r) {
    // O(k): total in active-vector order (single writer, fixed order => deterministic), minus own power.
    double total = 0.0;
    for (const auto& a : r.active) total += a.t->td.rcvd_power_w;
    for (auto& a : r.active) a.t->td.noise_accum_w = std::max(total - a.t->td.rcvd_power_w, 0.0);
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
                fire_wires(c, n, r.coll_wires, 1.0);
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
                fire_wires(c, n, r.power_wires, td.rcvd_power_w);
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
        fire_wires(c, n, r.busy_wires, 1.0);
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
        if (td.accept) {  // receiver throughput = successfully received (kernel definition)
            rec(r.st.thr_bits, now, static_cast<double>(td.size_bits));
            rec(r.st.thr_pkts, now, 1.0);
            // The bus LINK's copy, written here and only here, so that the link's throughput and
            // the link's loss ratio finally have the same denominator - one reception - instead
            // of the two different ones that were issue E-V9. On the reference side the bus
            // link's series was sample-for-sample identical to the monitor receiver's own over
            // three loads and every seed, which is the fact this reproduces. Note what it
            // implies and ours now inherits: with two receivers tapped onto one bus, an accepted
            // packet is counted twice, because the statistic is the union over the receivers.
            if (ms.kind == LinkKind::Bus && r.lst) {
                rec(r.lst->thr_bits, now, static_cast<double>(td.size_bits));
                rec(r.lst->thr_pkts, now, 1.0);
            }
        }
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
        fire_wires(c, n, r.busy_wires, 0.0);
        if (ms.kind == LinkKind::Bus) fire_wires(c, n, r.coll_wires, 0.0);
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

Result<void> Network::Impl::register_statistics() {
    // Every standard statistic must be new: an existing (owner, name) means two nodes/modules/
    // channels render to the same owner string (duplicate names are rejected earlier; dotted names
    // can still collide), and two writers on one Statistic would race in a partitioned run.
    std::optional<Error> err;
    auto add = [&](const std::string& owner, std::string name, StatKind kind) -> Statistic* {
        if (stats.find(owner, name)) {
            if (!err) err = Error{Errc::Duplicate, "statistic owner collision: '" + owner + "' / '" + name + "' is registered twice"};
            return nullptr;
        }
        Statistic& s = stats.add(owner, std::move(name), kind);
        // A link's and a channel's statistics are maintained by the kernel rather than written by
        // a model, so the quantity behind a level or a rate HAS a value before anything has
        // happened - an idle link's utilization and throughput are 0 - while a per-observation
        // value has none. Measured on the reference install for both halves of that split on one
        // link in one run; see results/series_bounds.hpp.
        s.set_bounds(kernel_series_bounds(kind));
        return &s;
    };
    // Links.
    for (auto& l : links) {
        const std::string k(to_string(l.kind));
        auto reg_dir = [&](LinkDirStats& d, const std::string& sfx) {
            d.thr_bits = add(l.name, k + ".throughput (bits/sec)" + sfx, StatKind::SumPerTime);
            d.thr_pkts = add(l.name, k + ".throughput (packets/sec)" + sfx, StatKind::SumPerTime);
            d.util = add(l.name, k + ".utilization" + sfx, StatKind::TimeAverage);
            d.qdelay = add(l.name, k + ".queuing delay (sec)" + sfx, StatKind::Sample);
            d.busy = add(l.name, "low-level " + k + ".busy" + sfx, StatKind::TimeAverage);
            if (l.kind == LinkKind::Bus) d.coll = add(l.name, "low-level bus.collision status", StatKind::Sample);
        };
        // The three low-level reception statistics carry no direction suffix (kernel naming): a
        // duplex link publishes one of each and both directions feed it through shadows.
        auto reg_lowlevel = [&](LinkDirStats& d) {
            d.ber = add(l.name, "low-level " + k + ".bit error rate", StatKind::Sample);
            d.bit_errors = add(l.name, "low-level " + k + ".bit errors per packet", StatKind::Sample);
            d.loss = add(l.name, "low-level " + k + ".packet loss ratio", StatKind::Sample);
        };
        if (l.kind == LinkKind::PointToPoint) {
            reg_dir(l.dir_stats[0], dir_suffix(l.duplex, 0));
            if (!l.duplex) {
                reg_lowlevel(l.dir_stats[0]);
            } else {
                reg_dir(l.dir_stats[1], dir_suffix(l.duplex, 1));
                LinkDirStats merged;
                reg_lowlevel(merged);
                l.merged_ber = merged.ber;
                l.merged_bit_errors = merged.bit_errors;
                l.merged_loss = merged.loss;
                for (unsigned d = 0; d < 2; ++d) {
                    auto shadow = [&](Statistic*& slot, const Statistic* published) {
                        if (!published) return;
                        l.shadows.push_back(std::make_unique<Statistic>(published->owner(), published->name() + dir_suffix(true, d), StatKind::Sample));
                        slot = l.shadows.back().get();
                    };
                    shadow(l.dir_stats[d].ber, l.merged_ber);
                    shadow(l.dir_stats[d].bit_errors, l.merged_bit_errors);
                    shadow(l.dir_stats[d].loss, l.merged_loss);
                }
            }
        } else if (l.kind == LinkKind::Bus) {
            reg_dir(l.dir_stats[0], "");
            reg_lowlevel(l.dir_stats[0]);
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
                t.st.busy = add(o, p + "busy", StatKind::TimeAverage);
                t.st.thr_bits = add(o, p + "throughput (bits/sec)", StatKind::SumPerTime);
                t.st.thr_pkts = add(o, p + "throughput (packets/sec)", StatKind::SumPerTime);
                t.st.util = add(o, p + "utilization", StatKind::TimeAverage);
                t.st.qsize_bits = add(o, p + "queue size (bits)", StatKind::TimeAverage);
                t.st.qsize_pkts = add(o, p + "queue size (packets)", StatKind::TimeAverage);
                t.st.qdelay = add(o, p + "queuing delay (sec)", StatKind::Sample);
                if (ms.kind == LinkKind::Radio) {
                    t.st.closure_n = add(o, p + "# of receiver channels passing closure stage", StatKind::Sample);
                    t.st.closure_pct = add(o, p + "% of receiver channels passing closure stage", StatKind::Sample);
                    t.st.valid_n = add(o, p + "# of receiver channels marked \"valid\" by channel match stage", StatKind::Sample);
                    t.st.valid_pct = add(o, p + "% of receiver channels marked \"valid\" by channel match stage", StatKind::Sample);
                    t.st.noise_n = add(o, p + "# of receiver channels marked \"noise\" by channel match stage", StatKind::Sample);
                    t.st.noise_pct = add(o, p + "% of receiver channels marked \"noise\" by channel match stage", StatKind::Sample);
                    t.st.ignore_n = add(o, p + "# of receiver channels marked \"ignore\" by channel match stage", StatKind::Sample);
                    t.st.ignore_pct = add(o, p + "% of receiver channels marked \"ignore\" by channel match stage", StatKind::Sample);
                }
                if (t.info.link != kNone) t.lst = &links[t.info.link].dir_stats[ms.kind == LinkKind::PointToPoint ? t.dir : 0];
            }
            for (std::uint32_t ch = 0; ch < ms.rx.size(); ++ch) {
                auto& r = ms.rx[ch];
                const std::string o = channel_owner(n, m, ch);
                const std::string p = k + " receiver.";
                r.st.busy = add(o, p + "busy", StatKind::TimeAverage);
                r.st.thr_bits = add(o, p + "throughput (bits/sec)", StatKind::SumPerTime);
                r.st.thr_pkts = add(o, p + "throughput (packets/sec)", StatKind::SumPerTime);
                r.st.util = add(o, p + "utilization", StatKind::TimeAverage);
                r.st.ber = add(o, p + "bit error rate", StatKind::Sample);
                r.st.bit_errors = add(o, p + "bit errors per packet", StatKind::Sample);
                r.st.loss = add(o, p + "packet loss ratio", StatKind::Sample);
                if (ms.kind == LinkKind::Bus) r.st.coll = add(o, p + "collision status", StatKind::Sample);
                if (ms.kind == LinkKind::Radio) {
                    r.st.power = add(o, p + "received power (W)", StatKind::Sample);
                    r.st.snr = add(o, p + "signal/noise ratio (dB)", StatKind::Sample);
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
    if (err) return std::unexpected(*err);
    return {};
}

// Statwire fan-out of the transceiver-published channel statistics, resolved once so the hot
// path never builds names or searches maps.
void Network::Impl::resolve_wires() {
    for (auto& ns : nodes)
        for (auto& ms : ns.modules) {
            if (ms.type == ModuleType::Processor) continue;
            const std::string k(to_string(ms.kind));
            auto wires_of = [&](const std::string& name) {
                auto it = ms.wires_by_stat.find(name);
                return it == ms.wires_by_stat.end() ? std::vector<std::size_t>{} : it->second;
            };
            for (std::uint32_t ch = 0; ch < ms.tx.size(); ++ch) {
                const std::string pfx = "channel [" + std::to_string(ch) + "] " + k + " transmitter.";
                ms.tx[ch].busy_wires = wires_of(pfx + "busy");
            }
            for (std::uint32_t ch = 0; ch < ms.rx.size(); ++ch) {
                const std::string pfx = "channel [" + std::to_string(ch) + "] " + k + " receiver.";
                ms.rx[ch].busy_wires = wires_of(pfx + "busy");
                ms.rx[ch].coll_wires = wires_of(pfx + "collision status");
                ms.rx[ch].power_wires = wires_of(pfx + "received power (W)");
            }
        }
}

void Network::Impl::merge_duplex_stats() {
    for (auto& l : links) {
        if (l.kind != LinkKind::PointToPoint || !l.duplex) continue;
        for (unsigned d = 0; d < 2; ++d) {  // fixed order: independent of the partitioning
            if (l.merged_ber && l.dir_stats[d].ber) l.merged_ber->merge_from(*l.dir_stats[d].ber);
            if (l.merged_bit_errors && l.dir_stats[d].bit_errors) l.merged_bit_errors->merge_from(*l.dir_stats[d].bit_errors);
            if (l.merged_loss && l.dir_stats[d].loss) l.merged_loss->merge_from(*l.dir_stats[d].loss);
        }
    }
}

// ---- ModuleSetup / ModuleContext -----------------------------------------------------------------

Statistic& ModuleSetup::stat(std::string name, StatKind kind) {
    auto& impl = *net_->impl_;
    auto& ms = impl.nodes[node_].modules[module_];
    const std::string owner = impl.nodes[node_].name + "." + ms.name;
    if (Statistic* existing = impl.stats.find(owner, name)) {
        // Re-registration by this module is fine; another module rendering to the same owner is not
        // (two writers on one Statistic would race across partitions). attach() reports it.
        auto it = ms.local_stats.find(name);
        if ((it == ms.local_stats.end() || it->second != existing) && !impl.setup_error)
            impl.setup_error = Error{Errc::Duplicate, "statistic owner collision: '" + owner + "' / '" + name + "' is registered by two modules"};
    }
    // A module's local statistic is written by a MODEL, so it has no value until the model writes
    // one whatever its kind is - the reference's `Traffic Sink.Traffic Received (packets/sec)`, a
    // rate, opens `Undefined` where a link channel's rate opens 0. That is `add`'s default, so
    // nothing is set here; the kernel's own statistics are the ones that override it.
    Statistic& s = impl.stats.add(owner, name, kind);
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

Result<NodeIndex> Network::add_node(std::string name, Position pos, Trajectory trajectory) {
    auto& I = *impl_;
    if (I.attached) return fail(Errc::InvalidArgument, "network already attached");
    if (name.empty()) return fail(Errc::InvalidArgument, "node name must not be empty");
    if (I.node_by_name.contains(name)) return fail(Errc::Duplicate, "node '" + name + "' already exists");
    const auto idx = static_cast<NodeIndex>(I.nodes.size());
    I.node_by_name.emplace(name, idx);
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
    if (I.link_by_name.contains(name)) return fail(Errc::Duplicate, "link '" + name + "' already exists");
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
    I.link_by_name.emplace(name, idx);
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
    if (I.link_by_name.contains(name)) return fail(Errc::Duplicate, "link '" + name + "' already exists");
    if (attrs.ber < 0.0 || attrs.ber > 1.0) return fail(Errc::InvalidArgument, "ber must be in [0,1]");
    if (attrs.bus_delay_s_per_m < 0.0) return fail(Errc::InvalidArgument, "bus delay must be >= 0");
    I.link_by_name.emplace(name, static_cast<LinkIndex>(I.links.size()));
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

namespace {
// Every stage is a std::function: an empty one would throw std::bad_function_call out of a kernel
// handler, so pipelines are validated when installed.
Result<void> check_stages(std::initializer_list<std::pair<const char*, bool>> stages) {
    for (const auto& [name, set] : stages)
        if (!set) return fail(Errc::InvalidArgument, std::string("pipeline stage '") + name + "' is empty");
    return {};
}
Result<void> check_ptp(const PtpPipeline& p) {
    return check_stages({{"txdel", bool(p.txdel)}, {"propdel", bool(p.propdel)}, {"error", bool(p.error)}, {"ecc", bool(p.ecc)}});
}
Result<void> check_bus(const BusPipeline& p) {
    return check_stages({{"txdel", bool(p.txdel)}, {"closure", bool(p.closure)}, {"propdel", bool(p.propdel)}, {"coll", bool(p.coll)},
                         {"error", bool(p.error)}, {"ecc", bool(p.ecc)}});
}
Result<void> check_radio(const RadioPipeline& p) {  // rxgroup may be empty (= every radio receiver)
    return check_stages({{"txdel", bool(p.txdel)}, {"closure", bool(p.closure)}, {"chanmatch", bool(p.chanmatch)}, {"tagain", bool(p.tagain)},
                         {"propdel", bool(p.propdel)}, {"ragain", bool(p.ragain)}, {"power", bool(p.power)}, {"bkgnoise", bool(p.bkgnoise)},
                         {"inoise", bool(p.inoise)}, {"snr", bool(p.snr)}, {"ber", bool(p.ber)}, {"error", bool(p.error)}, {"ecc", bool(p.ecc)}});
}
}  // namespace

Result<void> Network::set_ptp_pipeline(LinkIndex l, PtpPipeline p) {
    auto& I = *impl_;
    if (I.attached) return fail(Errc::InvalidArgument, "network already attached: pipelines must be installed before attach()");
    if (l >= I.links.size()) return fail(Errc::UnknownName, "no such link");
    if (I.links[l].kind != LinkKind::PointToPoint) return fail(Errc::Topology, "link '" + I.links[l].name + "' is not point-to-point");
    if (auto r = check_ptp(p); !r) return r;
    I.links[l].ptp = std::make_shared<PtpPipeline>(std::move(p));
    return {};
}
Result<void> Network::set_bus_pipeline(LinkIndex l, BusPipeline p) {
    auto& I = *impl_;
    if (I.attached) return fail(Errc::InvalidArgument, "network already attached: pipelines must be installed before attach()");
    if (l >= I.links.size()) return fail(Errc::UnknownName, "no such link");
    if (I.links[l].kind != LinkKind::Bus) return fail(Errc::Topology, "link '" + I.links[l].name + "' is not a bus");
    if (auto r = check_bus(p); !r) return r;
    I.links[l].bus = std::make_shared<BusPipeline>(std::move(p));
    return {};
}
Result<void> Network::set_radio_pipeline(RadioPipeline p) {
    if (impl_->attached) return fail(Errc::InvalidArgument, "network already attached: pipelines must be installed before attach()");
    if (auto r = check_radio(p); !r) return r;
    impl_->radio_default = std::make_shared<RadioPipeline>(std::move(p));
    return {};
}
Result<void> Network::set_module_radio_pipeline(NodeIndex n, ModuleIndex m, RadioPipeline p) {
    if (impl_->attached) return fail(Errc::InvalidArgument, "network already attached: pipelines must be installed before attach()");
    if (n >= impl_->nodes.size() || m >= impl_->nodes[n].modules.size()) return fail(Errc::UnknownName, "no such module");
    if (impl_->nodes[n].modules[m].kind != LinkKind::Radio || impl_->nodes[n].modules[m].type == ModuleType::Processor)
        return fail(Errc::Topology, "module is not a radio transceiver");
    if (auto r = check_radio(p); !r) return r;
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
const std::string& Network::node_name(NodeIndex n) const { return impl_->node(n).name; }
std::optional<NodeIndex> Network::find_node(std::string_view name) const {
    auto it = impl_->node_by_name.find(name);
    return it == impl_->node_by_name.end() ? std::nullopt : std::optional<NodeIndex>(it->second);
}
std::size_t Network::module_count(NodeIndex n) const { return impl_->node(n).modules.size(); }
const std::string& Network::module_name(NodeIndex n, ModuleIndex m) const { return impl_->module(n, m).name; }
ModuleType Network::module_type(NodeIndex n, ModuleIndex m) const { return impl_->module(n, m).type; }
LinkKind Network::module_kind(NodeIndex n, ModuleIndex m) const { return impl_->module(n, m).kind; }
std::optional<ModuleIndex> Network::find_module(NodeIndex n, std::string_view name) const {
    if (n >= impl_->nodes.size()) return std::nullopt;
    const auto& mods = impl_->nodes[n].modules;
    for (ModuleIndex i = 0; i < mods.size(); ++i)
        if (mods[i].name == name) return i;
    return std::nullopt;
}
std::size_t Network::link_count() const { return impl_->links.size(); }
const std::string& Network::link_name(LinkIndex l) const { return impl_->link(l).name; }
LinkKind Network::link_kind(LinkIndex l) const { return impl_->link(l).kind; }
const LinkAttrs& Network::link_attrs(LinkIndex l) const { return impl_->link(l).attrs; }
std::optional<LinkIndex> Network::find_link(std::string_view name) const {
    auto it = impl_->link_by_name.find(name);
    return it == impl_->link_by_name.end() ? std::nullopt : std::optional<LinkIndex>(it->second);
}
Position Network::position(NodeIndex n, SimTime t) const {
    (void)impl_->node(n);
    return impl_->position(n, t);
}
const TxChannelInfo& Network::tx_channel(NodeIndex n, ModuleIndex m, std::uint32_t ch) const {
    const auto& ms = impl_->module(n, m);
    assert(ch < ms.tx.size() && "tx channel out of range");
    return ms.tx[ch].info;
}
const RxChannelInfo& Network::rx_channel(NodeIndex n, ModuleIndex m, std::uint32_t ch) const {
    const auto& ms = impl_->module(n, m);
    assert(ch < ms.rx.size() && "rx channel out of range");
    return ms.rx[ch].info;
}
std::uint32_t Network::channel_count(NodeIndex n, ModuleIndex m) const {
    const auto& ms = impl_->module(n, m);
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
    // Several constraints may join the same node pair (parallel links): the kernel keeps one
    // lookahead per directed pair, so declare the smallest delay of the pair.
    std::map<std::pair<NodeIndex, NodeIndex>, SimTime> pair_min;
    for (const auto& c : constraints) {
        if (node_partition[c.a] == node_partition[c.b]) continue;
        const auto key = std::pair{std::min(c.a, c.b), std::max(c.a, c.b)};
        auto [it, inserted] = pair_min.try_emplace(key, c.min_delay);
        if (!inserted && c.min_delay < it->second) it->second = c.min_delay;
    }
    for (const auto& [pr, d] : pair_min) {
        if (auto r = sim.connect(I.nodes[pr.first].kid, I.nodes[pr.second].kid, d); !r) return fail(Errc::Kernel, std::string(kernel::to_string(r.error())));
        if (auto r = sim.connect(I.nodes[pr.second].kid, I.nodes[pr.first].kid, d); !r) return fail(Errc::Kernel, std::string(kernel::to_string(r.error())));
    }

    // Radio receivers must name a modulation curve: the default ber stage would otherwise be error free.
    for (const auto& ns : I.nodes)
        for (const auto& ms : ns.modules) {
            if (ms.type != ModuleType::Receiver || ms.kind != LinkKind::Radio) continue;
            for (std::uint32_t ch = 0; ch < ms.rx.size(); ++ch)
                if (!I.modulations.find(ms.rx[ch].info.attrs.modulation))
                    return fail(Errc::InvalidArgument, "radio receiver " + ns.name + "." + ms.name + " channel " + std::to_string(ch) +
                                                           ": unknown modulation '" + ms.rx[ch].info.attrs.modulation + "'");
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

    if (auto r = I.register_statistics(); !r) return r;
    I.resolve_wires();
    I.attached = true;
    for (NodeIndex n = 0; n < I.nodes.size(); ++n)
        for (ModuleIndex m = 0; m < I.nodes[n].modules.size(); ++m)
            if (I.nodes[n].modules[m].proc) {
                ModuleSetup s = make_setup(n, m);
                I.nodes[n].modules[m].proc->setup(s);
            }
    if (I.setup_error) return std::unexpected(*I.setup_error);
    for (const auto& [o, nm] : I.vector_requests) I.stats.enable_vectors(o, nm, true);
    return {};
}

Result<void> Network::run(kernel::Simulation& sim, SimTime until) {
    return run(sim, until, SimTime{}, {});
}

Result<void> Network::run(kernel::Simulation& sim, SimTime until, SimTime progress_interval,
                          const std::function<void(SimTime)>& on_progress) {
    auto& I = *impl_;
    if (!I.attached) return fail(Errc::InvalidArgument, "attach() first");
    // One-shot: a second run would post the begin interrupts again and fold the per-direction
    // low-level statistics into the published ones twice.
    if (I.ran) return fail(Errc::InvalidArgument, "run() has already been called on this network");
    I.ran = true;
    I.run_start = sim.now();
    I.run_end = until;
    for (const auto& s : I.stats.all()) s->start(I.run_start);
    for (const auto& ns : I.nodes) {
        kernel::Message msg;
        msg.kind = kBegin;
        if (auto r = sim.post(ns.kid, I.run_start, std::move(msg)); !r) return fail(Errc::Kernel, std::string(kernel::to_string(r.error())));
    }
    for (auto& l : I.links)  // shadows of a vector-enabled merged statistic keep their series too
        for (auto& d : l.dir_stats) {
            if (l.merged_ber && d.ber != l.merged_ber) d.ber->enable_vector(l.merged_ber->vector_enabled());
            if (l.merged_bit_errors && d.bit_errors != l.merged_bit_errors) d.bit_errors->enable_vector(l.merged_bit_errors->vector_enabled());
            if (l.merged_loss && d.loss != l.merged_loss) d.loss->enable_vector(l.merged_loss->vector_enabled());
        }
    // Stepping only cuts the run into more windows; the executed event order is the total
    // EventKey order either way, so results are identical with and without progress reporting.
    if (progress_interval.ps() > 0 && on_progress && until > I.run_start) {
        // Saturating, not `t = t + interval`: the caller derives the interval from the duration
        // (the CLI uses duration/100, floored), so the last step can sit past `until`, and for a
        // duration near the end of the int64 picosecond clock the plain addition overflows -
        // signed overflow is undefined, and in practice wrapped to a negative time that the
        // kernel then refused ("event time is in the past"). The final run_until(until) below
        // covers the remainder either way.
        const std::int64_t step = progress_interval.ps();
        for (std::int64_t ps = I.run_start.ps(); ps <= until.ps() - step;) {
            ps += step;  // cannot overflow: the condition guarantees ps + step <= until.ps()
            const SimTime t = SimTime::from_ps(ps);
            if (t >= until) break;
            if (auto r = sim.run_until(t); !r) return fail(Errc::Kernel, std::string(kernel::to_string(r.error())));
            on_progress(t);
        }
    }
    if (auto r = sim.run_until(until); !r) return fail(Errc::Kernel, std::string(kernel::to_string(r.error())));
    if (progress_interval.ps() > 0 && on_progress) on_progress(until);
    for (NodeIndex n = 0; n < I.nodes.size(); ++n)
        for (ModuleIndex m = 0; m < I.nodes[n].modules.size(); ++m)
            if (I.nodes[n].modules[m].proc) {
                ModuleContext ctx = make_context(nullptr, n, m);
                I.nodes[n].modules[m].proc->end(ctx);
            }
    I.merge_duplex_stats();
    for (const auto& ns : I.nodes)
        if (ns.error) return std::unexpected(*ns.error);
    return {};
}

Result<void> Network::write_results(results::RunWriter& w) const { return impl_->stats.write(w, impl_->run_start, impl_->run_end); }

const std::vector<TraceRecord>& Network::trace(NodeIndex n) const { return impl_->node(n).trace; }

std::vector<TraceRecord> Network::merged_trace() const {
    std::vector<TraceRecord> out;
    for (const auto& ns : impl_->nodes) out.insert(out.end(), ns.trace.begin(), ns.trace.end());
    std::sort(out.begin(), out.end(), [](const TraceRecord& x, const TraceRecord& y) {
        return std::tie(x.time, x.node, x.seq) < std::tie(y.time, y.node, y.seq);
    });
    return out;
}

}  // namespace netlab::netmodel
