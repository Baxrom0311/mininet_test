// Determinism: one seed, one set of results, whatever the partition count and the thread count.
// Acceptance test 6 of sim/docs/spec-udp-apps.md section 19, extended to TPAL sessions.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

#include "harness.hpp"
#include "netlab/udp/formats.hpp"

using namespace netlab;
using namespace netlab::udp;
using namespace netlab::udp::testing;
using namespace netlab::process;
using namespace netlab::process::kp;

namespace {
packet::FormatDef gna_format() {
    return {"gna",
            {packet::FieldDef::int_("command", 0), packet::FieldDef::int_("response count", 0),
             packet::FieldDef::int_("response size", 0)}};
}

KpResult<packet::Packet> app_packet(std::uint64_t bits, int command) {
    auto pk = op_pk_create_fmt("gna");
    if (!pk) return pk;
    (void)op_pk_nfd_set_int64(*pk, "command", command);
    (void)op_pk_total_size_set(*pk, bits);
    return pk;
}

// Every statistic sample of every module, in module and registration order, plus the scalars.
// Packet ids are left out on purpose: the packet module hands each partition its own id stream,
// so an id is a function of the partitioning by design, while nothing a result depends on is.
std::string results_digest(const Network& net) {
    std::ostringstream out;
    for (const auto& m : net.modules()) {
        out << "module " << m->hname() << "\n";
        for (const auto& s : m->stats()) {
            out << "  " << s.name << " [" << s.dim_index << "] " << (s.scope == StatScope::Local ? "L" : "G")
                << " n=" << s.samples.size() << "\n";
            for (const auto& smp : s.samples) out << "    " << smp.time.ps() << " " << smp.value << "\n";
        }
    }
    for (const auto& sc : net.scalars()) out << "scalar " << sc.owner << " " << sc.name << " " << sc.value << "\n";
    return out.str();
}

// What the applications saw, in simulation order; several partitions may append concurrently,
// so the log is compared in (time, module, type, code, stream) order.
std::string app_digest(std::vector<AppEvent> log) {
    std::stable_sort(log.begin(), log.end(), [](const AppEvent& a, const AppEvent& b) {
        return std::tie(a.time, a.module, a.type, a.code, a.strm) <
               std::tie(b.time, b.module, b.type, b.code, b.strm);
    });
    std::ostringstream out;
    for (const auto& e : log) {
        out << e.time.ps() << " " << e.module << " " << static_cast<int>(e.type) << " " << e.code << " " << e.strm
            << " " << e.pk_bits;
        if (e.ind) {
            out << " [" << e.ind->event << " " << e.ind->session << " " << e.ind->application_id << " "
                << e.ind->remote_address << " " << e.ind->remote_port << " " << e.ind->interface_received << "]";
        }
        out << "\n";
    }
    return out.str();
}

struct Digest {
    std::string results, apps;
    bool operator==(const Digest&) const = default;
};

// Two client/server pairs. Each client opens a session to a random server of the service (so
// the RNG takes part), sends a burst of datagrams of growing size and closes; each server
// answers every request. With `partitions` > 1 the four nodes are spread over the partitions.
Digest run(std::uint32_t partitions, std::uint32_t threads, std::uint64_t seed = 987654321) {
    NetworkConfig cfg;
    cfg.seed = seed;
    cfg.partitions = partitions;
    cfg.threads = threads;
    Network net(cfg);
    REQUIRE(register_udp(net));
    REQUIRE(net.formats().add(gna_format()));

    std::vector<AppEvent> log;

    auto server_hooks = std::make_shared<AppHooks>();
    server_hooks->log = &log;
    server_hooks->take_packets = false;
    server_hooks->wake_at = SimTime::from_seconds(1);
    server_hooks->on_wake = [](Process& p) {
        const ObjId tpal = dynamic_cast<AppStub&>(p).tpal();
        ServiceRegistration reg;
        reg.protocol = kProtocolUdp;
        reg.service_name = "Voice";
        reg.port = 2000;
        reg.popularity = p.module().hname().find("server_a") != std::string::npos ? 30.0 : 10.0;
        (void)tpal_register_service(tpal, reg);
        OpenRequest req;
        req.protocol = kProtocolUdp;
        req.remote_address = TpalC_Host_Unspec;  // a passive open has no destination yet
        req.service = "Voice";
        req.local_port = 2000;
        req.flags = TPALC_OPT_PASSIVE;
        req.want_indication = false;
        (void)tpal_open(tpal, req);
    };
    server_hooks->on_intrpt = [](Process& p, const Interrupt& in) {
        if (in.type != IntrptType::Stream) return;
        std::uint64_t bits = 0;
        if (auto pk = op_pk_get(in.strm)) {
            bits = pk->size_bits();
            (void)op_pk_destroy(*pk);
        }
        auto ind = tpal_indication();
        if (!ind) return;
        const ObjId tpal = dynamic_cast<AppStub&>(p).tpal();
        auto reply = app_packet(bits * 2, TPALC_CMD_UNDEF);
        if (reply) (void)tpal_send(tpal, ind->session, std::move(*reply));
    };

    auto client_hooks = std::make_shared<AppHooks>();
    client_hooks->log = &log;
    client_hooks->wake_at = SimTime::from_seconds(2);
    client_hooks->on_wake = [](Process& p) {
        const ObjId tpal = dynamic_cast<AppStub&>(p).tpal();
        for (int burst = 0; burst < 3; ++burst) {
            OpenRequest req;
            req.protocol = kProtocolUdp;
            req.remote_address = "";  // a weighted random server: the RNG decides
            req.service = "Voice";
            req.remote_port = 2000;
            req.application_id = static_cast<std::uint64_t>(burst);
            auto r = tpal_open(tpal, req);
            if (!r || !r->ok()) continue;
            // Four packets of growing size; the last one carries CLOSE_CONFIRM, which is how a
            // connectionless application ends a session - in order with the data, unlike an
            // immediate tpal_close, which would close the session before the queued sends run.
            for (int i = 1; i <= 4; ++i) {
                auto pk = app_packet(static_cast<std::uint64_t>(800 * i),
                                     i == 4 ? TPALC_CMD_CLOSE_CONFIRM : TPALC_CMD_UNDEF);
                if (pk) (void)tpal_send(tpal, r->session, std::move(*pk));
            }
        }
    };

    (void)net.models().add("server_app",
                           [server_hooks] { return std::unique_ptr<Process>(std::make_unique<AppStub>(server_hooks)); });
    register_test_models(net, "client_app", client_hooks);

    const auto part = [partitions](std::uint32_t i) -> kernel::PartitionId { return i % partitions; };
    auto c1 = add_node(net, "client_1", "10.0.0.1", "client_app", part(0));
    auto sa = add_node(net, "server_a", "10.0.0.2", "server_app", part(1));
    auto c2 = add_node(net, "client_2", "10.0.0.3", "client_app", part(2));
    auto sb = add_node(net, "server_b", "10.0.0.4", "server_app", part(3));
    link(net, c1, sa, SimTime::from_us(10), 10e6);
    link(net, c1, sb, SimTime::from_us(20), 10e6);
    link(net, c2, sa, SimTime::from_us(30), 10e6);
    link(net, c2, sb, SimTime::from_us(40), 10e6);

    REQUIRE(net.run_until(SimTime::from_seconds(4)));
    CHECK(net.errors().empty());
    CHECK(net.late_cancels() == 0);
    return Digest{results_digest(net), app_digest(log)};
}

Digest run_with_seed(std::uint64_t seed) { return run(1, 1, seed); }

// The statistic header lines of a digest, without any sample values: what exists, not what it
// measured.
std::string stat_names(const std::string& digest) {
    std::ostringstream out;
    std::istringstream in(digest);
    std::string line;
    while (std::getline(in, line)) {
        if (line.starts_with("    ")) continue;  // a sample line
        if (const auto n = line.find(" n="); n != std::string::npos) line.resize(n);
        out << line << "\n";
    }
    return out.str();
}
}  // namespace

TEST_CASE("the same seed gives the same results for every partition and thread count") {
    const Digest base = run(1, 1);
    // There is traffic to compare: the digests are not trivially empty.
    CHECK(base.results.find("UDP.Session Delay (sec)") != std::string::npos);
    CHECK(base.apps.find("server") != std::string::npos);
    CHECK(base.results.size() > 2000);

    struct Case {
        std::uint32_t partitions, threads;
    };
    for (const Case c : {Case{1, 1}, Case{1, 2}, Case{2, 1}, Case{2, 2}, Case{2, 4}, Case{4, 1}, Case{4, 2},
                         Case{4, 4}, Case{4, 8}}) {
        INFO("partitions=" << c.partitions << " threads=" << c.threads);
        const Digest d = run(c.partitions, c.threads);
        CHECK(d.results == base.results);
        CHECK(d.apps == base.apps);
    }
}

TEST_CASE("the seed is what decides the outcome, and it is used") {
    // The weighted server choice is the only draw in this scenario, so some seed must change
    // the result; if none did, the RNG would not be reaching the model at all.
    const Digest base = run_with_seed(987654321);
    bool some_seed_differs = false;
    for (std::uint64_t seed : {std::uint64_t{2}, std::uint64_t{7}, std::uint64_t{99}, std::uint64_t{1234}}) {
        const Digest d = run_with_seed(seed);
        if (d.results != base.results || d.apps != base.apps) some_seed_differs = true;
        // Whatever the seed, the same statistics exist on the same modules.
        CHECK(stat_names(d.results) == stat_names(base.results));
        // ... and a rerun of that seed reproduces it exactly.
        const Digest again = run_with_seed(seed);
        CHECK(again.results == d.results);
        CHECK(again.apps == d.apps);
    }
    CHECK(some_seed_differs);
}

TEST_CASE("one node's port and session assignment is independent of the other nodes") {
    // Both peers run the same code, so each must see the same local ports: TPAL's port counter
    // and session counter are per interface, never global.
    NetworkConfig cfg;
    cfg.seed = 5;
    cfg.partitions = 2;
    cfg.threads = 2;
    Network net(cfg);
    REQUIRE(register_udp(net));
    REQUIRE(net.formats().add(gna_format()));

    std::vector<std::pair<std::string, int>> ports;
    auto hooks = std::make_shared<AppHooks>();
    hooks->wake_at = SimTime::from_seconds(1);
    hooks->on_wake = [&](Process& p) {
        const ObjId tpal = dynamic_cast<AppStub&>(p).tpal();
        for (int i = 0; i < 3; ++i) {
            OpenRequest req;
            req.protocol = kProtocolUdp;
            req.remote_address = "peer_1";
            req.remote_port = 2000;
            req.want_indication = false;
            auto r = tpal_open(tpal, req);
            if (r && r->ok()) {
                std::lock_guard lk(log_mutex());
                ports.emplace_back(p.module().hname(), r->local_port);
            }
        }
    };
    register_test_models(net, "app", hooks);
    auto a = add_node(net, "peer_1", "10.0.0.1", "app", 0);
    auto b = add_node(net, "peer_2", "10.0.0.2", "app", 1);
    link(net, a, b, SimTime::from_us(10), 10e6);
    REQUIRE(net.run_until(SimTime::from_seconds(2)));

    REQUIRE(ports.size() == 6);
    std::sort(ports.begin(), ports.end());
    for (std::size_t i = 0; i < 3; ++i) {
        CHECK(ports[i].second == 1025 + static_cast<int>(i));
        CHECK(ports[i + 3].second == 1025 + static_cast<int>(i));
    }
    CHECK(ports[0].first != ports[3].first);
}

TEST_CASE("data queued on a session that is closed before it is handed down is dropped") {
    // An application that closes a session in the same executive in which it queued data loses
    // that data: the close is a forced, immediate request, while a send is a stream interrupt
    // that runs afterwards and then finds the session closed. Worth pinning down, because it is
    // why a connectionless application ends a session with a CLOSE_CONFIRM packet instead.
    NetworkConfig cfg;
    Network net(cfg);
    REQUIRE(register_udp(net));
    REQUIRE(net.formats().add(gna_format()));

    auto hooks = std::make_shared<AppHooks>();
    hooks->wake_at = SimTime::from_seconds(1);
    hooks->on_wake = [](Process& p) {
        const ObjId tpal = dynamic_cast<AppStub&>(p).tpal();
        OpenRequest req;
        req.protocol = kProtocolUdp;
        req.remote_address = "peer_2";
        req.remote_port = 2000;
        req.want_indication = false;
        auto r = tpal_open(tpal, req);
        REQUIRE(r);
        REQUIRE(r->ok());
        auto pk = app_packet(800, TPALC_CMD_UNDEF);
        REQUIRE(pk);
        CHECK(tpal_send(tpal, r->session, std::move(*pk)));
        CHECK(tpal_close(tpal, r->session));
    };
    register_test_models(net, "app", hooks);
    auto a = add_node(net, "peer_1", "10.0.0.1", "app");
    auto b = add_node(net, "peer_2", "10.0.0.2", "app");
    link(net, a, b, SimTime::from_us(10), 10e6);
    REQUIRE(net.run_until(SimTime::from_seconds(2)));

    // Nothing was sent, and the loss is reported rather than silent.
    CHECK(stat(net, a.tpal, "UDP.Session Send Rate (packets)").empty());
    CHECK(stat(net, a.udp, "UDP.Traffic Sent (Packets/Sec)").empty());
    bool warned = false;
    for (const auto& line : net.logs())
        if (line.find("send data on a closed session") != std::string::npos) warned = true;
    CHECK(warned);
    CHECK(net.errors().empty());
}

namespace {
// One server registering a service and two clients opening a session for it - everything at the
// *same* simulation time, on different partitions. Partitions execute events of the same
// simulation time concurrently, so "is that registration in the table yet" must not be a
// question about threads: an entry becomes visible strictly after the instant it was written.
// The second open, one picosecond later, must therefore see it on every configuration.
struct SameTime {
    std::string digest;
    int opened_at_write_time = 0;
    int opened_one_ps_later = 0;
};

SameTime run_same_time(std::uint32_t partitions, std::uint32_t threads) {
    NetworkConfig cfg;
    cfg.seed = 4242;
    cfg.partitions = partitions;
    cfg.threads = threads;
    Network net(cfg);
    REQUIRE(register_udp(net));

    const SimTime t1 = SimTime::from_seconds(1);
    SameTime out;
    std::vector<AppEvent> log;

    auto server_hooks = std::make_shared<AppHooks>();
    server_hooks->log = &log;
    server_hooks->take_packets = false;
    server_hooks->wake_at = t1;
    server_hooks->on_wake = [](Process& p) {
        ServiceRegistration reg;
        reg.protocol = kProtocolUdp;
        reg.service_name = "Voice";
        reg.port = 2000;
        reg.popularity = 10.0;
        (void)tpal_register_service(dynamic_cast<AppStub&>(p).tpal(), reg);
    };

    const auto open_once = [&out](Process& p, bool later) {
        OpenRequest req;
        req.protocol = kProtocolUdp;
        req.remote_address = TpalC_Host_Random;  // resolved through the service registry
        req.service = "Voice";
        req.remote_port = 2000;
        req.want_indication = false;
        auto r = tpal_open(dynamic_cast<AppStub&>(p).tpal(), req);
        const bool ok = r && r->ok();
        std::lock_guard lk(log_mutex());
        if (later) out.opened_one_ps_later += ok ? 1 : 0;
        else out.opened_at_write_time += ok ? 1 : 0;
    };
    auto client_hooks = std::make_shared<AppHooks>();
    client_hooks->log = &log;
    client_hooks->wake_at = t1;
    client_hooks->on_wake = [&open_once, t1](Process& p) {
        open_once(p, /*later=*/false);
        (void)op_intrpt_schedule_self(t1 + SimTime::from_ps(1), 78);
    };
    client_hooks->on_intrpt = [&open_once](Process& p, const Interrupt& in) {
        if (in.type == IntrptType::Self && in.code == 78) open_once(p, /*later=*/true);
    };

    (void)net.models().add("server_app",
                           [server_hooks] { return std::unique_ptr<Process>(std::make_unique<AppStub>(server_hooks)); });
    register_test_models(net, "client_app", client_hooks);

    const auto part = [partitions](std::uint32_t i) -> kernel::PartitionId { return i % partitions; };
    auto sa = add_node(net, "server_a", "10.0.0.1", "server_app", part(0));
    auto c1 = add_node(net, "client_1", "10.0.0.2", "client_app", part(1));
    auto c2 = add_node(net, "client_2", "10.0.0.3", "client_app", part(2));
    link(net, c1, sa, SimTime::from_us(10), 10e6);
    link(net, c2, sa, SimTime::from_us(20), 10e6);
    REQUIRE(net.run_until(SimTime::from_seconds(2)));
    CHECK(net.errors().empty());
    out.digest = results_digest(net) + app_digest(log);
    return out;
}
}  // namespace

TEST_CASE("a table entry becomes visible strictly after the moment it was written") {
    const SameTime base = run_same_time(1, 1);
    // Neither client can see a registration made at its own simulation time; one picosecond
    // later both see it. That is the rule, and it holds for every partition and thread count.
    CHECK(base.opened_at_write_time == 0);
    CHECK(base.opened_one_ps_later == 2);

    struct Case {
        std::uint32_t partitions, threads;
    };
    for (const Case c : {Case{1, 1}, Case{1, 2}, Case{2, 1}, Case{2, 2}, Case{2, 4}, Case{4, 1}, Case{4, 2},
                         Case{4, 4}, Case{4, 8}}) {
        INFO("partitions=" << c.partitions << " threads=" << c.threads);
        for (int repeat = 0; repeat < 3; ++repeat) {
            const SameTime d = run_same_time(c.partitions, c.threads);
            CHECK(d.opened_at_write_time == 0);
            CHECK(d.opened_one_ps_later == 2);
            CHECK(d.digest == base.digest);
        }
    }
}
