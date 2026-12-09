#pragma once
// A recording `AsHost`: everything the engine asks of the node, captured in order, with a tiny
// timer wheel. It is what makes DUAL, the metric, summarisation, the message assembly and the
// failure paths testable without building a network.
#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "netlab/eigrp/engine.hpp"

namespace netlab::eigrp::testing {

struct FibCall {
    FibOp op = FibOp::Add;
    Ipv4Prefix prefix{};
    Ipv4Address next_hop{};
    std::int32_t out_iface = -1;
    double metric = 0;
    bool external = false;
    std::uint32_t admin = 0;
    bool null0 = false;
};

struct LogCall {
    LogKind kind = LogKind::Error;
    std::string text;
};

struct StatCall {
    AsStat stat = AsStat::SentBits;
    double value = 0;
};

// One scheduled timer.
struct FakeTimer {
    std::uint64_t id = 0;
    SimTime at{};
    int code = 0;
    bool cancelled = false;
    bool fired = false;
};

class FakeHost final : public AsHost {
public:
    SimTime now() const override { return now_; }
    double uniform(double limit) override {
        // Deterministic and reproducible: the engine's only random draw is the start-time jitter.
        uniform_calls++;
        return limit * 0.5;
    }

    void fib(const FibRequest& r) override {
        fib_calls.push_back(FibCall{r.op, r.prefix, r.next_hop, r.out_iface, r.metric, r.external, r.admin,
                                    r.null0});
        switch (r.op) {
            case FibOp::Add: {
                auto& hops = table[r.prefix];
                auto it = std::find_if(hops.begin(), hops.end(),
                                       [&](const FibCall& c) { return c.next_hop == r.next_hop; });
                if (it == hops.end()) {
                    hops.push_back(fib_calls.back());
                } else {
                    *it = fib_calls.back();
                }
                break;
            }
            case FibOp::Update: {
                auto& hops = table[r.prefix];
                if (hops.empty()) {
                    hops.push_back(fib_calls.back());
                } else {
                    auto it = std::find_if(hops.begin(), hops.end(),
                                           [&](const FibCall& c) { return c.next_hop == r.next_hop; });
                    if (it == hops.end()) {
                        hops.front() = fib_calls.back();
                    } else {
                        *it = fib_calls.back();
                    }
                }
                break;
            }
            case FibOp::DeleteNextHop: {
                auto& hops = table[r.prefix];
                hops.erase(std::remove_if(hops.begin(), hops.end(),
                                          [&](const FibCall& c) { return c.next_hop == r.next_hop; }),
                           hops.end());
                if (hops.empty()) table.erase(r.prefix);
                break;
            }
            case FibOp::RouteDelete: table.erase(r.prefix); break;
        }
    }

    std::int32_t port_of(Ipv4Address next_hop) const override {
        const auto it = ports.find(next_hop.value());
        return it == ports.end() ? -1 : it->second;
    }

    void send(const OutMessage& m) override { sent.push_back(m); }

    Timer schedule(SimTime at, int code) override {
        FakeTimer t;
        t.id = ++next_timer_;
        t.at = at;
        t.code = code;
        timers.push_back(t);
        return Timer{t.id, at, code};
    }
    void cancel(const Timer& t) override {
        for (FakeTimer& f : timers) {
            if (f.id == t.id) f.cancelled = true;
        }
    }
    bool pending(const Timer& t) const override {
        for (const FakeTimer& f : timers) {
            if (f.id != t.id) continue;
            return !f.cancelled && !f.fired && f.at > now_;
        }
        return false;
    }

    void stat(AsStat s, double v) override { stats.push_back(StatCall{s, v}); }
    bool stat_collected(AsStat s) const override { return collected.contains(s); }
    void log(LogKind k, std::string text) override { logs.push_back(LogCall{k, std::move(text)}); }
    void convergence_event() override { ++convergence_events; }
    bool trace_active(std::string_view label) const override {
        return std::find(traces.begin(), traces.end(), std::string(label)) != traces.end();
    }
    void trace(std::string_view label, std::string text) override {
        trace_lines.emplace_back(std::string(label), std::move(text));
    }
    void internal_error(std::string text) override { internal_errors.push_back(std::move(text)); }

    // ---- test helpers ------------------------------------------------------------------------
    void advance_to(SimTime t) { now_ = t; }
    void advance(double seconds) { now_ = now_ + SimTime::from_seconds(seconds); }
    // The earliest timer that is still live, or nullopt.
    std::optional<FakeTimer> next_timer() const {
        std::optional<FakeTimer> best;
        for (const FakeTimer& f : timers) {
            if (f.cancelled || f.fired) continue;
            if (!best.has_value() || f.at < best->at || (f.at == best->at && f.id < best->id)) best = f;
        }
        return best;
    }
    // Marks a timer as fired and moves the clock to it.
    void fire(std::uint64_t id) {
        for (FakeTimer& f : timers) {
            if (f.id != id) continue;
            f.fired = true;
            now_ = f.at;
        }
    }
    std::size_t count(Opcode op) const {
        return static_cast<std::size_t>(std::count_if(sent.begin(), sent.end(),
                                                      [&](const OutMessage& m) { return m.opcode == op; }));
    }
    std::size_t fib_count(const Ipv4Prefix& p) const {
        const auto it = table.find(p);
        return it == table.end() ? 0 : it->second.size();
    }
    void clear_sent() { sent.clear(); }

    std::vector<FibCall> fib_calls;
    std::map<Ipv4Prefix, std::vector<FibCall>> table;
    std::map<std::uint32_t, std::int32_t> ports;  // next hop -> interface index
    std::vector<OutMessage> sent;
    std::vector<FakeTimer> timers;
    std::vector<StatCall> stats;
    std::vector<LogCall> logs;
    std::vector<std::pair<std::string, std::string>> trace_lines;
    std::vector<std::string> internal_errors;
    std::vector<std::string> traces;  // the active trace labels
    std::set<AsStat> collected{AsStat::SentBits, AsStat::SentPkts, AsStat::RcvdBits, AsStat::RcvdPkts};
    std::size_t convergence_events = 0;
    std::size_t uniform_calls = 0;

private:
    SimTime now_{};
    std::uint64_t next_timer_ = 0;
};

// ---- scenario shorthands -----------------------------------------------------------------------

inline Ipv4Address addr(std::string_view s) { return Ipv4Address::parse(s).value(); }
inline Ipv4Prefix prefix(std::string_view s) { return Ipv4Prefix::parse(s).value(); }

// One interface: address with prefix length, data rate in bit/s.
inline IfaceInit iface(std::int32_t index, std::string_view address, unsigned length, double rate,
                       bool runs_eigrp = true) {
    IfaceInit f;
    f.index = index;
    f.name = "IF" + std::to_string(index);
    f.addr = addr(address);
    f.prefix = Ipv4Prefix{f.addr, length};
    f.mtu = 1500;
    f.link_bandwidth = rate;
    f.reliability = 1.0;
    f.runs_eigrp = runs_eigrp;
    return f;
}

inline IfaceInit loopback(std::int32_t index, std::string_view address) {
    IfaceInit f = iface(index, address, 32, 0.0, false);
    f.loopback = true;
    return f;
}

inline IfaceConfig row(std::string_view name) {
    IfaceConfig c;
    c.name = std::string(name);
    c.runs_eigrp = true;
    return c;
}

// An engine with its host, interfaces and connected networks ready.
struct Fixture {
    FakeHost host;
    AsConfig cfg;
    Deviations dev;
    std::vector<IfaceInit> ifaces;
    std::vector<IfaceConfig> rows;
    std::vector<std::pair<ConfigLog, AttrKind>> config_log;
    std::unique_ptr<AsEngine> eng;

    explicit Fixture(std::vector<IfaceInit> ifs, AsConfig c = {}, Deviations d = {})
        : cfg(std::move(c)), dev(d), ifaces(std::move(ifs)) {
        cfg.process_id = 100;
        cfg.as_id = kAsIdSameAsProcessId;
        cfg.router_id = ifaces.empty() ? Ipv4Address{} : ifaces.front().addr;
        for (const IfaceInit& f : ifaces) rows.push_back(row(f.name));
        for (const IfaceInit& f : ifaces) host.ports[f.addr.value()] = f.index;
    }

    // Builds the engine and runs the start-up sequence of spec 3.2 step 7.
    AsEngine& start() {
        eng = std::make_unique<AsEngine>(cfg, dev, host);
        eng->interfaces_init(ifaces, rows, config_log);
        eng->tables_conn_ntwrk_init();
        eng->manual_summary_addr_tables_add();
        eng->passive_ifaces_read(config_log);
        eng->auto_summary_init_start();
        eng->summary_init_complete();
        return *eng;
    }

    // A neighbour discovered on `intf` at `address`, with the Hello exchange it triggers.
    void discover(std::int32_t intf, std::string_view address, double hold = kDefaultHoldTime) {
        RxMessage rx;
        rx.opcode = Opcode::Hello;
        rx.src_addr = addr(address);
        rx.iface_received = ifaces[static_cast<std::size_t>(intf)].addr;
        rx.total_bits = kPacketHeaderSize + kParametersTlvSize;
        ParametersTlv p;
        p.value = hold;
        rx.params = p;
        host.ports[rx.src_addr.value()] = intf;
        const RxPrepared r = eng->prepare_receive(rx);
        eng->hello_process(r.src_addr, r.intf_index, *rx.params);
    }

    // Lets a neighbour's hold timer expire and runs the hold-timeout handler, which is how a
    // neighbour is lost without the interface going down (spec 6.4).
    void expire_neighbour(std::int32_t intf, std::string_view address) {
        const Interface& f = eng->interfaces().at(intf);
        const auto i = f.neighbour_index(addr(address));
        if (!i.has_value()) return;
        host.fire(f.neighbours[*i].hold_timer.id);
        eng->neighbor_down_process(eng->hold_code(intf));
    }

    // A route TLV as a neighbour would advertise it.
    static RouteTlv tlv(std::string_view dest, unsigned length, std::string_view next_hop, double cost,
                        double delay = 0, double bandwidth = 0, int hops = 0) {
        RouteTlv t;
        t.destination = addr(dest);
        t.prefix_length = length;
        t.next_hop = addr(next_hop);
        t.cost = cost;
        t.m.delay = delay;
        t.m.bandwidth = bandwidth;
        t.m.reliability = kMaxReliability;
        t.m.load = 0;
        t.m.mtu = 1500;
        t.hopcount = hops;
        return t;
    }

    // The per-packet interface measurements the indication ICI carries (spec 7.3, 15.2).
    static IfaceSample sample(double speed, double load, double reliability = 1.0, double mtu = 1500) {
        IfaceSample s;
        s.iface_speed = speed;
        s.iface_load = load;
        s.iface_reliability = reliability;
        s.iface_mtu = mtu;
        s.valid = true;
        return s;
    }

    // Delivers an Update / Query / Reply from `src` on `intf`.
    void receive(Opcode op, std::int32_t intf, std::string_view src, std::vector<RouteTlv> tlvs,
                 IfaceSample s = {}) {
        RxMessage rx;
        rx.opcode = op;
        rx.src_addr = addr(src);
        rx.iface_received = ifaces[static_cast<std::size_t>(intf)].addr;
        rx.sample = s;
        rx.tlvs = std::move(tlvs);
        rx.total_bits = kPacketHeaderSize + kInternalRouteTlvSize * rx.tlvs.size();
        const RxPrepared r = eng->prepare_receive(rx);
        if (r.opcode == Opcode::Invalid) return;
        switch (op) {
            case Opcode::Update:
                if (r.have_neighbour) eng->update_process(r.tlvs, r.intf_index, r.neighbour_index);
                break;
            case Opcode::Query:
                if (r.have_neighbour) {
                    eng->query_process(r.tlvs, r.intf_index, r.src_addr, r.neighbour_index);
                }
                break;
            case Opcode::Reply:
                if (r.have_neighbour) eng->reply_process(r.tlvs, r.intf_index);
                break;
            default: break;
        }
    }

    const Destination* dest(std::string_view p) const {
        const auto i = eng->topology().find(prefix(p), DestType::Explicit);
        return i.has_value() ? &eng->topology().at(*i) : nullptr;
    }
    const Destination* summary(std::string_view p) const {
        const auto i = eng->topology().find(prefix(p), DestType::Summary);
        return i.has_value() ? &eng->topology().at(*i) : nullptr;
    }
};

}  // namespace netlab::eigrp::testing
