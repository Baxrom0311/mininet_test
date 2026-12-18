// Regression tests for the defects three independent reviewers found in this module. Each case
// names the behaviour it pins down and fails on the code as it was before the fix.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "appnet.hpp"
#include "netlab/apps/media.hpp"
#include "netlab/apps/traf_gen.hpp"
#include "netlab/process/models.hpp"

using namespace netlab;
using namespace netlab::apps;
using namespace netlab::apps::testing;
using Catch::Matchers::WithinAbs;

namespace {

int count_logs(const process::Network& n, std::string_view needle) {
    int c = 0;
    for (const std::string& line : n.logs())
        if (line.find(needle) != std::string::npos) ++c;
    return c;
}

Options one_app(AppDefinition app, double duration, double overhead = 0.0) {
    Options o;
    o.apps = {app};
    ProfileDef p = one_app_profile("P", app.name, "constant (100)", "constant (0)");
    if (duration > 0) p.apps[0].duration = "constant (" + std::to_string(duration) + ")";
    o.profiles = {p};
    o.client_profiles = {"P"};
    o.services = {ServiceRow{"All Services", true, 1000000, overhead}};
    return o;
}

AppDefinition voice_def(std::string name, std::string encoder) {
    AppDefinition d;
    d.name = std::move(name);
    d.kind = AppKind::Voice;
    d.symbolic_server = default_symbolic_server(AppKind::Voice);
    d.tos = 6;
    d.voice.incoming_encoder = encoder;
    d.voice.outgoing_encoder = encoder;
    d.voice.frames_per_packet = 1;
    d.voice.incoming_talk = "constant (10)";
    d.voice.outgoing_talk = "constant (10)";
    d.voice.incoming_silence = "constant (0.1)";
    d.voice.outgoing_silence = "constant (0.1)";
    return d;
}

AppDefinition video_def(std::string name) {
    AppDefinition d;
    d.name = std::move(name);
    d.kind = AppKind::Video;
    d.symbolic_server = default_symbolic_server(AppKind::Video);
    d.video.incoming_interarrival = "constant (0.1)";
    d.video.outgoing_interarrival = "constant (0.1)";
    d.video.incoming_frame_size = "constant (1000)";
    d.video.outgoing_frame_size = "constant (1000)";
    return d;
}

AppDefinition http_def(std::string name, std::vector<HttpPageRow> pages, int pipelined) {
    AppDefinition d;
    d.name = std::move(name);
    d.kind = AppKind::Http;
    d.http.version = 1;
    d.http.page_interarrival = "constant (10)";
    d.http.pages = std::move(pages);
    d.http.pipelined_requests = pipelined;
    d.http.max_idle_period = "constant (10)";
    d.http.initial_repeat_probability = 1.0;
    d.http.pages_per_server = "constant (0)";
    d.symbolic_server = "HTTP Server";
    return d;
}

HttpPageRow page_row(std::string size, std::string count) {
    HttpPageRow r;
    r.object_size = std::move(size);
    r.number_of_objects = std::move(count);
    r.location = "HTTP Server";
    return r;
}

}  // namespace

// ---- correctness, major: the explicit CLOSE packet must reach the peer ------------------------

TEST_CASE("a voice call's CLOSE packet leaves the node and reaches the called party",
          "[media][voice][regression]") {
    // `session_send` posts a scheduled stream interrupt, `session_close` runs TPAL's CLOSE
    // request synchronously: sending the CLOSE and closing in the same executive threw the
    // packet away in the sender's own TPAL ("tpal: data for a closed session").
    Options o = one_app(voice_def("voip", "G.711"), 1.0);
    o.link_delay = SimTime::from_ms(5);
    AppScenario sc(o);
    sc.run(200);
    CHECK(sc.net().errors().empty());
    CHECK(count_logs(sc.net(), "data for a closed session") == 0);
    // The CLOSE packet is one byte, and it is the only one-byte packet of the call. TPAL writes
    // its session statistics only for a packet it really sends, so a CLOSE the sender's own
    // TPAL destroyed never appeared here.
    auto one_byte = [&](ObjId tpal, const char* name) {
        const auto v = sc.values(tpal, name);
        return std::count(v.begin(), v.end(), 1.0);
    };
    CHECK(one_byte(sc.client.tpal, "DDP.Session Send Rate (bytes)") == 1);
    CHECK(one_byte(sc.server.tpal, "DDP.Session Receive Rate (bytes)") == 1);
    // The called party does not echo a CLOSE packet: it closes its own session when the
    // caller's CLOSE arrives (`receive_enter`'s kCmdClose branch, which was dead code on the
    // wire before the fix).
    CHECK(one_byte(sc.server.tpal, "DDP.Session Send Rate (bytes)") == 0);
    // At most one packet can still be in flight when the caller's session closes (the called
    // party stops as soon as the CLOSE arrives, one link delay later); before the fix the
    // called party kept streaming for the whole first_delay + link_delay tail.
    CHECK(count_logs(sc.net(), "no session for an arriving packet") <= 1);
}

TEST_CASE("a video call's CLOSE packet leaves the node and reaches the called party",
          "[media][video][regression]") {
    Options o = one_app(video_def("vconf"), 1.0);
    o.link_delay = SimTime::from_ms(5);
    AppScenario sc(o);
    sc.run(200);
    CHECK(sc.net().errors().empty());
    CHECK(count_logs(sc.net(), "data for a closed session") == 0);
    const auto sent = sc.values(sc.client.tpal, "DDP.Session Send Rate (bytes)");
    CHECK(std::count(sent.begin(), sent.end(), 1.0) == 1);
    const auto got = sc.values(sc.server.tpal, "DDP.Session Receive Rate (bytes)");
    CHECK(std::count(got.begin(), got.end(), 1.0) == 1);
    CHECK(count_logs(sc.net(), "no session for an arriving packet") <= 1);
}

// ---- correctness, major: HTTP `Number of Pipelined Requests` = 0 ------------------------------

TEST_CASE("HTTP pipelining limits of 0 and -1 both mean every object of the page",
          "[http][regression]") {
    // `0 < 0` was false for the very first object, so no inline object was ever requested, the
    // page never completed and every page interarrival counted as a user cancellation.
    for (int pipelined : {0, -1}) {
        AppDefinition app =
            http_def("web", {page_row("constant (500)", "constant (1)"), page_row("constant (300)", "constant (3)")},
                     pipelined);
        Options o = one_app(app, -1);
        o.segment_bits = 1e7;
        AppScenario sc(o);
        sc.run(200);
        INFO("pipelined = " << pipelined);
        CHECK(sc.net().errors().empty());
        const auto pages = sc.values(sc.client.app, "Client Http.Downloaded Pages", 0);
        const auto cancelled = sc.values(sc.client.app, "Client Http.Cancelled Pages", 0);
        CHECK(pages.size() >= 8);
        CHECK(cancelled.empty());
        const auto objects = sc.values(sc.client.app, "Client Http.Downloaded Objects", 0);
        CHECK(objects.size() == 4 * pages.size());
    }
}

TEST_CASE("HTTP 1.1 requests the inline objects in batches of at most N", "[http][regression]") {
    // The shipped pipelining test only checked the totals, which are the same whether the limit
    // is honoured or ignored. Here the request instants are grouped: a batch is only sent once
    // the previous batch's responses are back, so the groups are at least a round trip apart.
    auto request_groups = [](int pipelined) {
        AppDefinition app = http_def(
            "web", {page_row("constant (500)", "constant (1)"), page_row("constant (300)", "constant (5)")},
            pipelined);
        app.http.page_interarrival = "constant (1000)";  // exactly one page
        Options o = one_app(app, 15);
        o.segment_bits = 1e7;
        o.link_delay = SimTime::from_ms(20);
        AppScenario sc(o);
        sc.run(200);
        REQUIRE(sc.net().errors().empty());
        std::vector<double> times;
        for (const auto& s : sc.stat(sc.client.app, "Client Http.Traffic Sent (bytes/sec)", 0))
            if (s.value == 350) times.push_back(s.time.seconds());
        std::vector<int> groups;
        for (std::size_t i = 0; i < times.size(); ++i) {
            if (i == 0 || times[i] - times[i - 1] > 1e-6)
                groups.push_back(1);
            else
                ++groups.back();
        }
        return groups;
    };
    // the header object alone, then the five inline objects in batches of at most N
    CHECK(request_groups(2) == std::vector<int>{1, 2, 2, 1});
    CHECK(request_groups(1) == std::vector<int>{1, 1, 1, 1, 1, 1});
    CHECK(request_groups(3) == std::vector<int>{1, 3, 2});
    CHECK(request_groups(-1) == std::vector<int>{1, 5});
    CHECK(request_groups(0) == std::vector<int>{1, 5});
}

// ---- correctness, major: one Task Processing Time sample per completed job --------------------

TEST_CASE("Task Processing Time is written once per job, not once per response packet",
          "[apps][server][regression]") {
    SECTION("an email receive group of three") {
        AppDefinition d;
        d.name = "mail";
        d.kind = AppKind::Email;
        d.symbolic_server = default_symbolic_server(AppKind::Email);
        d.email.send_interarrival = "None";
        d.email.recv_interarrival = "constant (1000)";
        d.email.email_size = "constant (500)";
        d.email.send_group_size = "constant (1)";
        d.email.recv_group_size = "constant (3)";
        Options o = one_app(d, -1);
        AppScenario sc(o);
        sc.run(300);
        CHECK(sc.net().errors().empty());
        // one request -> one job -> three response packets -> exactly one sample
        const auto task = sc.values(sc.server.app, "Server Email.Task Processing Time (sec)", 0);
        CHECK(task.size() == 1);
        const auto perf = sc.values(sc.server.app, "Server Performance.Task Processing Time (sec)");
        CHECK(perf.size() == 1);
        // and the job occupancy is a step: 1 when the job is created, 0 when it is destroyed
        const auto load = sc.values(sc.server.app, "Server Performance.Load (requests/sec)");
        REQUIRE(load.size() == 2);
        CHECK(load[0] == 1.0);
        CHECK(load[1] == 0.0);
        const auto times = sc.times(sc.server.app, "Server Performance.Load (requests/sec)");
        CHECK(times[1] > times[0]);  // the service time elapsed in between
    }
    SECTION("a remote login command with an echo and a host response") {
        AppDefinition d;
        d.name = "telnet";
        d.kind = AppKind::RemoteLogin;
        d.symbolic_server = default_symbolic_server(AppKind::RemoteLogin);
        d.rlogin.inter_command = "constant (1000)";
        d.rlogin.terminal_traffic = "constant (60)";
        d.rlogin.host_traffic = "constant (25)";
        Options o = one_app(d, -1);
        AppScenario sc(o);
        sc.run(300);
        CHECK(sc.net().errors().empty());
        const auto task = sc.values(sc.server.app, "Server Remote Login.Task Processing Time (sec)", 0);
        CHECK(task.size() == 1);
    }
}

// ---- correctness, major: the server `Overhead` is a double, not a formatted string -----------

TEST_CASE("the server Overhead survives values below the sixth decimal", "[apps][server][regression]") {
    // Round-tripping the overhead through std::to_string ("%f", six decimals) truncated every
    // value below 5e-7 to zero and rounded the rest.
    auto measured = [](double overhead) {
        Options o = one_app(ftp_app("ftp", "constant (10000)", "constant (50000)", 1.0), -1, overhead);
        AppScenario sc(o);
        sc.run(300);
        const auto task = sc.values(sc.server.app, "Server Ftp.Task Processing Time (sec)", 0);
        REQUIRE(task.size() == 1);
        return task[0];
    };
    // the service time is 50000 / 1e6 = 0.05 s plus a normal(m, m^2/100) draw
    const double base = 0.05;
    const double small = measured(1e-7);
    CHECK(small > base);                                 // the overhead did not vanish
    CHECK_THAT(small, WithinAbs(base + 1e-7, 1e-7));     // within 10 sigma of the mean
    const double mid = measured(1.5e-6);
    CHECK_THAT(mid, WithinAbs(base + 1.5e-6, 1e-6));
    CHECK_THAT(measured(0.0), WithinAbs(base, 1e-15));   // no overhead: just the transfer time
}

// ---- correctness, major: a bad task name must not stall the custom application ----------------

TEST_CASE("an unknown task name does not stall the rest of the custom application",
          "[custom][regression]") {
    PhaseDef p;
    p.name = "ph";
    p.source = "Originating Source";
    p.destination = "Custom Server";
    p.start_after = "Previous Phase";
    p.src_dest.initialization_time = "constant (0)";
    p.src_dest.request_count = "constant (1)";
    p.src_dest.interrequest_time = "constant (1)";
    p.src_dest.packet_size = "constant (512)";
    p.src_dest.packets_per = "constant (1)";
    p.src_dest.interpacket_time = "constant (0)";
    p.dest_src.packet_size = "constant (256)";
    p.dest_src.packets_per = "constant (1)";
    p.dest_src.interpacket_time = "constant (0)";
    p.dest_src.processing_time = "constant (0)";
    TaskDef good;
    good.name = "good";
    good.phases = {p};

    AppDefinition app;
    app.name = "custom";
    app.kind = AppKind::Custom;
    app.symbolic_server = "Custom Server";
    app.custom.ordering = TaskOrdering::SerialOrdered;
    app.custom.transport = "ddp";
    app.custom.tasks = {CustomTaskRow{"typo", 10}, CustomTaskRow{"good", 10}};

    Options o;
    o.apps = {app};
    ProfileDef prof = one_app_profile("P", app.name, "constant (100)", "constant (0)");
    prof.apps[0].duration = "End of Last Task";
    o.profiles = {prof};
    o.client_profiles = {"P"};
    o.services = {ServiceRow{"All Services", true, 1000000, 0.0}};
    AppScenario sc(o);
    const ObjId taskcfg = add_task_config(sc.net());
    write_tasks(sc.net(), taskcfg, {good});
    sc.run(400);

    // the unknown task is reported ...
    CHECK(count_logs(sc.net(), "unknown task") == 1);
    // ... the valid task still runs ...
    const auto rtt = sc.values(sc.client.app, "ph.Request Response Round Trip Time (seconds)", 0);
    CHECK(rtt.size() == 1);
    // ... and the application instance completes, so the profile row can close
    const auto response = sc.values(sc.client.app, "Custom Application.Application Response Time (seconds)", 0);
    CHECK(response.size() == 1);
    CHECK(sc.values(sc.client.app, "good.Task Response Time (seconds)", 0).size() == 1);
}

// ---- correctness, minor: `Previous Phase` must not overtake its predecessor -------------------

TEST_CASE("a Previous Phase phase starts only after its predecessor completed",
          "[custom][regression]") {
    // Layout {0: Previous Phase, 1: Previous Phase, 2: Application Starts}: phase 2 is short and
    // finishes first. Counting finished phases then started phase 1 while phase 0 still ran.
    auto make_phase = [](const char* name, const char* start_after, int requests, double processing) {
        PhaseDef p;
        p.name = name;
        p.source = "Originating Source";
        p.destination = "Custom Server";
        p.start_after = start_after;
        p.src_dest.initialization_time = "constant (0)";
        p.src_dest.request_count = "constant (" + std::to_string(requests) + ")";
        p.src_dest.interrequest_time = "constant (1)";
        p.src_dest.packet_size = "constant (512)";
        p.src_dest.packets_per = "constant (1)";
        p.src_dest.interpacket_time = "constant (0)";
        p.dest_src.packet_size = "constant (256)";
        p.dest_src.packets_per = "constant (1)";
        p.dest_src.interpacket_time = "constant (0)";
        p.dest_src.processing_time = "constant (" + std::to_string(processing) + ")";
        return p;
    };
    TaskDef t;
    t.name = "task1";
    t.phases = {make_phase("slow0", "Previous Phase", 4, 1.0), make_phase("after0", "Previous Phase", 1, 0.0),
                make_phase("early2", "Application Starts", 1, 0.0)};

    AppDefinition app;
    app.name = "custom";
    app.kind = AppKind::Custom;
    app.symbolic_server = "Custom Server";
    app.custom.transport = "ddp";
    app.custom.tasks = {CustomTaskRow{"task1", 10}};

    Options o;
    o.apps = {app};
    ProfileDef prof = one_app_profile("P", app.name, "constant (100)", "constant (0)");
    prof.apps[0].duration = "End of Last Task";
    o.profiles = {prof};
    o.client_profiles = {"P"};
    o.services = {ServiceRow{"All Services", true, 1000000, 0.0}};
    AppScenario sc(o);
    const ObjId taskcfg = add_task_config(sc.net());
    write_tasks(sc.net(), taskcfg, {t});
    sc.run(400);
    CHECK(sc.net().errors().empty());

    const auto early = sc.times(sc.client.app, "early2.Request Response Round Trip Time (seconds)", 0);
    const auto slow = sc.times(sc.client.app, "slow0.Request Response Round Trip Time (seconds)", 0);
    const auto after = sc.times(sc.client.app, "after0.Request Response Round Trip Time (seconds)", 0);
    REQUIRE(early.size() == 1);
    REQUIRE(slow.size() == 4);
    REQUIRE(after.size() == 1);
    CHECK(early[0] < slow.back());          // phase 2 really did finish first
    CHECK(after[0] > slow.back());          // phase 1 waited for phase 0 all the same
    CHECK(sc.values(sc.client.app, "task1.Task Response Time (seconds)", 0).size() == 1);
}

// ---- correctness, minor: overlapping requests on the destination side ------------------------

TEST_CASE("the Concurrent request/response pattern keeps one state per request in flight",
          "[custom][regression]") {
    // Two packets per request and per response, an interrequest time shorter than the response
    // pacing: the next request arrives while the previous response is still going out. A single
    // per-peer record then changed the in-flight response's size and packet count underneath it.
    PhaseDef p;
    p.name = "ph";
    p.source = "Originating Source";
    p.destination = "Custom Server";
    p.start_after = "Previous Phase";
    p.pattern = ReqRespPattern::Concurrent;
    p.src_dest.initialization_time = "constant (0)";
    p.src_dest.request_count = "constant (4)";
    p.src_dest.interrequest_time = "constant (0.05)";
    p.src_dest.packet_size = "constant (512)";
    p.src_dest.packets_per = "constant (2)";
    p.src_dest.interpacket_time = "constant (0.001)";
    p.dest_src.packet_size = "constant (256)";
    p.dest_src.packets_per = "constant (2)";
    p.dest_src.interpacket_time = "constant (0.2)";  // longer than the interrequest time
    p.dest_src.processing_time = "constant (0.01)";
    p.end_when = PhaseEnd::FinalResponseArrivesAtSource;
    TaskDef t;
    t.name = "task1";
    t.phases = {p};

    AppDefinition app;
    app.name = "custom";
    app.kind = AppKind::Custom;
    app.symbolic_server = "Custom Server";
    app.custom.transport = "ddp";
    app.custom.tasks = {CustomTaskRow{"task1", 10}};

    Options o;
    o.apps = {app};
    ProfileDef prof = one_app_profile("P", app.name, "constant (100)", "constant (0)");
    prof.apps[0].duration = "End of Last Task";
    o.profiles = {prof};
    o.client_profiles = {"P"};
    o.services = {ServiceRow{"All Services", true, 1000000, 0.0}};
    o.segment_bits = 1e7;
    AppScenario sc(o);
    const ObjId taskcfg = add_task_config(sc.net());
    write_tasks(sc.net(), taskcfg, {t});
    sc.run(400);
    CHECK(sc.net().errors().empty());

    // four requests of 2 x 512 bytes
    const auto req = sc.values(sc.client.app, "ph.Request Size (bytes)", 0);
    REQUIRE(req.size() == 4);
    for (double v : req) CHECK(v == 2 * 512);
    // and exactly one response of 2 x 256 bytes per request, on the destination side
    const auto resp = sc.values(sc.server.app, "ph.Response Size (bytes)", 0);
    REQUIRE(resp.size() == 4);
    for (double v : resp) CHECK(v == 2 * 256);
    // 4 requests x 2 packets sent, 4 responses x 2 packets back
    int response_packets = 0;
    for (const auto& s : sc.stat(sc.client.tpal, "DDP.Session Receive Rate (packets)"))
        if (s.value == 1) ++response_packets;
    CHECK(response_packets == 8);
}

// ---- correctness, minor: the MOS dejitter test compares arrival instants ---------------------

TEST_CASE("a long arrival gap is a dejitter loss even when the delay does not grow",
          "[media][voice][regression]") {
    MosSession s;
    MosEnvironment env;
    env.name = "Land phone - Quiet room";
    s.init(&env, 0, "G.711", 1, 0.02, 0.02);
    const double dejitter = s.dejitter_delay();
    REQUIRE(dejitter > 0.1);
    // 10 ms apart, constant delay: nothing is lost
    double t = 0;
    for (int i = 0; i < 50; ++i) {
        (void)s.on_packet(0.061, t, i);
        t += 0.01;
    }
    CHECK(s.dejitter_loss_rate() == 0.0);
    // one packet arrives a full second late while its *delay* stays the same, which a
    // delay-difference test cannot see
    t += 1.0;
    (void)s.on_packet(0.061, t, 50);
    CHECK(s.dejitter_loss_rate() > 0.0);
    // a delay that drops back must not be counted as a loss (the sign used to flip)
    MosSession s2;
    s2.init(&env, 0, "G.711", 1, 0.02, 0.02);
    double u = 0;
    (void)s2.on_packet(0.5, u, 0);
    u += 0.01;
    (void)s2.on_packet(0.061, u, 1);
    CHECK(s2.dejitter_loss_rate() == 0.0);
}

// ---- correctness, minor: bursty_source must only react to its own self interrupts ------------

TEST_CASE("a packet arriving at a bursty_source does not restart its ON/OFF cycle",
          "[trafgen][regression]") {
    // Stream interrupts carry code 0, which is kCodeStart, so a condition that tests the code
    // alone took every arriving packet for a START and restarted the cycle from the arrival
    // instant. The real model's own macros read
    // `(intrpt_type == OPC_INTRPT_SELF && intrpt_code == ...)`, and it has no default
    // transition either, so an interrupt it does not expect is an error - which is what must
    // happen instead of a silent restart.
    struct Result {
        std::vector<double> times;
        std::size_t errors = 0;
    };
    auto on_times = [](bool feed) {
        process::Network net(process::NetworkConfig{.seed = 5, .partitions = 1, .threads = 1});
        register_models(net, std::make_shared<AppsEnv>());
        process::models::register_std_models(net.models());
        const ObjId node = *net.add_node("station", 0);
        process::ModuleAttrs ga;
        ga.process_model = "bursty_source";
        const ObjId gen = *net.add_module(node, "generator", process::ModuleKind::Processor, ga);
        process::ModuleAttrs sa;
        sa.process_model = "sink";
        const ObjId sink = *net.add_module(node, "sink", process::ModuleKind::Processor, sa);
        (void)net.add_stream(gen, sink, process::StreamAttrs{.src_index = 0, .dest_index = 0});
        if (feed) {
            // a simple_source feeding the generator's input stream from t = 10 every second
            process::ModuleAttrs fa;
            fa.process_model = "simple_source";
            const ObjId feeder = *net.add_module(node, "feeder", process::ModuleKind::Processor, fa);
            net.set_attr(feeder, "Packet Interarrival Time", process::AttrValue{std::string("constant (1.0)")});
            net.set_attr(feeder, "Start Time", process::AttrValue{2.0});  // before the ON/OFF start
            (void)net.add_stream(feeder, gen, process::StreamAttrs{.src_index = 0, .dest_index = 0});
        }
        net.set_attr(gen, "Start Time", process::AttrValue{std::string("constant (5.0)")});
        net.set_attr(gen, "ON State Time", process::AttrValue{std::string("constant (10.0)")});
        net.set_attr(gen, "OFF State Time", process::AttrValue{std::string("constant (90.0)")});
        net.set_attr(gen, "Interarrival Time", process::AttrValue{std::string("constant (1.0)")});
        net.set_attr(gen, "Packet Size", process::AttrValue{std::string("constant (1024)")});
        (void)net.run_until(SimTime::from_seconds(260));
        Result r;
        r.errors = net.errors().size();
        if (const auto* v = net.local_stat(gen, "Traffic Source.Traffic Sent (packets)"))
            for (const auto& s : *v) r.times.push_back(s.time.seconds());
        return r;
    };
    const Result quiet = on_times(false);
    const Result fed = on_times(true);
    REQUIRE(quiet.times.size() >= 20);
    CHECK(quiet.errors == 0);
    CHECK_THAT(quiet.times[0], WithinAbs(95.0, 1e-9));
    // The packet that arrives at t = 2 must not be taken for the START interrupt: the ON period
    // may not begin at 2 + 90 = 92. (With the code-only conditions it did.)
    for (double t : fed.times) CHECK(t >= 95.0);
    // and the unexpected interrupt is reported rather than acted on
    CHECK(fed.errors > 0);
}

// ---- fidelity, minor: a Print server registers no Traffic Sent statistics --------------------

TEST_CASE("a Print server has no Traffic Sent statistics", "[apps][server][regression]") {
    AppDefinition d;
    d.name = "print";
    d.kind = AppKind::Print;
    d.symbolic_server = default_symbolic_server(AppKind::Print);
    d.print.interarrival = "constant (50)";
    d.print.file_size = "constant (3000)";
    Options o = one_app(d, -1);
    AppScenario sc(o);
    sc.run(300);
    CHECK(sc.net().errors().empty());
    // the received side is there and carries samples
    CHECK_FALSE(sc.stat(sc.server.app, "Server Print.Traffic Received (bytes/sec)", 0).empty());
    // the sent side is not registered at all (the real model guards it with strcmp(.., "Print"))
    CHECK(sc.net().local_stat(sc.server.app, "Server Print.Traffic Sent (bytes/sec)", 0) == nullptr);
    CHECK(sc.net().local_stat(sc.server.app, "Server Print.Traffic Sent (packets/sec)", 0) == nullptr);
    // (the global `Print.Traffic Sent` twin still exists: the *client* writes it.)
}

// ---- fidelity, major: the shipped HTTP and Voice symbol rows ---------------------------------

TEST_CASE("the shipped symbol rows carry the real attribute values", "[config][regression]") {
    AppDefinition http;
    http.name = "web";
    http.kind = AppKind::Http;
    REQUIRE(apply_app_symbol(http, "HTTP 1.1"));
    CHECK(http.http.version == 1);
    CHECK(http.http.max_connections == 2);          // the row sets 2; the attribute default is 4
    CHECK(http.http.max_idle_period == "constant (10)");
    CHECK(http.http.pipelined_requests == -1);      // untouched by the row
    CHECK(http.http.request_size == "constant (350)");

    AppDefinition http10;
    http10.name = "web10";
    http10.kind = AppKind::Http;
    REQUIRE(apply_app_symbol(http10, "HTTP 1.0"));
    CHECK(http10.http.version == 0);
    CHECK(http10.http.max_idle_period == "None");
    CHECK(http10.http.request_size == "constant (350)");
    CHECK(http10.http.max_connections == 4);        // the attribute default

    // `Initial Repeat Probability`: the attribute default is the symbol `Browse` = 0.6
    CHECK(HttpDef{}.initial_repeat_probability == 0.6);

    // P1 and P3: a Page Properties row carries only the attributes it names, and the record says
    // how many that is. Row 0 of `Light Browsing` has an attribute count of 2 and row 1 a count
    // of 1, so row 1 sets `Object Size` and nothing else; `Searching` is the mirror image, its row
    // 1 setting `Number of Objects` and nothing else. The attributes the rows leave alone keep the
    // element's own declared defaults -- `constant (5)` for the count, the symbol `Medium Image`
    // for the size, which the symbol table resolves to uniform_int (500, 2000).
    AppDefinition light;
    light.name = "light";
    light.kind = AppKind::Http;
    REQUIRE(apply_app_symbol(light, "Light Browsing"));
    REQUIRE(light.http.pages.size() == 2);
    CHECK(light.http.pages[0].object_size == "constant (500)");
    CHECK(light.http.pages[0].number_of_objects == "constant (1)");  // row 0 names both
    CHECK(light.http.pages[1].object_size == "uniform_int (10, 400)");  // `Small Image`
    CHECK(light.http.pages[1].number_of_objects == "constant (5)");     // row 1 names only the size

    AppDefinition search;
    search.name = "search";
    search.kind = AppKind::Http;
    REQUIRE(apply_app_symbol(search, "Searching"));
    REQUIRE(search.http.pages.size() == 2);
    CHECK(search.http.pages[1].number_of_objects == "constant (2)");       // row 1 names only this
    CHECK(search.http.pages[1].object_size == "uniform_int (500, 2000)");  // `Medium Image`
    CHECK(search.http.initial_repeat_probability == 0.3);                  // symbol `Search`

    // The members' own defaults already agreed with the reference; it was the transcribed rows
    // that overrode them, which is why this is worth pinning from both sides.
    CHECK(HttpPageRow{}.number_of_objects == "constant (5)");
    CHECK(HttpPageRow{}.object_size == "uniform_int (500, 2000)");

    // the misspelled shipped voice symbol resolves
    AppDefinition gsm;
    gsm.name = "v";
    gsm.kind = AppKind::Voice;
    REQUIRE(apply_app_symbol(gsm, "GSM Qualtiy and Silence Suppressed"));
    CHECK(gsm.voice.outgoing_encoder == "GSM FR (silence)");
    CHECK(gsm.tos == 0);  // no Type of Service row
    AppDefinition pcm;
    pcm.name = "v2";
    pcm.kind = AppKind::Voice;
    REQUIRE(apply_app_symbol(pcm, "PCM Quality Speech"));
    CHECK(pcm.tos == 6);  // Interactive Voice

    // Ie row 0 - the row mos_init reads for the G.711 family - is 11/40/10 in every shipped
    // environment; the 0/30/15 constants are the no-environment fallback only
    for (const MosEnvironment& e : all_conversation_environments()) {
        CHECK(e.g711_g1 == 11);
        CHECK(e.g711_g2 == 40);
        CHECK(e.g711_g3 == 10);
    }
}

TEST_CASE("the gna packet format carries voice and video attributes in separate fields",
          "[config][regression]") {
    process::Network net(process::NetworkConfig{.seed = 1, .partitions = 1, .threads = 1});
    register_models(net, std::make_shared<AppsEnv>());
    const auto fmt = net.formats().find("gna");
    REQUIRE(fmt);
    bool voice = false, video = false, merged = false;
    for (const auto& f : fmt->fields()) {
        if (f.name == "voice attributes") voice = true;
        if (f.name == "video attributes") video = true;
        if (f.name == "attributes") merged = true;
    }
    CHECK(voice);
    CHECK(video);
    CHECK_FALSE(merged);
}

// ---- performance: nothing grows with the simulated time --------------------------------------

TEST_CASE("a long repeating FTP profile keeps the session and instance stores bounded",
          "[apps][performance][regression]") {
    // TPAL only ever appended session records, and the instance stores only ever grew, so both
    // the memory and the per-packet lookup cost grew linearly with the simulated time.
    auto sizes = [](double duration) {
        Options o;
        o.apps = {ftp_app("ftp", "constant (0.5)", "constant (2000)", 1.0)};
        ProfileDef p = one_app_profile("P", "ftp", "constant (1)", "constant (0)");
        p.apps[0].duration = "constant (5)";
        p.apps[0].repetitions = "Unlimited";
        p.apps[0].inter_repetition_time = "constant (1)";
        p.duration = "End of Simulation";
        o.profiles = {p};
        o.client_profiles = {"P"};
        o.services = {ServiceRow{"All Services", true, 1000000, 0.0}};
        o.sim_duration = duration;
        AppScenario sc(o);
        sc.run(duration);
        REQUIRE(sc.net().errors().empty());
        tpal::TpalRoot* client_tpal = sc.tpal_root(sc.client);
        tpal::TpalRoot* server_tpal = sc.tpal_root(sc.server);
        ClsvrMgr* client = sc.clsvr(sc.client);
        REQUIRE(client_tpal);
        REQUIRE(server_tpal);
        REQUIRE(client);
        struct Counts {
            std::size_t client_sessions, server_sessions, instances;
            double transfers;
        };
        return Counts{client_tpal->sessions().size(), server_tpal->sessions().size(),
                      client->info().instances.size(),
                      static_cast<double>(sc.values(sc.client.app, "Client Ftp.Traffic Sent (bytes/sec)", 0).size())};
    };
    const auto a = sizes(200);
    const auto b = sizes(800);
    INFO("200 s: " << a.client_sessions << " client sessions, " << a.instances << " instance blocks, "
                   << a.transfers << " samples");
    INFO("800 s: " << b.client_sessions << " client sessions, " << b.instances << " instance blocks, "
                   << b.transfers << " samples");
    REQUIRE(b.transfers > 3 * a.transfers);  // four times the simulated time, four times the work
    // ... but the live state does not grow with it
    CHECK(a.client_sessions <= 4);
    CHECK(b.client_sessions <= 4);
    CHECK(b.server_sessions <= a.server_sessions + 2);
    CHECK(b.instances <= a.instances + 2);
}

// ---- the custom application's Duration aborts the manager, not its children ------------------

TEST_CASE("a custom application whose Duration expires mid-task does not dangle",
          "[custom][regression]") {
    // `abort` destroys the manager process while its task managers and phase clients keep
    // running (nothing tears a child down in our engine). Their `TaskMem` / `PhaseMem` blocks
    // used to live in the manager and in the task manager, so they died with their owner and
    // every later executive of an orphaned child read freed memory. The blocks now live in the
    // root process, which outlives every child. Under ASan this case crashes without the fix.
    auto make_phase = [](const char* name, int requests) {
        PhaseDef p;
        p.name = name;
        p.source = "Originating Source";
        p.destination = "Custom Server";
        p.start_after = "Previous Phase";
        p.src_dest.initialization_time = "constant (0)";
        p.src_dest.request_count = "constant (" + std::to_string(requests) + ")";
        p.src_dest.interrequest_time = "constant (1)";
        p.src_dest.packet_size = "constant (512)";
        p.src_dest.packets_per = "constant (2)";
        p.src_dest.interpacket_time = "constant (0.01)";
        p.dest_src.packet_size = "constant (256)";
        p.dest_src.packets_per = "constant (1)";
        p.dest_src.interpacket_time = "constant (0)";
        p.dest_src.processing_time = "constant (0.01)";
        return p;
    };
    TaskDef t;
    t.name = "task1";
    t.phases = {make_phase("ph1", 200), make_phase("ph2", 200)};  // far longer than the duration

    AppDefinition app;
    app.name = "custom";
    app.kind = AppKind::Custom;
    app.symbolic_server = "Custom Server";
    app.custom.transport = "ddp";
    app.custom.tasks = {CustomTaskRow{"task1", 10}};

    Options o;
    o.apps = {app};
    ProfileDef prof = one_app_profile("P", app.name, "constant (100)", "constant (0)");
    prof.apps[0].duration = "constant (20)";  // the abort fires while phase 1 still runs
    o.profiles = {prof};
    o.client_profiles = {"P"};
    o.services = {ServiceRow{"All Services", true, 1000000, 0.0}};
    AppScenario sc(o);
    const ObjId taskcfg = add_task_config(sc.net());
    write_tasks(sc.net(), taskcfg, {t});
    sc.run(400);

    CHECK(sc.net().errors().empty());
    // the instance really was aborted mid-phase: no task response time was written
    CHECK(sc.values(sc.client.app, "task1.Task Response Time (seconds)", 0).empty());
    // and the orphaned phase client kept working on a valid block
    CHECK_FALSE(sc.values(sc.client.app, "ph1.Request Size (bytes)", 0).empty());
}
