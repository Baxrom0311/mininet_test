// Summarisation and split horizon (sim/docs/spec-eigrp.md section 11; acceptance tests
// 21.20-21.26).
#include <catch2/catch_test_macros.hpp>

#include "eigrpfix.hpp"

using namespace netlab::eigrp;
using namespace netlab::eigrp::testing;

namespace {

bool advertised_on(FakeHost& host, const Ipv4Prefix& p) {
    for (const OutMessage& m : host.sent) {
        if (m.opcode != Opcode::Update) continue;
        for (const RouteTlv& t : m.tlvs) {
            if (t.prefix() == p) return true;
        }
    }
    return false;
}

bool advertised_out(FakeHost& host, const Ipv4Prefix& p, std::int32_t intf) {
    for (const OutMessage& m : host.sent) {
        if (m.opcode != Opcode::Update || m.out_intf != intf) continue;
        for (const RouteTlv& t : m.tlvs) {
            if (t.prefix() == p) return true;
        }
    }
    return false;
}

}  // namespace

TEST_CASE("21.22 auto summary at a class boundary", "[eigrp][summary][acceptance]") {
    Fixture f{{iface(0, "10.1.1.1", 24, 10'000'000.0), iface(1, "172.16.1.1", 24, 10'000'000.0)}};
    f.start();
    // Two summary addresses, one per classful network.
    const Destination* s10 = f.summary("10.0.0.0/8");
    const Destination* s172 = f.summary("172.16.0.0/16");
    REQUIRE(s10 != nullptr);
    REQUIRE(s172 != nullptr);
    CHECK(s10->summary_status == SummaryRole::AutoAddr);
    CHECK(s172->summary_status == SummaryRole::AutoAddr);
    CHECK(f.eng->topology().num_destinations() == 4);
    // Each is installed in the FIB as a discard route: Null0, metric 0, distance 5, internal.
    bool found10 = false;
    bool found172 = false;
    for (const FibCall& c : f.host.fib_calls) {
        if (!c.null0) continue;
        CHECK(c.metric == 0.0);
        CHECK(c.admin == kSummaryAdminWeight);
        CHECK_FALSE(c.external);
        CHECK(c.next_hop.is_unspecified());
        if (c.prefix == prefix("10.0.0.0/8")) found10 = true;
        if (c.prefix == prefix("172.16.0.0/16")) found172 = true;
    }
    CHECK(found10);
    CHECK(found172);
}

TEST_CASE("21.23 auto summary is suppressed inside one class", "[eigrp][summary][acceptance]") {
    Fixture f{{iface(0, "10.1.1.1", 24, 10'000'000.0), iface(1, "10.2.2.1", 24, 10'000'000.0)}};
    f.start();
    // One subnet address and no already-classful network: no boundary, so no summary at all.
    CHECK(f.summary("10.0.0.0/8") == nullptr);
    CHECK(f.eng->topology().num_destinations() == 2);
    for (const FibCall& c : f.host.fib_calls) CHECK_FALSE(c.null0);
}

TEST_CASE("21.24 auto summary with a classful network present", "[eigrp][summary][acceptance]") {
    // 192.168.5.0/24 is already classful (class C), which makes the node a boundary even though
    // only one subnet address was collected.
    Fixture f{{iface(0, "10.1.1.1", 24, 10'000'000.0), iface(1, "192.168.5.1", 24, 10'000'000.0)}};
    f.start();
    REQUIRE(f.summary("10.0.0.0/8") != nullptr);
    CHECK(f.summary("192.168.5.0/24") == nullptr);
    CHECK(f.eng->topology().num_destinations() == 3);
}

TEST_CASE("21.25 a summary and its component are advertised in opposite directions",
          "[eigrp][summary][acceptance]") {
    Fixture f{{iface(0, "10.1.1.1", 24, 10'000'000.0), iface(1, "172.16.1.1", 24, 10'000'000.0)}};
    f.start();
    const Destination* s10 = f.summary("10.0.0.0/8");
    REQUIRE(s10 != nullptr);
    // The summary's whitelist is the interface through which some *other* network is reached.
    CHECK(s10->out_ifaces == std::vector<std::int32_t>{1});
    const Destination* c10 = f.dest("10.1.1.0/24");
    REQUIRE(c10 != nullptr);
    CHECK(c10->summary_status == SummaryRole::SummarizedAddr);
    // The component's blacklist is the summary's whitelist.
    CHECK(c10->out_ifaces == std::vector<std::int32_t>{1});

    // A neighbour on each interface, so a full update goes out of both.
    f.discover(0, "10.1.1.2");
    f.discover(1, "172.16.1.2");
    CHECK(advertised_out(f.host, prefix("10.0.0.0/8"), 1));
    CHECK_FALSE(advertised_out(f.host, prefix("10.0.0.0/8"), 0));
    CHECK(advertised_out(f.host, prefix("10.1.1.0/24"), 0));
    CHECK_FALSE(advertised_out(f.host, prefix("10.1.1.0/24"), 1));
    // The 172.16 summary is the mirror image.
    CHECK(advertised_out(f.host, prefix("172.16.0.0/16"), 0));
    CHECK_FALSE(advertised_out(f.host, prefix("172.16.0.0/16"), 1));
}

TEST_CASE("a summary inherits the cheapest component's cost", "[eigrp][summary]") {
    AsConfig cfg;
    Fixture f{{iface(0, "10.1.1.1", 24, 10'000'000.0), iface(1, "172.16.1.1", 24, 100'000'000.0)},
              cfg};
    f.start();
    const Destination* s = f.summary("10.0.0.0/8");
    REQUIRE(s != nullptr);
    REQUIRE(s->components.size() == 1);
    CHECK(s->components.front().prefix == prefix("10.1.1.0/24"));
    CHECK(s->summary_best.prefix == prefix("10.1.1.0/24"));
    // The summary's own route is a copy of its cheapest component's best route.
    CHECK(s->best_cost == f.dest("10.1.1.0/24")->best_cost);
    CHECK(s->fd == s->best_cost);
    CHECK(s->route_count() == 2);

    // A second, cheaper 10.x destination learned from a neighbour takes the summary's cost over.
    f.discover(1, "172.16.1.2");
    f.host.clear_sent();
    f.receive(Opcode::Update, 1, "172.16.1.2", {Fixture::tlv("10.9.9.0", 24, "172.16.1.2", 1000.0, 0.0)});
    const Destination* s2 = f.summary("10.0.0.0/8");
    REQUIRE(s2 != nullptr);
    REQUIRE(s2->components.size() == 2);
    const Destination* learned = f.dest("10.9.9.0/24");
    REQUIRE(learned != nullptr);
    CHECK(learned->summary_status == SummaryRole::SummarizedAddr);
    CHECK(s2->best_cost == std::min(learned->best_cost, f.dest("10.1.1.0/24")->best_cost));
}

TEST_CASE("21.26 a manual summary that summarises nothing is not advertised",
          "[eigrp][summary][acceptance]") {
    AsConfig cfg;
    cfg.auto_summary = false;
    Fixture f{{iface(0, "192.168.1.1", 24, 10'000'000.0), iface(1, "192.168.2.1", 24, 10'000'000.0)},
              cfg};
    f.rows[0].summary_addresses.push_back(SummaryAddressRow{kInvalidAs, prefix("10.0.0.0/8")});
    f.start();
    const Destination* s = f.summary("10.0.0.0/8");
    REQUIRE(s != nullptr);
    CHECK(s->summary_status == SummaryRole::ManualAddr);
    CHECK(s->route_count() == 1);  // nothing summarised
    CHECK(s->out_ifaces == std::vector<std::int32_t>{0});
    f.discover(0, "192.168.1.2");
    f.discover(1, "192.168.2.2");
    CHECK_FALSE(advertised_on(f.host, prefix("10.0.0.0/8")));
    // The two connected networks are advertised normally.
    CHECK(advertised_on(f.host, prefix("192.168.1.0/24")));
    CHECK(advertised_on(f.host, prefix("192.168.2.0/24")));
}

TEST_CASE("a manual summary with a component is advertised on its own interfaces only",
          "[eigrp][summary]") {
    AsConfig cfg;
    cfg.auto_summary = false;
    Fixture f{{iface(0, "192.168.1.1", 24, 10'000'000.0), iface(1, "10.5.5.1", 24, 10'000'000.0)}, cfg};
    f.rows[0].summary_addresses.push_back(SummaryAddressRow{kInvalidAs, prefix("10.0.0.0/8")});
    f.start();
    const Destination* s = f.summary("10.0.0.0/8");
    REQUIRE(s != nullptr);
    REQUIRE(s->components.size() == 1);
    CHECK(s->components.front().prefix == prefix("10.5.5.0/24"));
    CHECK(f.dest("10.5.5.0/24")->summary_status == SummaryRole::SummarizedAddr);
    f.discover(0, "192.168.1.2");
    f.discover(1, "10.5.5.2");
    // The summary goes out of interface 0 (its configured interface) and the component does not.
    CHECK(advertised_out(f.host, prefix("10.0.0.0/8"), 0));
    CHECK_FALSE(advertised_out(f.host, prefix("10.5.5.0/24"), 0));
    CHECK(advertised_out(f.host, prefix("10.5.5.0/24"), 1));
}

TEST_CASE("a second interface configuring the same manual summary joins the existing entry",
          "[eigrp][summary]") {
    AsConfig cfg;
    cfg.auto_summary = false;
    Fixture f{{iface(0, "192.168.1.1", 24, 10'000'000.0), iface(1, "192.168.2.1", 24, 10'000'000.0)},
              cfg};
    f.rows[0].summary_addresses.push_back(SummaryAddressRow{kInvalidAs, prefix("10.0.0.0/8")});
    f.rows[1].summary_addresses.push_back(SummaryAddressRow{kInvalidAs, prefix("10.0.0.0/8")});
    f.start();
    CHECK(f.eng->topology().num_destinations() == 3);
    const Destination* s = f.summary("10.0.0.0/8");
    REQUIRE(s != nullptr);
    // The later interface's index goes in at the head.
    CHECK(s->out_ifaces == std::vector<std::int32_t>{1, 0});
}

TEST_CASE("a summary row for another AS is ignored", "[eigrp][summary]") {
    AsConfig cfg;
    cfg.process_id = 100;
    cfg.auto_summary = false;
    Fixture f{{iface(0, "192.168.1.1", 24, 10'000'000.0)}, cfg};
    f.rows[0].summary_addresses.push_back(SummaryAddressRow{200, prefix("10.0.0.0/8")});
    f.start();
    CHECK(f.summary("10.0.0.0/8") == nullptr);
}

TEST_CASE("21.20 split horizon on and off", "[eigrp][summary][acceptance]") {
    // R2 in the middle: an Update from R1 that changes its best cost is passed on.
    auto build = [](bool split_horizon) {
        AsConfig cfg;
        cfg.auto_summary = false;
        Fixture f{{iface(0, "10.0.1.2", 24, 10'000'000.0), iface(1, "10.0.2.1", 24, 10'000'000.0)}, cfg};
        f.rows[0].split_horizon = split_horizon;
        f.start();
        f.discover(0, "10.0.1.1");  // R1
        f.discover(1, "10.0.2.2");  // R3
        f.host.clear_sent();
        f.receive(Opcode::Update, 0, "10.0.1.1",
                  {Fixture::tlv("172.16.9.0", 24, "10.0.1.1", 1000.0, 0.0)});
        return f;
    };
    SECTION("enabled: one triggered Update, to R3 only") {
        Fixture f = build(true);
        REQUIRE(f.host.count(Opcode::Update) == 1);
        for (const OutMessage& m : f.host.sent) {
            if (m.opcode == Opcode::Update) CHECK(m.dest_addr == addr("10.0.2.2"));
        }
    }
    SECTION("disabled: two, one to R3 and one back to R1") {
        Fixture f = build(false);
        REQUIRE(f.host.count(Opcode::Update) == 2);
        std::vector<Ipv4Address> to;
        for (const OutMessage& m : f.host.sent) {
            if (m.opcode == Opcode::Update) to.push_back(m.dest_addr);
        }
        CHECK(to == std::vector<Ipv4Address>{addr("10.0.1.1"), addr("10.0.2.2")});
    }
}

TEST_CASE("21.21 split horizon does not apply to queries", "[eigrp][summary][acceptance]") {
    // A destination is driven active by a Query from R1; the Query we send excludes only R1
    // itself, not its whole interface (deviation 19.7).
    AsConfig cfg;
    cfg.auto_summary = false;
    Fixture f{{iface(0, "10.0.1.2", 24, 10'000'000.0), iface(1, "10.0.2.1", 24, 10'000'000.0)}, cfg};
    f.start();
    f.discover(0, "10.0.1.1");   // R1
    f.discover(0, "10.0.1.3");   // R1b, on the SAME interface
    f.discover(1, "10.0.2.2");   // R3
    // We learn the destination from R1.
    f.receive(Opcode::Update, 0, "10.0.1.1", {Fixture::tlv("172.16.9.0", 24, "10.0.1.1", 1000.0, 0.0)});
    const double fd = f.dest("172.16.9.0/24")->fd;
    f.host.clear_sent();
    // R1 now queries it with a distance at or above our feasible distance, which drives it active.
    f.receive(Opcode::Query, 0, "10.0.1.1", {Fixture::tlv("172.16.9.0", 24, "10.0.1.1", fd, 0.0)});
    const Destination* d = f.dest("172.16.9.0/24");
    REQUIRE(d != nullptr);
    CHECK(d->status == DestStatus::Active);
    // The Query went to R1b and R3 -- the sender alone is excluded, so the whole interface is not.
    std::vector<Ipv4Address> queried;
    for (const OutMessage& m : f.host.sent) {
        if (m.opcode == Opcode::Query) queried.push_back(m.dest_addr);
    }
    CHECK(queried == std::vector<Ipv4Address>{addr("10.0.1.3"), addr("10.0.2.2")});
    CHECK(d->query_count == 2);
    // And R1 gets its Reply.
    CHECK(f.host.count(Opcode::Reply) == 0);  // the destination is active, so the reply is delayed
    CHECK(d->has_query_neighbor);
    CHECK(d->query_neighbor == addr("10.0.1.1"));
}

TEST_CASE("19.7 excluding the sender's whole interface is the switchable alternative",
          "[eigrp][summary]") {
    // What the reference's source comment claims it does: never query back over the receiving
    // interface. With `query_excludes_sender_only` off, R1b on the sender's interface is spared.
    Deviations dev;
    dev.query_excludes_sender_only = false;
    AsConfig cfg;
    cfg.auto_summary = false;
    Fixture f{{iface(0, "10.0.1.2", 24, 10'000'000.0), iface(1, "10.0.2.1", 24, 10'000'000.0)}, cfg,
              dev};
    f.start();
    f.discover(0, "10.0.1.1");
    f.discover(0, "10.0.1.3");
    f.discover(1, "10.0.2.2");
    f.receive(Opcode::Update, 0, "10.0.1.1", {Fixture::tlv("172.16.9.0", 24, "10.0.1.1", 1000.0, 0.0)});
    const double fd = f.dest("172.16.9.0/24")->fd;
    f.host.clear_sent();
    f.receive(Opcode::Query, 0, "10.0.1.1", {Fixture::tlv("172.16.9.0", 24, "10.0.1.1", fd, 0.0)});
    std::vector<Ipv4Address> queried;
    for (const OutMessage& m : f.host.sent) {
        if (m.opcode == Opcode::Query) queried.push_back(m.dest_addr);
    }
    CHECK(queried == std::vector<Ipv4Address>{addr("10.0.2.2")});
    CHECK(f.dest("172.16.9.0/24")->query_count == 1);
}

TEST_CASE("the delayed reply goes to the querier when DUAL completes", "[eigrp][summary]") {
    AsConfig cfg;
    cfg.auto_summary = false;
    Fixture f{{iface(0, "10.0.1.2", 24, 10'000'000.0), iface(1, "10.0.2.1", 24, 10'000'000.0)}, cfg};
    f.start();
    f.discover(0, "10.0.1.1");
    f.discover(1, "10.0.2.2");
    f.receive(Opcode::Update, 0, "10.0.1.1", {Fixture::tlv("172.16.9.0", 24, "10.0.1.1", 1000.0, 0.0)});
    const double fd = f.dest("172.16.9.0/24")->fd;
    f.host.clear_sent();
    f.receive(Opcode::Query, 0, "10.0.1.1", {Fixture::tlv("172.16.9.0", 24, "10.0.1.1", fd, 0.0)});
    REQUIRE(f.dest("172.16.9.0/24")->status == DestStatus::Active);
    REQUIRE(f.dest("172.16.9.0/24")->query_count == 1);
    f.host.clear_sent();
    // R3 replies: DUAL completes and the delayed reply goes to R1.
    f.receive(Opcode::Reply, 1, "10.0.2.2", {Fixture::tlv("172.16.9.0", 24, "10.0.2.2", 500.0, 0.0)});
    const Destination* d = f.dest("172.16.9.0/24");
    REQUIRE(d != nullptr);
    CHECK(d->status == DestStatus::Passive);
    CHECK_FALSE(d->has_query_neighbor);
    REQUIRE(f.host.count(Opcode::Reply) == 1);
    for (const OutMessage& m : f.host.sent) {
        if (m.opcode == Opcode::Reply) CHECK(m.dest_addr == addr("10.0.1.1"));
    }
}

TEST_CASE("19.37 a Query for a summary prefix never runs DUAL on the aggregate",
          "[eigrp][summary][dual]") {
    // Two interfaces make 10.0.0.0/8 an auto summary; one 10.x component is learned from the
    // neighbour on the 172.16 interface, so the summary's own route is a copy of a route whose
    // successor IS that neighbour. An ordinary Query from that neighbour for 10.0.0.0/8 used to
    // match it, drive the aggregate active, replace its Null0 discard route with a forwarding
    // entry back towards the querier and then delete the destination outright -- after which
    // every component stayed suppressed by the summary's interface list for the rest of the run.
    Fixture f{{iface(0, "10.1.1.1", 24, 10'000'000.0), iface(1, "172.16.1.1", 24, 100'000'000.0)}};
    f.start();
    f.discover(1, "172.16.1.2");
    f.receive(Opcode::Update, 1, "172.16.1.2",
              {Fixture::tlv("10.9.9.0", 24, "172.16.1.2", 1000.0, 0.0)});
    const Destination* s = f.summary("10.0.0.0/8");
    REQUIRE(s != nullptr);
    REQUIRE(s->routes.size() == 1);
    REQUIRE(s->routes.front().successor_addr == addr("172.16.1.2"));
    const double fd = s->fd;
    const double best = s->best_cost;
    REQUIRE(f.host.fib_count(prefix("10.0.0.0/8")) == 1);

    f.host.clear_sent();
    const std::size_t fib_calls_before = f.host.fib_calls.size();
    f.receive(Opcode::Query, 1, "172.16.1.2",
              {Fixture::tlv("10.0.0.0", 8, "172.16.1.2", fd + 1'000'000.0, 0.0)});

    const Destination* after = f.summary("10.0.0.0/8");
    REQUIRE(after != nullptr);                       // the aggregate survives
    CHECK(after->status == DestStatus::Passive);
    CHECK(after->fd == fd);
    CHECK(after->best_cost == best);
    CHECK(after->query_count == 0);
    // Its discard route is untouched: no Update and no RouteDelete reached the FIB for it.
    for (std::size_t i = fib_calls_before; i < f.host.fib_calls.size(); ++i) {
        CHECK(f.host.fib_calls[i].prefix != prefix("10.0.0.0/8"));
    }
    REQUIRE(f.host.fib_count(prefix("10.0.0.0/8")) == 1);
    CHECK(f.host.table.at(prefix("10.0.0.0/8")).front().null0);
    CHECK(f.host.table.at(prefix("10.0.0.0/8")).front().admin == kSummaryAdminWeight);
    // No Query was propagated and the querier got a Reply carrying the summary.
    CHECK(f.host.count(Opcode::Query) == 0);
    bool replied_summary = false;
    for (const OutMessage& m : f.host.sent) {
        if (m.opcode != Opcode::Reply) continue;
        for (const RouteTlv& t : m.tlvs) {
            if (t.prefix() == prefix("10.0.0.0/8")) replied_summary = true;
        }
    }
    CHECK(replied_summary);
    // The components are still advertisable: a new neighbour on interface 0 is offered 10.1.1.0/24.
    f.host.clear_sent();
    f.discover(0, "10.1.1.2");
    CHECK(advertised_out(f.host, prefix("10.1.1.0/24"), 0));
}

TEST_CASE("19.36 a summary's metric follows its best component upward", "[eigrp][summary]") {
    // The mirror of "a summary inherits the cheapest component's cost": the component the
    // aggregate advertises becomes *more* expensive. The summary used to keep the stale, far
    // too good metric for the rest of the run, so downstream routers derived their feasible
    // distances from a distance this node could not deliver.
    Fixture f{{iface(0, "10.1.1.1", 24, 10'000'000.0), iface(1, "172.16.1.1", 24, 100'000'000.0)}};
    // Split horizon off on the 172.16 interface, which is the one the summary is advertised on,
    // so the triggered update that follows carries the aggregate.
    f.rows[1].split_horizon = false;
    f.start();
    f.discover(1, "172.16.1.2");
    f.receive(Opcode::Update, 1, "172.16.1.2",
              {Fixture::tlv("10.9.9.0", 24, "172.16.1.2", 1000.0, 0.0)});
    const Destination* s = f.summary("10.0.0.0/8");
    REQUIRE(s != nullptr);
    REQUIRE(s->components.size() == 2);
    const double conn = f.dest("10.1.1.0/24")->best_cost;
    REQUIRE(f.dest("10.9.9.0/24")->best_cost < conn);
    REQUIRE(s->summary_best.prefix == prefix("10.9.9.0/24"));

    // The same neighbour re-advertises the same prefix over a much longer path: its reported
    // distance stays feasible, but our own cost over it is now far above the connected
    // component's.
    f.host.clear_sent();
    f.receive(Opcode::Update, 1, "172.16.1.2",
              {Fixture::tlv("10.9.9.0", 24, "172.16.1.2", 1000.0, 1'000'000.0)});
    const Destination* learned = f.dest("10.9.9.0/24");
    REQUIRE(learned != nullptr);
    REQUIRE(learned->best_cost > conn);
    const Destination* s2 = f.summary("10.0.0.0/8");
    REQUIRE(s2 != nullptr);
    CHECK(s2->summary_best.prefix == prefix("10.1.1.0/24"));
    CHECK(s2->best_cost == conn);
    CHECK(s2->fd == conn);
    CHECK(s2->routes.front().cost == conn);
    // And the triggered Update carries the new, achievable metric for the aggregate.
    bool seen = false;
    for (const OutMessage& m : f.host.sent) {
        if (m.opcode != Opcode::Update) continue;
        for (const RouteTlv& t : m.tlvs) {
            if (t.prefix() != prefix("10.0.0.0/8")) continue;
            seen = true;
            CHECK(t.cost == conn);
        }
    }
    CHECK(seen);
}

TEST_CASE("19.36 the reference update path keeps the stale summary metric", "[eigrp][summary]") {
    Deviations dev;
    dev.opnet_summary_replace_no_upward = true;
    Fixture f{{iface(0, "10.1.1.1", 24, 10'000'000.0), iface(1, "172.16.1.1", 24, 100'000'000.0)},
              AsConfig{}, dev};
    f.start();
    f.discover(1, "172.16.1.2");
    f.receive(Opcode::Update, 1, "172.16.1.2",
              {Fixture::tlv("10.9.9.0", 24, "172.16.1.2", 1000.0, 0.0)});
    const double cheap = f.summary("10.0.0.0/8")->best_cost;
    f.receive(Opcode::Update, 1, "172.16.1.2",
              {Fixture::tlv("10.9.9.0", 24, "172.16.1.2", 1000.0, 1'000'000.0)});
    // `eigrp_summary_dest_route_replace` has no upward branch, so the aggregate keeps the cost
    // of a component that is no longer the cheapest.
    CHECK(f.summary("10.0.0.0/8")->best_cost == cheap);
    CHECK(f.dest("10.9.9.0/24")->best_cost > cheap);
}

TEST_CASE("19.36 the summary_update wrapper re-selects upward even for the reference",
          "[eigrp][summary]") {
    // `eigrp_summary_update`, which the query, reply and failure handlers call, goes through
    // `eigrp_summary_dest_route_update_entry_updated`, which does have the upward branch. That
    // path is not switchable: it is what the reference does.
    Deviations dev;
    dev.opnet_summary_replace_no_upward = true;
    Fixture f{{iface(0, "10.1.1.1", 24, 10'000'000.0), iface(1, "172.16.1.1", 24, 100'000'000.0)},
              AsConfig{}, dev};
    f.start();
    f.discover(1, "172.16.1.2");
    f.discover(1, "172.16.1.3");
    f.receive(Opcode::Update, 1, "172.16.1.2",
              {Fixture::tlv("10.9.9.0", 24, "172.16.1.2", 1000.0, 0.0)});
    const double conn = f.dest("10.1.1.0/24")->best_cost;
    REQUIRE(f.summary("10.0.0.0/8")->summary_best.prefix == prefix("10.9.9.0/24"));
    // The neighbour the cheap component was learned from goes away, so the component loses its
    // only route and the failure path runs `summary_update`.
    f.expire_neighbour(1, "172.16.1.2");
    const Destination* s = f.summary("10.0.0.0/8");
    REQUIRE(s != nullptr);
    CHECK(s->summary_best.prefix == prefix("10.1.1.0/24"));
    CHECK(s->best_cost == conn);
}
