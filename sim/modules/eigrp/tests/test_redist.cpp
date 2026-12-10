// Redistribution and the external route fields (sim/docs/spec-eigrp.md section 12; acceptance
// tests 21.27-21.29).
#include <catch2/catch_test_macros.hpp>

#include "eigrpfix.hpp"

using namespace netlab::eigrp;
using namespace netlab::eigrp::testing;

namespace {

AsConfig with_static_redistribution() {
    AsConfig cfg;
    cfg.auto_summary = false;
    cfg.redist.enabled = true;
    RedistSource s;
    s.protocol = "static";
    s.enabled = true;
    cfg.redist.sources.push_back(s);
    return cfg;
}

RedistRoute static_route(std::string_view p, std::int32_t out_iface = 0) {
    RedistRoute r;
    r.action = RedistAction::Add;
    r.prefix = prefix(p);
    r.source_protocol = "static";
    r.ext_prot_id = ExtProtocolId::StaticRoute;
    r.out_iface = out_iface;
    r.configured = MetricComponents{kStaticRedistMetric, kStaticRedistMetric, kStaticRedistMetric,
                                    kStaticRedistMetric, kStaticRedistMetric};
    r.have_configured = true;
    return r;
}

}  // namespace

TEST_CASE("a redistributed route is created with the configured metric", "[eigrp][redist]") {
    Fixture f{{iface(0, "10.0.0.1", 24, 10'000'000.0)}, with_static_redistribution()};
    f.cfg.router_id = addr("1.1.1.1");
    f.start();
    f.eng->set_router_id(addr("1.1.1.1"));
    f.discover(0, "10.0.0.2");
    f.host.clear_sent();

    f.eng->redistribute(static_route("192.168.7.0/24"));
    const Destination* d = f.dest("192.168.7.0/24");
    REQUIRE(d != nullptr);
    REQUIRE(d->routes.size() == 1);
    // The static-route case: all five components are 256, which the formula is skipped for.
    CHECK(d->routes.front().cost == kStaticRedistMetric);
    CHECK(d->fd == kStaticRedistMetric);
    CHECK(d->best_cost == kStaticRedistMetric);
    REQUIRE(d->routes.front().ext.has_value());
    CHECK(d->routes.front().ext->ext_prot_id == ExtProtocolId::StaticRoute);
    CHECK(d->routes.front().ext->orig_router == addr("1.1.1.1"));
    // It is advertised to every neighbour, with no interface excluded.
    REQUIRE(f.host.count(Opcode::Update) == 1);
    const OutMessage& m = f.host.sent.front();
    REQUIRE(m.tlvs.size() == 1);
    CHECK(m.tlvs.front().destination == addr("192.168.7.0"));
    CHECK(m.tlvs.front().external());
    // 19.16: the external route travels as the internal TLV type with the internal length.
    CHECK(m.tlvs.front().type == kTypeIpInternalRoute);
    CHECK(tlv_bits(m.tlvs.front(), false) == 224);
}

TEST_CASE("21.29 a redistributed route is recognised by its next hop",
          "[eigrp][redist][acceptance]") {
    Fixture f{{iface(0, "10.0.0.1", 24, 10'000'000.0), iface(1, "10.0.1.1", 24, 10'000'000.0)},
              with_static_redistribution()};
    f.start();
    f.discover(0, "10.0.0.2");
    f.discover(1, "10.0.1.2");
    f.eng->redistribute(static_route("192.168.7.0/24"));
    const Destination* d = f.dest("192.168.7.0/24");
    REQUIRE(d != nullptr);
    CHECK(d->routes.front().successor_addr == Ipv4Address{});
    CHECK(d->routes.front().successor_addr.is_unspecified());
    CHECK(d->routes.front().redistributed());
    // EIGRP never installed it, because the other protocol owns the FIB entry.
    CHECK(f.host.table.find(prefix("192.168.7.0/24")) == f.host.table.end());

    // A later DUAL on that destination makes no FIB call at all.
    f.host.fib_calls.clear();
    // An update for it from a neighbour creates a second, EIGRP-learned route, which then dies.
    f.receive(Opcode::Update, 0, "10.0.0.2", {Fixture::tlv("192.168.7.0", 24, "10.0.0.2", 10.0, 0.0)});
    f.host.fib_calls.clear();
    f.expire_neighbour(0, "10.0.0.2");
    for (const FibCall& c : f.host.fib_calls) {
        if (c.prefix != prefix("192.168.7.0/24")) continue;
        // Only the EIGRP-learned next hop may be touched, never the redistributed one.
        CHECK_FALSE(c.next_hop.is_unspecified());
    }
}

TEST_CASE("21.28 the external fields survive one hop", "[eigrp][redist][acceptance]") {
    // R1 redistributes a static route and advertises it; R2 reads the TLV back.
    Fixture r1{{iface(0, "10.0.0.1", 24, 10'000'000.0)}, with_static_redistribution()};
    r1.start();
    r1.eng->set_router_id(addr("1.1.1.1"));
    r1.discover(0, "10.0.0.2");
    r1.host.clear_sent();
    r1.eng->redistribute(static_route("192.168.7.0/24"));
    REQUIRE(r1.host.count(Opcode::Update) == 1);
    const RouteTlv advertised = r1.host.sent.front().tlvs.front();
    REQUIRE(advertised.ext.has_value());

    AsConfig cfg;
    cfg.auto_summary = false;
    Fixture r2{{iface(0, "10.0.0.2", 24, 10'000'000.0)}, cfg};
    r2.start();
    r2.discover(0, "10.0.0.1");
    r2.receive(Opcode::Update, 0, "10.0.0.1", {advertised});
    const Destination* d = r2.dest("192.168.7.0/24");
    REQUIRE(d != nullptr);
    REQUIRE(d->routes.size() == 1);
    REQUIRE(d->routes.front().ext.has_value());
    CHECK(d->routes.front().ext->ext_prot_id == ExtProtocolId::StaticRoute);
    CHECK(d->routes.front().ext->orig_router == addr("1.1.1.1"));
    CHECK(d->routes.front().ext->ext_prot_metric == advertised.ext->ext_prot_metric);
    // R2 installed it as an external EIGRP route, at the external administrative distance.
    REQUIRE(r2.host.fib_count(prefix("192.168.7.0/24")) == 1);
    const FibCall& c = r2.host.table.at(prefix("192.168.7.0/24")).front();
    CHECK(c.external);
    CHECK(c.admin == kDefaultAdminExternal);
}

TEST_CASE("21.27 an internal route beats an external one unconditionally",
          "[eigrp][redist][acceptance]") {
    AsConfig cfg;
    cfg.auto_summary = false;
    Fixture f{{iface(0, "10.0.0.1", 24, 10'000'000.0), iface(1, "10.0.1.1", 24, 10'000'000.0)}, cfg};
    f.start();
    f.discover(0, "10.0.0.2");
    f.discover(1, "10.0.1.2");
    // Learned as external with a good cost.
    RouteTlv ext = Fixture::tlv("10.5.0.0", 16, "10.0.0.2", 1000.0, 0.0);
    ext.ext = ExternalData{addr("1.1.1.1"), 5.0, ExtProtocolId::StaticRoute, 0, 0, 0};
    f.receive(Opcode::Update, 0, "10.0.0.2", {ext});
    const Destination* before = f.dest("10.5.0.0/16");
    REQUIRE(before != nullptr);
    const double c_ext = before->routes.front().cost;
    REQUIRE(f.host.fib_count(prefix("10.5.0.0/16")) == 1);
    CHECK(f.host.table.at(prefix("10.5.0.0/16")).front().admin == kDefaultAdminExternal);

    // Then learned as internal with a WORSE cost: the whole destination is replaced.
    f.receive(Opcode::Update, 1, "10.0.1.2", {Fixture::tlv("10.5.0.0", 16, "10.0.1.2", 2000.0, 500.0)});
    const Destination* after = f.dest("10.5.0.0/16");
    REQUIRE(after != nullptr);
    REQUIRE(after->routes.size() == 1);
    CHECK_FALSE(after->routes.front().ext.has_value());
    CHECK(after->routes.front().cost > c_ext);
    CHECK(after->routes.front().successor_addr == addr("10.0.1.2"));
    // The FIB entry moved from the external distance to the internal one.
    REQUIRE(f.host.fib_count(prefix("10.5.0.0/16")) == 1);
    const FibCall& c = f.host.table.at(prefix("10.5.0.0/16")).front();
    CHECK_FALSE(c.external);
    CHECK(c.admin == kDefaultAdminInternal);
    // An internal TLV with an infinite cost is the one exception: it is discarded instead.
    RouteTlv ext2 = ext;
    f.receive(Opcode::Update, 0, "10.0.0.2", {ext2});  // external again, for a fresh state
    RouteTlv dead = Fixture::tlv("10.5.0.0", 16, "10.0.1.2", kInfiniteMetric, 0.0);
    dead.m.load = kLoadInfinite;
    const std::size_t count = f.eng->topology().num_destinations();
    f.receive(Opcode::Update, 1, "10.0.1.2", {dead});
    CHECK(f.eng->topology().num_destinations() == count);
}

TEST_CASE("a withdrawal removes the redistributed route", "[eigrp][redist]") {
    Fixture f{{iface(0, "10.0.0.1", 24, 10'000'000.0)}, with_static_redistribution()};
    f.start();
    f.discover(0, "10.0.0.2");
    f.eng->redistribute(static_route("192.168.7.0/24"));
    REQUIRE(f.dest("192.168.7.0/24") != nullptr);
    f.host.clear_sent();
    RedistRoute w = static_route("192.168.7.0/24");
    w.action = RedistAction::Withdraw;
    f.eng->redistribute(w);
    CHECK(f.dest("192.168.7.0/24") == nullptr);
    // The withdrawal is advertised as an unreachable TLV.
    bool announced = false;
    for (const OutMessage& m : f.host.sent) {
        for (const RouteTlv& t : m.tlvs) {
            if (t.destination == addr("192.168.7.0")) {
                announced = true;
                CHECK(t.cost == kInfiniteMetric);
            }
        }
    }
    CHECK(announced);
}

TEST_CASE("redistribution is skipped when it is not configured for that protocol",
          "[eigrp][redist]") {
    SECTION("the whole feature is off") {
        AsConfig cfg;
        cfg.auto_summary = false;
        Fixture f{{iface(0, "10.0.0.1", 24, 10'000'000.0)}, cfg};
        f.start();
        f.eng->redistribute(static_route("192.168.7.0/24"));
        CHECK(f.dest("192.168.7.0/24") == nullptr);
    }
    SECTION("the source protocol's own row is disabled") {
        AsConfig cfg = with_static_redistribution();
        cfg.redist.sources.front().enabled = false;
        Fixture f{{iface(0, "10.0.0.1", 24, 10'000'000.0)}, cfg};
        f.start();
        f.eng->redistribute(static_route("192.168.7.0/24"));
        CHECK(f.dest("192.168.7.0/24") == nullptr);
    }
    SECTION("the route filter rejects the prefix") {
        AsConfig cfg = with_static_redistribution();
        RouteFilter deny;
        deny.name = "deny";
        deny.rules.push_back(RouteFilterRule{prefix("192.168.7.0/24"), false, false});
        deny.implicit_permit = true;
        cfg.filters.push_back(deny);
        cfg.redist.sources.front().route_filter = "deny";
        Fixture f{{iface(0, "10.0.0.1", 24, 10'000'000.0)}, cfg};
        f.start();
        f.eng->redistribute(static_route("192.168.7.0/24"));
        CHECK(f.dest("192.168.7.0/24") == nullptr);
        f.eng->redistribute(static_route("192.168.8.0/24"));
        CHECK(f.dest("192.168.8.0/24") != nullptr);
    }
    SECTION("no metric is configured anywhere, so the protocol is not redistributed") {
        AsConfig cfg;
        cfg.auto_summary = false;
        cfg.redist.enabled = true;
        RedistSource s;
        s.protocol = "rip";
        s.enabled = true;
        cfg.redist.sources.push_back(s);
        Fixture f{{iface(0, "10.0.0.1", 24, 10'000'000.0)}, cfg};
        f.start();
        RedistRoute r;
        r.prefix = prefix("192.168.9.0/24");
        r.source_protocol = "rip";
        r.ext_prot_id = ExtProtocolId::Rip;
        r.out_iface = 0;
        f.eng->redistribute(r);
        CHECK(f.dest("192.168.9.0/24") == nullptr);
    }
}

TEST_CASE("an explicitly configured redistribution metric is used component by component",
          "[eigrp][redist]") {
    AsConfig cfg;
    cfg.auto_summary = false;
    cfg.redist.enabled = true;
    RedistSource s;
    s.protocol = "rip";
    s.enabled = true;
    s.bandwidth = 10'000.0;  // kbit/s -> an inverse bandwidth of 1000
    s.delay = 100.0;
    s.reliability = 200.0;
    s.load = 0.0;
    s.mtu = 1500.0;
    cfg.redist.sources.push_back(s);
    Fixture f{{iface(0, "10.0.0.1", 24, 10'000'000.0)}, cfg};
    f.start();
    RedistRoute r;
    r.prefix = prefix("192.168.9.0/24");
    r.source_protocol = "rip";
    r.ext_prot_id = ExtProtocolId::Rip;
    r.out_iface = 0;
    f.eng->redistribute(r);
    const Destination* d = f.dest("192.168.9.0/24");
    REQUIRE(d != nullptr);
    CHECK(d->routes.front().m.bandwidth == 1000.0);
    CHECK(d->routes.front().m.delay == 100.0);
    // 19.17: the configured reliability is honoured here, unlike in the reference.
    CHECK(d->routes.front().m.reliability == 200.0);
    CHECK(d->routes.front().cost == (1000.0 + 100.0) * 256.0);

    // With the reference's behaviour the reliability is forced to 255.
    Deviations dev;
    dev.opnet_redist_reliability_255 = true;
    Fixture g{{iface(0, "10.0.0.1", 24, 10'000'000.0)}, cfg, dev};
    g.start();
    g.eng->redistribute(r);
    REQUIRE(g.dest("192.168.9.0/24") != nullptr);
    CHECK(g.dest("192.168.9.0/24")->routes.front().m.reliability == kMaxReliability);
}

TEST_CASE("the interface branch of the metric resolution takes every component from the link",
          "[eigrp][redist]") {
    AsConfig cfg;
    cfg.auto_summary = false;
    cfg.redist.enabled = true;
    RedistSource s;
    s.protocol = "ospf";
    s.enabled = true;
    s.delay = kUseInterfaceInfoMetric;  // one sentinel sends every component to the interface
    cfg.redist.sources.push_back(s);
    Fixture f{{iface(0, "10.0.0.1", 24, 10'000'000.0)}, cfg};
    f.start();
    RedistRoute r;
    r.prefix = prefix("192.168.9.0/24");
    r.source_protocol = "ospf";
    r.ext_prot_id = ExtProtocolId::Ospf;
    r.out_iface = 0;
    f.eng->redistribute(r);
    const Destination* d = f.dest("192.168.9.0/24");
    REQUIRE(d != nullptr);
    CHECK(d->routes.front().m.bandwidth == 1000.0);  // 1e7 / (10 Mbit/s in kbit/s)
    CHECK(d->routes.front().m.delay == 100.0);       // the delay table's 10 Mbit/s row
    CHECK(d->routes.front().m.reliability == kMaxReliability);
    CHECK(d->routes.front().m.load == kMaxLoad);
    CHECK(d->routes.front().m.mtu == 1500.0);
}

TEST_CASE("19.13 the reference inserts a redistributed destination at the head",
          "[eigrp][redist]") {
    Deviations dev;
    dev.opnet_head_insert_redistributed = true;
    Fixture f{{iface(0, "10.9.9.1", 24, 10'000'000.0)}, with_static_redistribution(), dev};
    f.start();
    f.eng->redistribute(static_route("192.168.7.0/24"));
    // 192.168.7.0/24 sorts after 10.9.9.0/24, but it landed at the head, which breaks the
    // sorted invariant until the next full sort.
    REQUIRE(f.eng->topology().num_destinations() == 2);
    CHECK(f.eng->topology().at(0).prefix == prefix("192.168.7.0/24"));

    // The default inserts it in sorted position.
    Fixture g{{iface(0, "10.9.9.1", 24, 10'000'000.0)}, with_static_redistribution()};
    g.start();
    g.eng->redistribute(static_route("192.168.7.0/24"));
    REQUIRE(g.eng->topology().num_destinations() == 2);
    CHECK(g.eng->topology().at(0).prefix == prefix("10.9.9.0/24"));
    CHECK(g.eng->topology().at(1).prefix == prefix("192.168.7.0/24"));
}

TEST_CASE("10.3 a per-prefix administrative weight covers the prefixes inside its row",
          "[eigrp][config]") {
    // The row applies to every prefix inside it and the rows are taken in configured order, so a
    // later, more specific row overrides an earlier one -- which is what the attribute's help
    // text asks the user to arrange by entering the rows from the least to the most specific
    // network (spec 10.3, 16.1). Matching the row's prefix exactly meant a /8 row never applied
    // to anything at all.
    AsConfig cfg;
    cfg.auto_summary = false;
    cfg.prefix_admin_weights.emplace_back(prefix("10.0.0.0/8"), 120u);
    cfg.prefix_admin_weights.emplace_back(prefix("10.1.0.0/16"), 95u);

    CHECK(cfg.admin_for(prefix("10.1.2.0/24"), false) == 95u);   // the later, more specific row
    CHECK(cfg.admin_for(prefix("10.2.0.0/24"), false) == 120u);  // only the /8 covers it
    CHECK(cfg.admin_for(prefix("10.0.0.0/8"), false) == 120u);   // a row covers itself
    CHECK(cfg.admin_for(prefix("10.1.0.0/16"), false) == 95u);
    CHECK(cfg.admin_for(prefix("172.16.0.0/24"), false) == kDefaultAdminInternal);
    CHECK(cfg.admin_for(prefix("172.16.0.0/24"), true) == kDefaultAdminExternal);
    // A row overrides the external default too, not only the internal one.
    CHECK(cfg.admin_for(prefix("10.1.2.0/24"), true) == 95u);

    // And it reaches the forwarding entry the engine installs.
    Fixture f{{iface(0, "192.168.0.1", 24, 10'000'000.0)}, cfg};
    f.start();
    f.discover(0, "192.168.0.2");
    f.receive(Opcode::Update, 0, "192.168.0.2",
              {Fixture::tlv("10.1.2.0", 24, "192.168.0.2", 0, 300, 1000, 1),
               Fixture::tlv("10.2.0.0", 24, "192.168.0.2", 0, 300, 1000, 1),
               Fixture::tlv("172.16.3.0", 24, "192.168.0.2", 0, 300, 1000, 1)});
    REQUIRE(f.host.table.count(prefix("10.1.2.0/24")) == 1);
    CHECK(f.host.table.at(prefix("10.1.2.0/24")).front().admin == 95u);
    CHECK(f.host.table.at(prefix("10.2.0.0/24")).front().admin == 120u);
    CHECK(f.host.table.at(prefix("172.16.3.0/24")).front().admin == kDefaultAdminInternal);
}

TEST_CASE("16.2 the three per-AS interface attributes resolve independently", "[eigrp][config]") {
    // `Hello Interval`, `Hold Time` and `Split Horizon` are three tables indexed by AS number, so
    // one interface can serve several ASes with different timers, and each attribute falls back
    // and logs on its own. They used to be one triple per interface whose fallback was driven by
    // `AS(es)`, a different attribute, so two ASes on one node necessarily shared all three.
    IfaceConfig row;
    row.name = "IF0";
    row.runs_eigrp = true;
    row.hello_interval_rows = {{100, 5.0}, {200, 20.0}};
    row.hold_time_rows = {{100, 15.0}};  // AS 200 has no row of its own
    row.split_horizon_rows = {{200, false}};

    std::vector<std::pair<ConfigLog, AttrKind>> log100;
    const ResolvedIface a = resolve_iface(&row, 100, false, log100);
    CHECK(a.hello_period == 5.0);
    CHECK(a.hold_time == 15.0);
    CHECK(a.split_horizon);  // no row for AS 100: the default, with its own log entry
    CHECK(log100 == std::vector<std::pair<ConfigLog, AttrKind>>{
                        {ConfigLog::NoConfForAs, AttrKind::SplitHor}});

    std::vector<std::pair<ConfigLog, AttrKind>> log200;
    const ResolvedIface b = resolve_iface(&row, 200, false, log200);
    CHECK(b.hello_period == 20.0);
    CHECK(b.hold_time == 60.0);  // three times its own hello interval, not AS 100's
    CHECK_FALSE(b.split_horizon);
    CHECK(log200 == std::vector<std::pair<ConfigLog, AttrKind>>{
                        {ConfigLog::NoConfForAs, AttrKind::HoldTime}});

    // An AS with no row in any of the three tables falls back three times and reports it three
    // times, and the hello-against-hold comparison is still made afterwards.
    std::vector<std::pair<ConfigLog, AttrKind>> log300;
    const ResolvedIface c = resolve_iface(&row, 300, false, log300);
    CHECK(c.hello_period == kDefaultHelloInterval);
    CHECK(c.hold_time == kDefaultHoldTimeFactor * kDefaultHelloInterval);
    CHECK(c.split_horizon);
    CHECK(log300.size() == 3);

    // A fallback that does violate the hello-against-hold rule is reported, which it was not
    // while the comparison sat after an early return.
    IfaceConfig slow;
    slow.name = "IF1";
    slow.runs_eigrp = true;
    slow.hello_interval_rows = {{100, 30.0}};
    slow.hold_time_rows = {{100, 10.0}};
    std::vector<std::pair<ConfigLog, AttrKind>> slow_log;
    const ResolvedIface d = resolve_iface(&slow, 100, false, slow_log);
    CHECK(d.hello_period == 30.0);
    CHECK(d.hold_time == 10.0);
    CHECK(slow_log == std::vector<std::pair<ConfigLog, AttrKind>>{
                          {ConfigLog::HelloGreaterThanHold, AttrKind::HelloInt}});

    // A row with no per-AS tables keeps the single-value behaviour, for every AS it serves.
    IfaceConfig plain;
    plain.name = "IF2";
    plain.runs_eigrp = true;
    plain.hello_interval = 7.0;
    plain.split_horizon = false;
    std::vector<std::pair<ConfigLog, AttrKind>> plain_log;
    const ResolvedIface e = resolve_iface(&plain, 100, false, plain_log);
    CHECK(e.hello_period == 7.0);
    CHECK(e.hold_time == kDefaultHoldTimeFactor * 7.0);  // "3 Hello Times"
    CHECK_FALSE(e.split_horizon);
    CHECK(plain_log.empty());
}
