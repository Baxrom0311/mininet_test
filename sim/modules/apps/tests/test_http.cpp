// HTTP: the page model, connection reuse, pipelining, the HTTP 1.0 connection limit, page
// abandonment and server repeats - acceptance tests 22 to 25 of spec 19.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <vector>

#include "appnet.hpp"

using namespace netlab;
using namespace netlab::apps;
using namespace netlab::apps::testing;
using Catch::Matchers::WithinAbs;

namespace {

AppDefinition http_app(std::string name, int version, std::string page_interarrival,
                       std::vector<HttpPageRow> pages, int max_connections = 4, int pipelined = -1) {
    AppDefinition d;
    d.name = std::move(name);
    d.kind = AppKind::Http;
    d.http.version = version;
    d.http.page_interarrival = std::move(page_interarrival);
    d.http.pages = std::move(pages);
    d.http.max_connections = max_connections;
    d.http.pipelined_requests = pipelined;
    d.http.initial_repeat_probability = 1.0;
    d.http.pages_per_server = "constant (0)";
    d.symbolic_server = d.http.pages.empty() ? "HTTP Server" : d.http.pages.front().location;
    return d;
}

HttpPageRow page_row(std::string size, std::string count, std::string location = "HTTP Server") {
    HttpPageRow r;
    r.object_size = std::move(size);
    r.number_of_objects = std::move(count);
    r.location = std::move(location);
    return r;
}

Options http_options(AppDefinition app, double duration = -1) {
    Options o;
    o.apps = {app};
    ProfileDef p = one_app_profile("P", app.name, "constant (100)", "constant (0)");
    if (duration > 0) p.apps[0].duration = "constant (" + std::to_string(duration) + ")";
    o.profiles = {p};
    o.client_profiles = {"P"};
    o.services = {ServiceRow{"All Services", true, 1000000, 0.0}};
    o.segment_bits = 1e7;  // one packet per object, so the counts are easy to read
    return o;
}

}  // namespace

TEST_CASE("HTTP 1.1 light browsing: header plus one inline object on one connection", "[http]") {
    // acceptance test 22
    AppDefinition app = http_app("web", 1, "constant (100)",
                                 {page_row("constant (500)", "constant (1)"),
                                  page_row("constant (300)", "constant (1)")});
    app.http.max_idle_period = "constant (10)";
    AppScenario sc(http_options(app, 50));
    sc.run(300);
    CHECK(sc.net().errors().empty());

    // two requests of 350 bytes (the header object and the inline object)
    const auto sent = sc.values(sc.client.app, "Client Http.Traffic Sent (bytes/sec)", 0);
    int requests = 0;
    for (double v : sent)
        if (v > 0) {
            CHECK(v == 350);
            ++requests;
        }
    CHECK(requests == 2);

    // the two objects came back
    const auto recv = sc.values(sc.client.app, "Client Http.Traffic Received (bytes/sec)", 0);
    int header = 0, object = 0;
    for (double v : recv) {
        if (v == 500) ++header;
        if (v == 300) ++object;
    }
    CHECK(header == 1);
    CHECK(object == 1);

    CHECK(sc.values(sc.client.app, "Client Http.Downloaded Objects", 0).size() == 2);
    const auto pages = sc.values(sc.client.app, "Client Http.Downloaded Pages", 0);
    REQUIRE(pages.size() == 1);
    CHECK(pages[0] == 1);
    const auto prt = sc.stat(sc.client.app, "Client Http.Page Response Time (seconds)", 0);
    REQUIRE(prt.size() == 1);
    CHECK(prt[0].value > 0.0);
    CHECK(prt[0].value < 0.01);  // two round trips of 1 ms plus the server time
    CHECK(sc.global("HTTP.Page Response Time (seconds)").size() == 1);
    CHECK(sc.values(sc.client.app, "Client Http.User Cancelled Connections", 0).empty());

    // only one connection was used: the server saw exactly one session open
    const auto load = sc.values(sc.server.app, "Server Performance.Load (tasks/sec)");
    REQUIRE(!load.empty());
    CHECK(load[0] == 1);
    for (double v : load) CHECK(v <= 1);
}

TEST_CASE("HTTP 1.0 opens at most Max Connections sessions per server", "[http]") {
    // acceptance test 23
    AppDefinition app = http_app("web", 0, "constant (100)",
                                 {page_row("constant (500)", "constant (1)"),
                                  page_row("constant (1000)", "constant (7)")},
                                 4);
    app.http.max_idle_period = "None";
    Options o = http_options(app, 50);
    o.services = {ServiceRow{"All Services", true, 10000, 0.0}};  // 0.1 s per object: overlap
    AppScenario sc(o);
    sc.run(300);
    CHECK(sc.net().errors().empty());
    // 1 header object + 7 inline objects, each on its own connection
    CHECK(sc.values(sc.client.app, "Client Http.Downloaded Objects", 0).size() == 8);
    const auto load = sc.values(sc.server.app, "Server Performance.Load (tasks/sec)");
    REQUIRE(!load.empty());
    double peak = 0;
    for (double v : load) peak = std::max(peak, v);
    CHECK(peak <= 4);
    CHECK(peak == 4);
    const auto pages = sc.values(sc.client.app, "Client Http.Downloaded Pages", 0);
    REQUIRE(pages.size() == 1);
}

TEST_CASE("a page that starts while the previous one is downloading cancels it", "[http]") {
    // acceptance test 24
    AppDefinition app = http_app("web", 1, "constant (0.5)",
                                 {page_row("constant (500)", "constant (1)"),
                                  page_row("constant (100000)", "constant (4)")});
    Options o = http_options(app, 3);
    o.services = {ServiceRow{"All Services", true, 10000, 0.0}};  // 10 s per 100000-byte object
    AppScenario sc(o);
    sc.run(300);
    // pages start at t = 100, 100.5, ... 103 (the application ends at 103): each of the first
    // six is abandoned when the next one starts, and only the last one ever completes
    const auto cancelled = sc.values(sc.client.app, "Client Http.User Cancelled Connections", 0);
    CHECK(cancelled.size() == 6);
    for (double v : cancelled) CHECK(v == 1);
    const auto pages = sc.stat(sc.client.app, "Client Http.Page Response Time (seconds)", 0);
    REQUIRE(pages.size() == 1);
    CHECK(pages[0].value > 10.0);  // four 100000-byte objects at 10000 bytes/s
    CHECK(sc.values(sc.client.app, "Client Http.Downloaded Pages", 0).size() == 1);
}

TEST_CASE("Pages Per Server keeps the following pages on the same server", "[http]") {
    // acceptance test 25
    AppDefinition app = http_app("web", 1, "constant (1)", {page_row("constant (500)", "constant (1)")});
    app.http.initial_repeat_probability = 1.0;  // symbol `None`
    app.http.pages_per_server = "constant (3)";
    Options o = http_options(app, 3.5);
    o.server_weights = {10, 10};
    AppScenario sc(o);
    sc.run(300);
    CHECK(sc.net().errors().empty());
    // four pages in total (t = 100, 101, 102, 103), all to the same server
    const auto pages = sc.values(sc.client.app, "Client Http.Downloaded Pages", 0);
    REQUIRE(pages.size() == 4);
    const auto a = sc.values(sc.servers[0].app, "Server Http.Traffic Received (packets/sec)", 0);
    const auto b = sc.values(sc.servers[1].app, "Server Http.Traffic Received (packets/sec)", 0);
    int ca = 0, cb = 0;
    for (double v : a)
        if (v > 0) ++ca;
    for (double v : b)
        if (v > 0) ++cb;
    INFO("server A " << ca << " server B " << cb);
    CHECK(((ca == 4 && cb == 0) || (ca == 0 && cb == 4)));
}

TEST_CASE("HTTP 1.1 pipelining requests only N objects at a time", "[http]") {
    AppDefinition app = http_app("web", 1, "constant (100)",
                                 {page_row("constant (500)", "constant (1)"),
                                  page_row("constant (1000)", "constant (5)")},
                                 4, 2);
    AppScenario sc(http_options(app, 50));
    sc.run(300);
    CHECK(sc.net().errors().empty());
    // all five inline objects plus the header arrive, in batches of two
    CHECK(sc.values(sc.client.app, "Client Http.Downloaded Objects", 0).size() == 6);
    const auto pages = sc.values(sc.client.app, "Client Http.Downloaded Pages", 0);
    REQUIRE(pages.size() == 1);
    // one connection only (HTTP 1.1 reuse)
    const auto load = sc.values(sc.server.app, "Server Performance.Load (tasks/sec)");
    for (double v : load) CHECK(v <= 1);
    // The batching itself: the 350-byte requests leave in groups, a batch only once the
    // previous one is back, so the groups are separated by a round trip. Without this the
    // assertions above are identical whether the limit is honoured or ignored.
    std::vector<double> request_times;
    for (const auto& s : sc.stat(sc.client.app, "Client Http.Traffic Sent (bytes/sec)", 0))
        if (s.value == 350) request_times.push_back(s.time.seconds());
    std::vector<int> groups;
    for (std::size_t i = 0; i < request_times.size(); ++i) {
        if (i == 0 || request_times[i] - request_times[i - 1] > 1e-6)
            groups.push_back(1);
        else
            ++groups.back();
    }
    CHECK(groups == std::vector<int>{1, 2, 2, 1});  // header, then 2 + 2 + 1
}
