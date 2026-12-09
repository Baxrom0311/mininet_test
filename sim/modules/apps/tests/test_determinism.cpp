// Determinism: the whole application stack (profiles, FTP, Email, Print, Database, Remote
// Login, HTTP, Voice, Video and the custom application running together) must produce
// bit-identical statistics for any partition count and any thread count, and different results
// for a different seed. Also: the traffic a manager generates follows the configured
// distributions (mean and variance with fixed seeds and a justified tolerance).
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <cmath>
#include <string>
#include <vector>

#include "appnet.hpp"

using namespace netlab;
using namespace netlab::apps;
using namespace netlab::apps::testing;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace {

std::vector<AppDefinition> every_application() {
    std::vector<AppDefinition> v;
    {
        AppDefinition d = ftp_app("ftp", "exponential (20)", "exponential (20000)", 0.5);
        v.push_back(d);
    }
    {
        AppDefinition d;
        d.name = "mail";
        d.kind = AppKind::Email;
        d.symbolic_server = default_symbolic_server(AppKind::Email);
        d.email.send_interarrival = "exponential (30)";
        d.email.recv_interarrival = "exponential (30)";
        d.email.email_size = "exponential (1024)";
        d.email.send_group_size = "uniform_int (1, 4)";
        d.email.recv_group_size = "uniform_int (1, 4)";
        v.push_back(d);
    }
    {
        AppDefinition d;
        d.name = "print";
        d.kind = AppKind::Print;
        d.symbolic_server = default_symbolic_server(AppKind::Print);
        d.print.interarrival = "exponential (40)";
        d.print.file_size = "normal (3000, 90000)";
        v.push_back(d);
    }
    {
        AppDefinition d;
        d.name = "db";
        d.kind = AppKind::Database;
        d.symbolic_server = default_symbolic_server(AppKind::Database);
        d.database.transaction_mix = 0.5;
        d.database.interarrival = "exponential (5)";
        d.database.size = "constant (512)";
        v.push_back(d);
    }
    {
        AppDefinition d;
        d.name = "telnet";
        d.kind = AppKind::RemoteLogin;
        d.symbolic_server = default_symbolic_server(AppKind::RemoteLogin);
        d.rlogin.inter_command = "exponential (7)";
        d.rlogin.terminal_traffic = "normal (60, 144)";
        d.rlogin.host_traffic = "normal (25, 25)";
        v.push_back(d);
    }
    {
        AppDefinition d;
        d.name = "web";
        d.kind = AppKind::Http;
        d.symbolic_server = "HTTP Server";
        d.http.version = 1;
        d.http.page_interarrival = "exponential (15)";
        HttpPageRow r0;
        r0.object_size = "constant (500)";
        r0.number_of_objects = "constant (1)";
        HttpPageRow r1;
        r1.object_size = "uniform_int (500, 2000)";
        r1.number_of_objects = "uniform_int (1, 3)";
        d.http.pages = {r0, r1};
        v.push_back(d);
    }
    {
        AppDefinition d;
        d.name = "voip";
        d.kind = AppKind::Voice;
        d.symbolic_server = default_symbolic_server(AppKind::Voice);
        d.tos = 6;
        d.voice.incoming_encoder = d.voice.outgoing_encoder = "G.711 (silence)";
        d.voice.incoming_talk = d.voice.outgoing_talk = "exponential (0.352)";
        d.voice.incoming_silence = d.voice.outgoing_silence = "exponential (0.65)";
        v.push_back(d);
    }
    {
        AppDefinition d;
        d.name = "vconf";
        d.kind = AppKind::Video;
        d.symbolic_server = default_symbolic_server(AppKind::Video);
        d.video.incoming_interarrival = d.video.outgoing_interarrival = "constant (0.1)";
        d.video.incoming_frame_size = d.video.outgoing_frame_size = "constant (17280)";
        v.push_back(d);
    }
    {
        AppDefinition d;
        d.name = "custom";
        d.kind = AppKind::Custom;
        d.symbolic_server = "Custom Server";
        d.custom.transport = "ddp";
        d.custom.tasks.push_back(CustomTaskRow{"task1", 10});
        v.push_back(d);
    }
    return v;
}

std::vector<TaskDef> the_task() {
    PhaseDef p;
    p.name = "p1";
    p.source = "Originating Source";
    p.destination = "Custom Server";
    p.src_dest.initialization_time = "constant (0)";
    p.src_dest.request_count = "constant (3)";
    p.src_dest.interrequest_time = "exponential (2)";
    p.src_dest.packet_size = "exponential (512)";
    p.src_dest.packets_per = "constant (2)";
    p.src_dest.interpacket_time = "constant (0.01)";
    p.dest_src.packet_size = "exponential (1024)";
    p.dest_src.packets_per = "constant (1)";
    p.dest_src.processing_time = "exponential (0.01)";
    TaskDef t;
    t.name = "task1";
    t.phases = {p};
    return {t};
}

// Every profile runs every application at once, repeating until the end.
ProfileDef busy_profile(const std::vector<AppDefinition>& apps, const char* start_time = "constant (100)") {
    ProfileDef p;
    p.name = "Busy";
    p.start_time = start_time;
    p.mode = OperationMode::Simultaneous;
    p.duration = "End of Simulation";
    for (const AppDefinition& a : apps) {
        ProfileAppRow r;
        r.name = a.name;
        r.start_offset = "uniform (0, 5)";
        r.duration = "constant (30)";
        r.repetitions = "constant (2)";
        r.inter_repetition_time = "exponential (20)";
        p.apps.push_back(r);
    }
    return p;
}

struct Digest {
    std::vector<std::pair<std::string, std::vector<std::pair<double, double>>>> stats;
    bool operator==(const Digest&) const = default;
};

struct Placement {
    // Which partition holds the client and which the servers. The default (client 1, servers 0)
    // is the only one the sweep used to exercise; `reversed` puts the client in partition 0 and
    // the servers in partition 1, which is what makes a client session open in the same
    // parallel window as the server's initialisation.
    bool reversed = false;
    const char* start_time = "constant (100)";
    double duration = 400;
};

Digest run_scenario(std::uint64_t seed, std::uint32_t partitions, std::uint32_t threads, Placement pl = {}) {
    const auto apps = every_application();
    Options o;
    o.apps = apps;
    o.profiles = {busy_profile(apps, pl.start_time)};
    o.client_profiles = {"Busy"};
    o.services = {ServiceRow{"All Services", true, 1000000, 1e-6}};
    o.seed = seed;
    o.partitions = partitions;
    o.threads = threads;
    if (pl.reversed) {
        o.client_partition = 0;
        o.server_partition = 1;
    }
    o.sim_duration = pl.duration;
    AppScenario sc(o);
    const ObjId taskcfg = add_task_config(sc.net());
    write_tasks(sc.net(), taskcfg, the_task());
    sc.run(pl.duration);

    Digest d;
    auto take = [&](ObjId mod, const char* name, int dim) {
        std::vector<std::pair<double, double>> v;
        for (const auto& s : sc.stat(mod, name, dim)) v.push_back({s.time.seconds(), s.value});
        d.stats.push_back({std::string(name) + "@" + std::to_string(mod), std::move(v)});
    };
    for (int dim = 0; dim < 2; ++dim) {
        take(sc.client.app, "Client Ftp.Download Response Time (sec)", dim);
        take(sc.client.app, "Client Ftp.Upload Response Time (sec)", dim);
        take(sc.client.app, "Client Email.Traffic Sent (bytes/sec)", dim);
        take(sc.client.app, "Client Print.File Size (bytes)", dim);
        take(sc.client.app, "Client DB Query.Response Time (sec)", dim);
        take(sc.client.app, "Client Remote Login.Response Time (sec)", dim);
        take(sc.client.app, "Client Http.Page Response Time (seconds)", dim);
        take(sc.client.app, "Voice Calling Party.Packet End-to-End Delay (sec)", dim);
        take(sc.client.app, "Video Calling Party.Traffic Sent (bytes/sec)", dim);
        take(sc.client.app, "p1.Request Response Round Trip Time (seconds)", dim);
        take(sc.server.app, "Server Ftp.Task Processing Time (sec)", dim);
        take(sc.server.app, "Server Http.Traffic Sent (bytes/sec)", dim);
    }
    take(sc.client.app, "Voice Application.MOS Value", process::kStatIndexNone);
    take(sc.server.app, "Server Performance.Load (tasks/sec)", process::kStatIndexNone);
    take(sc.client.tpal, "DDP.Session Delay (sec)", process::kStatIndexNone);
    take(sc.server.tpal, "DDP.Session Send Rate (bytes)", process::kStatIndexNone);
    // The run must be clean, and the message log is part of the digest: op_sim_error(Warning)
    // goes to the log, not to errors(), so a run in which every session silently failed to
    // open would otherwise digest exactly like a healthy one.
    d.stats.push_back({"errors", {{static_cast<double>(sc.net().errors().size()), 0}}});
    for (const std::string& line : sc.net().logs()) d.stats.push_back({"log:" + line, {}});
    return d;
}

// Names the first statistic whose samples differ, so a failure says where.
std::string first_difference(const Digest& a, const Digest& b) {
    if (a.stats.size() != b.stats.size()) return "different number of statistics";
    for (std::size_t i = 0; i < a.stats.size(); ++i) {
        if (a.stats[i].first != b.stats[i].first) return "statistic order differs at " + a.stats[i].first;
        const auto& va = a.stats[i].second;
        const auto& vb = b.stats[i].second;
        if (va.size() != vb.size())
            return a.stats[i].first + ": " + std::to_string(va.size()) + " vs " + std::to_string(vb.size()) +
                   " samples";
        for (std::size_t j = 0; j < va.size(); ++j)
            if (va[j] != vb[j])
                return a.stats[i].first + ": sample " + std::to_string(j) + " (t=" + std::to_string(va[j].first) +
                       " v=" + std::to_string(va[j].second) + ") vs (t=" + std::to_string(vb[j].first) +
                       " v=" + std::to_string(vb[j].second) + ")";
    }
    return {};
}

// The number of errors the digest recorded, and the number of log lines it carries.
double digest_errors(const Digest& d) {
    for (const auto& [name, v] : d.stats)
        if (name == "errors" && !v.empty()) return v[0].first;
    return -1;
}
// Log lines that mean an application silently did not run. A few benign lines are expected
// (a packet still in flight when its session closed, a self interrupt of a process that has
// already destroyed itself), so the check names the signatures of the defects instead of
// demanding an empty log.
std::string digest_bad_log(const Digest& d) {
    static constexpr std::string_view kBad[] = {"data for a closed session", "session open failed",
                                                "no server for service", "host not found for service",
                                                "cannot create"};
    for (const auto& [name, v] : d.stats) {
        if (!name.starts_with("log:")) continue;
        for (std::string_view bad : kBad)
            if (name.find(bad) != std::string::npos) return name;
    }
    return {};
}

std::size_t sample_count(const Digest& d) {
    std::size_t n = 0;
    for (const auto& [name, v] : d.stats) n += v.size();
    return n;
}

}  // namespace

TEST_CASE("the whole application stack is identical across partitions and threads",
          "[determinism]") {
    const Digest base = run_scenario(2024, 1, 1);
    INFO("samples: " << sample_count(base));
    REQUIRE(sample_count(base) > 2000);
    CHECK(digest_errors(base) == 0);
    CHECK(digest_bad_log(base).empty());
    for (auto [p, t] : {std::pair{1u, 2u}, std::pair{1u, 4u}, std::pair{1u, 8u}, std::pair{2u, 1u},
                        std::pair{2u, 2u}, std::pair{2u, 4u}, std::pair{2u, 8u}, std::pair{4u, 1u},
                        std::pair{4u, 2u}, std::pair{4u, 4u}, std::pair{4u, 8u}}) {
        INFO("partitions " << p << " threads " << t);
        const Digest r = run_scenario(2024, p, t);
        INFO(first_difference(base, r));
        CHECK(r == base);
    }
    const Digest other = run_scenario(2025, 1, 1);
    CHECK_FALSE(other == base);
}

TEST_CASE("the application stack is identical with the client and the servers swapped",
          "[determinism]") {
    // The shipped scaffolding always put the client in partition 1 and the servers in
    // partition 0, so the sweep never exercised the placement in which a client event of the
    // first window can precede the server's registration in another partition.
    const Placement pl{/*reversed=*/true, "constant (100)"};
    const Digest base = run_scenario(31, 1, 1, pl);
    REQUIRE(sample_count(base) > 2000);
    CHECK(digest_errors(base) == 0);
    CHECK(digest_bad_log(base).empty());
    for (auto [p, t] : {std::pair{2u, 1u}, std::pair{2u, 4u}, std::pair{4u, 2u}, std::pair{4u, 8u}}) {
        INFO("partitions " << p << " threads " << t);
        const Digest r = run_scenario(31, p, t, pl);
        INFO(first_difference(base, r));
        CHECK(r == base);
    }
}

TEST_CASE("a profile that starts at t = 0 is reproducible across partitions", "[determinism]") {
    // Every session of this scenario opens inside the very first parallel window, which is
    // where the TPAL service list and the address map used to be written while another
    // partition was already reading them: 50 runs of the identical configuration then produced
    // two different results. With both registries derived by load_configuration before the run
    // there is nothing left to race.
    // A short run: the race was in the first parallel window, so nothing is gained by
    // simulating 400 s of it 20 times over.
    const Placement pl{/*reversed=*/true, "constant (0)", /*duration=*/60};
    const Digest base = run_scenario(99, 4, 8, pl);
    REQUIRE(sample_count(base) > 200);
    CHECK(digest_errors(base) == 0);
    CHECK(digest_bad_log(base).empty());
    for (int i = 0; i < 20; ++i) {
        const Digest r = run_scenario(99, 4, 8, pl);
        INFO("repeat " << i << ": " << first_difference(base, r));
        CHECK(r == base);
    }
    for (auto [p, t] : {std::pair{1u, 1u}, std::pair{2u, 1u}, std::pair{2u, 8u}, std::pair{4u, 2u}}) {
        INFO("partitions " << p << " threads " << t);
        const Digest r = run_scenario(99, p, t, pl);
        INFO(first_difference(base, r));
        CHECK(r == base);
    }
}

TEST_CASE("FTP inter-request times and file sizes follow their distributions", "[statistics]") {
    // 20 independent replications with fixed seeds; the tolerance is four standard errors of
    // the replication means plus a one percent backstop.
    std::vector<double> gaps, sizes;
    for (std::uint64_t seed = 0; seed < 20; ++seed) {
        Options o;
        o.apps = {ftp_app("ftp", "exponential (5)", "exponential (10000)", 1.0)};
        ProfileDef p = one_app_profile("P", "ftp", "constant (10)", "constant (0)");
        p.apps[0].duration = "constant (500)";
        o.profiles = {p};
        o.client_profiles = {"P"};
        o.services = {ServiceRow{"All Services", true, 10000000, 0.0}};
        o.segment_bits = 1e9;  // one packet per transfer: one sample per file
        o.seed = 1000 + seed;
        o.sim_duration = 600;
        AppScenario sc(o);
        sc.run(600);
        REQUIRE(sc.net().errors().empty());
        std::vector<double> starts;
        for (const auto& s : sc.stat(sc.client.app, "Client Ftp.Traffic Sent (bytes/sec)", 0))
            if (s.value == 512) starts.push_back(s.time.seconds());
        REQUIRE(starts.size() > 50);
        for (std::size_t i = 1; i < starts.size(); ++i) gaps.push_back(starts[i] - starts[i - 1]);
        for (double v : sc.values(sc.client.app, "Client Ftp.Download File Size (bytes)", 0)) sizes.push_back(v);
    }
    auto mean = [](const std::vector<double>& v) {
        double s = 0;
        for (double x : v) s += x;
        return s / static_cast<double>(v.size());
    };
    auto stddev = [&](const std::vector<double>& v) {
        const double m = mean(v);
        double ss = 0;
        for (double x : v) ss += (x - m) * (x - m);
        return std::sqrt(ss / static_cast<double>(v.size() - 1));
    };
    const double gap_mean = mean(gaps);
    const double gap_sd = stddev(gaps);
    const double gap_se = gap_sd / std::sqrt(static_cast<double>(gaps.size()));
    INFO("inter-request mean " << gap_mean << " sd " << gap_sd << " n " << gaps.size());
    CHECK_THAT(gap_mean, WithinAbs(5.0, std::max(4 * gap_se, 0.05)));
    // the exponential distribution's standard deviation equals its mean
    CHECK_THAT(gap_sd, WithinRel(5.0, 0.08));

    const double size_mean = mean(sizes);
    const double size_sd = stddev(sizes);
    const double size_se = size_sd / std::sqrt(static_cast<double>(sizes.size()));
    INFO("file size mean " << size_mean << " sd " << size_sd << " n " << sizes.size());
    CHECK_THAT(size_mean, WithinAbs(10000.0, std::max(4 * size_se, 100.0)));
    CHECK_THAT(size_sd, WithinRel(10000.0, 0.08));
}

TEST_CASE("email group sizes and mail sizes follow their distributions", "[statistics]") {
    std::vector<double> mails;
    int groups = 0;
    for (std::uint64_t seed = 0; seed < 10; ++seed) {
        Options o;
        AppDefinition d;
        d.name = "mail";
        d.kind = AppKind::Email;
        d.symbolic_server = default_symbolic_server(AppKind::Email);
        d.email.send_interarrival = "exponential (5)";
        d.email.recv_interarrival = "None";  // no receive traffic
        d.email.email_size = "exponential (2000)";
        d.email.send_group_size = "uniform_int (1, 5)";
        o.apps = {d};
        ProfileDef p = one_app_profile("P", "mail", "constant (10)", "constant (0)");
        p.apps[0].duration = "constant (400)";
        o.profiles = {p};
        o.client_profiles = {"P"};
        o.services = {ServiceRow{"All Services", true, 10000000, 0.0}};
        o.segment_bits = 1e9;
        o.seed = 500 + seed;
        o.sim_duration = 500;
        AppScenario sc(o);
        sc.run(500);
        REQUIRE(sc.net().errors().empty());
        for (double v : sc.values(sc.client.app, "Client Email.Traffic Sent (bytes/sec)", 0))
            if (v > 0 && v != 16) mails.push_back(v);
        groups += static_cast<int>(sc.values(sc.client.app, "Client Email.Upload Response Time (sec)", 0).size());
    }
    REQUIRE(groups > 400);
    REQUIRE(mails.size() > 1000);
    double sum = 0;
    for (double v : mails) sum += v;
    const double m = sum / static_cast<double>(mails.size());
    INFO("mail size mean " << m << " of " << mails.size() << " mails in " << groups << " groups");
    // exponential (2000) rounded up to whole bytes
    CHECK_THAT(m, WithinRel(2000.0, 0.08));
    // uniform_int (1, 5) has mean 3: the mails per group
    const double per_group = static_cast<double>(mails.size()) / groups;
    CHECK_THAT(per_group, WithinAbs(3.0, 0.2));
}
