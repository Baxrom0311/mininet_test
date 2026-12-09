// Partitioned execution must reproduce the single-threaded run bit for bit.
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <map>

#include "test_helpers.hpp"

using namespace nmtest;

namespace {
// Chain hop: generates its own packets (random size from the node rng) alternating left/right, and
// forwards traffic from the left to the right and vice versa. Stream 0 = right link, 1 = left link.
class ChainHop : public ProcessBehaviour {
public:
    ChainHop(bool has_left, bool has_right, SimTime interval) : left_(has_left), right_(has_right), interval_(interval) {}
    void setup(ModuleSetup& s) override {
        sunk_ = &s.stat("Hop.Packets Sunk (packets/sec)", StatKind::SumPerTime);
        delay_ = &s.stat("Hop.End-to-End Delay (sec)", StatKind::Sample);
    }
    void begin(ModuleContext& c) override { c.schedule_self(interval_, 0); }
    void on_self(ModuleContext& c, std::uint32_t, std::uint64_t) override {
        const auto size = static_cast<std::uint64_t>(c.rng().uniform_int(64, 4000));
        auto pk = packet::Packet::abstract(c.ids(), c.now(), size);
        const bool go_right = (n_++ % 2 == 0);
        if (go_right && right_) (void)c.send(0, std::move(pk));
        else if (!go_right && left_) (void)c.send(1, std::move(pk));
        else sink(c, pk);
        c.schedule_self(interval_, 0);
    }
    void on_packet(ModuleContext& c, unsigned in_stream, packet::Packet p) override {
        // in 0: from the right -> continue left; in 1: from the left -> continue right
        if (in_stream == 0 && left_) (void)c.send(1, std::move(p));
        else if (in_stream == 1 && right_) (void)c.send(0, std::move(p));
        else sink(c, p);
    }

private:
    void sink(ModuleContext& c, const packet::Packet& p) {
        sunk_->record(c.now(), 1.0);
        delay_->record(c.now(), (c.now() - p.creation_time()).seconds());
    }
    bool left_, right_;
    SimTime interval_;
    std::uint64_t n_ = 0;
    Statistic* sunk_ = nullptr;
    Statistic* delay_ = nullptr;
};

struct RunResult {
    std::vector<TraceRecord> trace;
    std::map<std::string, double> scalars;
    std::uint64_t events = 0;
};

RunResult run_chain(std::uint32_t partitions, std::uint32_t threads, std::size_t n_nodes = 16) {
    Network net(777);
    std::vector<NodeIndex> nodes;
    std::vector<ModuleIndex> txr, rxr, txl, rxl;
    for (std::size_t i = 0; i < n_nodes; ++i) {
        const bool left = i > 0, right = i + 1 < n_nodes;
        auto n = *net.add_node("n" + std::to_string(i), Position{static_cast<double>(i) * 1000.0, 0, 0});
        auto hop = *net.add_processor(n, "hop", std::make_unique<ChainHop>(left, right, SimTime::from_us(700 + 37 * static_cast<std::int64_t>(i))));
        TxChannelAttrs ta;
        ta.data_rate_bps = 1e7;
        auto tR = *net.add_transmitter(n, "txR", LinkKind::PointToPoint, {ta});
        auto rR = *net.add_receiver(n, "rxR", LinkKind::PointToPoint, {RxChannelAttrs{}});
        auto tL = *net.add_transmitter(n, "txL", LinkKind::PointToPoint, {ta});
        auto rL = *net.add_receiver(n, "rxL", LinkKind::PointToPoint, {RxChannelAttrs{}});
        REQUIRE(net.add_stream(n, StreamSpec{hop, 0, tR, 0}));
        REQUIRE(net.add_stream(n, StreamSpec{hop, 1, tL, 0}));
        REQUIRE(net.add_stream(n, StreamSpec{rR, 0, hop, 0}));
        REQUIRE(net.add_stream(n, StreamSpec{rL, 0, hop, 1}));
        nodes.push_back(n);
        txr.push_back(tR);
        rxr.push_back(rR);
        txl.push_back(tL);
        rxl.push_back(rL);
    }
    for (std::size_t i = 0; i + 1 < n_nodes; ++i) {
        LinkAttrs la;
        la.delay = SimTime::from_us(50 + static_cast<std::int64_t>(i));
        la.ber = 1e-5;
        REQUIRE(net.add_ptp_link("l" + std::to_string(i), Endpoint{nodes[i], txr[i], rxr[i]}, Endpoint{nodes[i + 1], txl[i + 1], rxl[i + 1]}, la));
    }
    net.enable_trace(true);
    auto part = partition_network(net, partitions);
    std::uint32_t used = 0;
    for (auto p : part) used = std::max(used, p + 1);
    kernel::Simulation sim(kernel::Config{used, threads});
    REQUIRE(net.attach(sim, part));
    REQUIRE(net.run(sim, SimTime::from_ms(200)));
    RunResult r;
    r.trace = net.merged_trace();
    for (const auto& s : net.stats().all()) r.scalars[s->owner() + "|" + s->name()] = s->scalar(net.run_start(), net.run_end());
    r.events = sim.events_executed();
    REQUIRE(sim.partitions() == used);
    return r;
}

bool same_scalars(const std::map<std::string, double>& a, const std::map<std::string, double>& b) {
    if (a.size() != b.size()) return false;
    for (auto ia = a.begin(), ib = b.begin(); ia != a.end(); ++ia, ++ib) {
        if (ia->first != ib->first) return false;
        const bool both_nan = std::isnan(ia->second) && std::isnan(ib->second);
        if (!both_nan && ia->second != ib->second) return false;  // bit-identical, not approximately equal
    }
    return true;
}
}  // namespace

TEST_CASE("16-node chain: partitioned/threaded runs reproduce the sequential trace exactly", "[determinism]") {
    auto base = run_chain(1, 1);
    REQUIRE(base.trace.size() > 2000);
    for (auto [parts, threads] : {std::pair{4u, 1u}, std::pair{4u, 4u}, std::pair{8u, 4u}, std::pair{16u, 8u}}) {
        auto r = run_chain(parts, threads);
        REQUIRE(r.events == base.events);
        REQUIRE(r.trace.size() == base.trace.size());
        for (std::size_t i = 0; i < r.trace.size(); ++i) {
            REQUIRE(r.trace[i].time == base.trace[i].time);
            REQUIRE(r.trace[i].node == base.trace[i].node);
            REQUIRE(r.trace[i].what == base.trace[i].what);
            REQUIRE(r.trace[i].packet == base.trace[i].packet);
        }
        REQUIRE(same_scalars(r.scalars, base.scalars));
    }
}

TEST_CASE("partition constraints: distance-based links, mobility and radio force co-location", "[determinism]") {
    Network net(1);
    auto a = add_ptp_host(net, "A", std::make_unique<behaviours::Sink>(), std::make_unique<behaviours::Sink>(), {0, 0, 0});
    auto traj = *Trajectory::make({{SimTime::from_seconds(1), {10, 0, 0}}});
    auto b = add_ptp_host(net, "B", std::make_unique<behaviours::Sink>(), std::make_unique<behaviours::Sink>(), {3000, 4000, 0}, 0, 0, traj);
    auto c = add_ptp_host(net, "C", std::make_unique<behaviours::Sink>(), std::make_unique<behaviours::Sink>(), {6000, 8000, 0});
    LinkAttrs dist;
    dist.distance_based = true;
    dist.propagation_speed_mps = 2e8;
    REQUIRE(net.add_ptp_link("ab", Endpoint{a.node, a.tx, kNone}, Endpoint{b.node, kNone, b.rx}, dist, false));
    REQUIRE(net.add_ptp_link("ca", Endpoint{c.node, c.tx, kNone}, Endpoint{a.node, kNone, a.rx}, dist, false));
    auto cons = net.partition_constraints();
    REQUIRE(cons.size() == 2);
    REQUIRE(cons[0].min_delay == SimTime{});             // B moves: zero lookahead
    REQUIRE(cons[1].min_delay == SimTime::from_us(50));  // 10000 m / 2e8 m/s, both ends static
    auto part = partition_network(net, 3);
    REQUIRE(part[a.node] == part[b.node]);
    REQUIRE(part[a.node] != part[c.node]);
    REQUIRE(run_network(net, SimTime::from_ms(1), 3, 2));
}
