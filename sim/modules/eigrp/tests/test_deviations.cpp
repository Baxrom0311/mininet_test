// One case per switch of section 19 that the other files do not already exercise both ways, so
// that no switch is carried without a test that can fail.
#include <catch2/catch_test_macros.hpp>

#include "eigrpfix.hpp"

using namespace netlab::eigrp;
using namespace netlab::eigrp::testing;

namespace {

Fixture two_neighbours(AsConfig cfg = {}, Deviations dev = {}) {
    cfg.auto_summary = false;
    Fixture f{{iface(0, "10.0.0.1", 24, 10'000'000.0), iface(1, "10.0.1.1", 24, 10'000'000.0)},
              std::move(cfg), dev};
    f.start();
    f.discover(0, "10.0.0.2");
    f.discover(1, "10.0.1.2");
    f.host.clear_sent();
    return f;
}

// Drives `172.16.9.0/24`, learned through A on interface 0, into the active state by an
// unreachable report from A (the only Update that can, see 19.34).
void drive_active(Fixture& f) {
    f.receive(Opcode::Update, 0, "10.0.0.2", {Fixture::tlv("172.16.9.0", 24, "10.0.0.2", 1000.0, 0.0)});
    RouteTlv dead = Fixture::tlv("172.16.9.0", 24, "10.0.0.2", kInfiniteMetric, 0.0);
    dead.m.load = kLoadInfinite;
    f.receive(Opcode::Update, 0, "10.0.0.2", {dead});
}

}  // namespace

TEST_CASE("19.5 going active keeps or withdraws the FIB entry", "[eigrp][deviations]") {
    SECTION("the default keeps it, updated to the worse metric") {
        Fixture f = two_neighbours();
        drive_active(f);
        REQUIRE(f.dest("172.16.9.0/24")->status == DestStatus::Active);
        REQUIRE(f.host.fib_count(prefix("172.16.9.0/24")) == 1);
        const FibCall& c = f.host.table.at(prefix("172.16.9.0/24")).front();
        CHECK(c.next_hop == addr("10.0.0.2"));
        CHECK(c.metric == kInfiniteMetric);
    }
    SECTION("the switch withdraws it instead") {
        Deviations dev;
        dev.withdraw_fib_on_active = true;
        Fixture f = two_neighbours(AsConfig{}, dev);
        drive_active(f);
        REQUIRE(f.dest("172.16.9.0/24")->status == DestStatus::Active);
        CHECK(f.host.table.find(prefix("172.16.9.0/24")) == f.host.table.end());
    }
}

TEST_CASE("19.8 the successor count at DUAL completion agrees either way",
          "[eigrp][deviations]") {
    // Going active requires the destination to have exactly one route, so its successor count is
    // always 1 when DUAL starts and the two settings cannot diverge on any reachable path. The
    // flag is the defensive reset the spec asks for; this pins the equivalence rather than
    // claiming a difference.
    auto run = [](bool opnet) {
        Deviations dev;
        dev.opnet_keep_successor_count_on_dual_complete = opnet;
        Fixture f = two_neighbours(AsConfig{}, dev);
        drive_active(f);
        REQUIRE(f.dest("172.16.9.0/24")->status == DestStatus::Active);
        f.receive(Opcode::Reply, 1, "10.0.1.2",
                  {Fixture::tlv("172.16.9.0", 24, "10.0.1.2", 500.0, 0.0)});
        const Destination* d = f.dest("172.16.9.0/24");
        REQUIRE(d != nullptr);
        REQUIRE(d->status == DestStatus::Passive);
        return std::make_pair(d->successor_count, static_cast<int>(d->routes.size()));
    };
    CHECK(run(false) == run(true));
    CHECK(run(false).first == 1);
}

TEST_CASE("19.9 a delayed reply to a querier that has gone is sent to nobody",
          "[eigrp][deviations]") {
    // The reachable paths all clear `query_neighbor` (the failure handler clears it for the
    // neighbour it gives up on), so the stale state is constructed here directly to pin what
    // `delayed_replies_send` does with it: nothing is sent, and by default the field is cleared
    // anyway rather than left pointing at an address that no longer exists.
    auto run = [](bool opnet) {
        Deviations dev;
        dev.opnet_stale_query_neighbor = opnet;
        Fixture f = two_neighbours(AsConfig{}, dev);
        f.receive(Opcode::Update, 0, "10.0.0.2",
                  {Fixture::tlv("172.16.9.0", 24, "10.0.0.2", 1000.0, 0.0)});
        const auto index = f.eng->topology().find(prefix("172.16.9.0/24"), DestType::Explicit);
        REQUIRE(index.has_value());
        Destination& d = f.eng->topology().at(*index);
        d.query_neighbor = addr("10.9.9.9");  // a neighbour this router has never had
        d.has_query_neighbor = true;
        f.host.clear_sent();
        // Completing DUAL on it queues the delayed reply, which cannot be delivered.
        RouteTlv dead = Fixture::tlv("172.16.9.0", 24, "10.0.0.2", kInfiniteMetric, 0.0);
        dead.m.load = kLoadInfinite;
        f.receive(Opcode::Update, 0, "10.0.0.2", {dead});
        f.receive(Opcode::Reply, 1, "10.0.1.2",
                  {Fixture::tlv("172.16.9.0", 24, "10.0.1.2", 500.0, 0.0)});
        const Destination* after = f.dest("172.16.9.0/24");
        REQUIRE(after != nullptr);
        REQUIRE(after->status == DestStatus::Passive);
        return std::make_pair(after->has_query_neighbor, f.host.count(Opcode::Reply));
    };
    const auto fixed = run(false);
    const auto reference = run(true);
    CHECK(fixed.second == 0);      // nothing is sent either way
    CHECK(reference.second == 0);
    CHECK_FALSE(fixed.first);      // the default clears the field
    CHECK(reference.first);        // the reference leaves it pointing at the dead neighbour
}

TEST_CASE("19.11 split horizon applies to queries only with the switch",
          "[eigrp][deviations]") {
    // Two neighbours on the interface the query came in on. By default only the sender is spared
    // (19.7); with split horizon applied to every path the whole interface is.
    auto queried_addresses = [](bool all_paths, bool split_horizon) {
        Deviations dev;
        dev.split_horizon_all_paths = all_paths;
        AsConfig cfg;
        cfg.auto_summary = false;
        Fixture f{{iface(0, "10.0.1.2", 24, 10'000'000.0), iface(1, "10.0.2.1", 24, 10'000'000.0)},
                  cfg, dev};
        f.rows[0].split_horizon = split_horizon;
        f.start();
        f.discover(0, "10.0.1.1");
        f.discover(0, "10.0.1.3");
        f.discover(1, "10.0.2.2");
        f.receive(Opcode::Update, 0, "10.0.1.1",
                  {Fixture::tlv("172.16.9.0", 24, "10.0.1.1", 1000.0, 0.0)});
        const double fd = f.dest("172.16.9.0/24")->fd;
        f.host.clear_sent();
        f.receive(Opcode::Query, 0, "10.0.1.1", {Fixture::tlv("172.16.9.0", 24, "10.0.1.1", fd, 0.0)});
        std::vector<Ipv4Address> out;
        for (const OutMessage& m : f.host.sent) {
            if (m.opcode == Opcode::Query) out.push_back(m.dest_addr);
        }
        return out;
    };
    CHECK(queried_addresses(false, true) ==
          std::vector<Ipv4Address>{addr("10.0.1.3"), addr("10.0.2.2")});
    CHECK(queried_addresses(true, true) == std::vector<Ipv4Address>{addr("10.0.2.2")});
    // With split horizon off on that interface the switch changes nothing.
    CHECK(queried_addresses(true, false) ==
          std::vector<Ipv4Address>{addr("10.0.1.3"), addr("10.0.2.2")});
}

TEST_CASE("19.4 the destination list is sorted whichever way the switch is set",
          "[eigrp][deviations]") {
    // This port inserts in sorted position, so the list is ordered by construction; the switch
    // only decides whether the update handler re-sorts afterwards. The one path that can break
    // the order is the reference's head insert for a redistributed destination (19.13), and the
    // re-sort is what repairs it.
    auto sorted = [](const TopologyTable& t) {
        for (std::size_t i = 1; i < t.num_destinations(); ++i) {
            if (TopologyTable::before(t.at(i), t.at(i - 1))) return false;
        }
        return true;
    };
    AsConfig cfg;
    cfg.auto_summary = false;
    cfg.redist.enabled = true;
    RedistSource s;
    s.protocol = "static";
    s.enabled = true;
    cfg.redist.sources.push_back(s);

    Deviations dev;
    dev.opnet_head_insert_redistributed = true;
    dev.sort_after_update = false;
    Fixture f{{iface(0, "10.9.9.1", 24, 10'000'000.0)}, cfg, dev};
    f.start();
    f.discover(0, "10.9.9.2");
    RedistRoute r;
    r.action = RedistAction::Add;
    r.prefix = prefix("192.168.7.0/24");
    r.source_protocol = "static";
    r.ext_prot_id = ExtProtocolId::StaticRoute;
    r.out_iface = 0;
    r.configured = MetricComponents{kStaticRedistMetric, kStaticRedistMetric, kStaticRedistMetric,
                                    kStaticRedistMetric, kStaticRedistMetric};
    r.have_configured = true;
    f.eng->redistribute(r);
    REQUIRE_FALSE(sorted(f.eng->topology()));
    // An update arrives and, with the re-sort switched off, the order stays broken.
    f.receive(Opcode::Update, 0, "10.9.9.2", {Fixture::tlv("172.16.1.0", 24, "10.9.9.2", 1000.0, 0.0)});
    CHECK_FALSE(sorted(f.eng->topology()));

    // With the re-sort on (the default), the same sequence ends sorted.
    Deviations dev2;
    dev2.opnet_head_insert_redistributed = true;
    Fixture g{{iface(0, "10.9.9.1", 24, 10'000'000.0)}, cfg, dev2};
    g.start();
    g.discover(0, "10.9.9.2");
    g.eng->redistribute(r);
    REQUIRE_FALSE(sorted(g.eng->topology()));
    g.receive(Opcode::Update, 0, "10.9.9.2", {Fixture::tlv("172.16.1.0", 24, "10.9.9.2", 1000.0, 0.0)});
    CHECK(sorted(g.eng->topology()));
}

TEST_CASE("19.6 every FIB call names a resolved outgoing interface", "[eigrp][deviations]") {
    // The three paths where the reference reads `port_info` uninitialised are an update that
    // drives a destination active, the Balanced branch of the successor recount, and the
    // connected network behind a failed link. None of them may leave the interface undecided.
    Fixture f = two_neighbours();
    f.receive(Opcode::Update, 0, "10.0.0.2", {Fixture::tlv("172.16.9.0", 24, "10.0.0.2", 1000.0, 0.0)});
    f.receive(Opcode::Update, 1, "10.0.1.2", {Fixture::tlv("172.16.9.0", 24, "10.0.1.2", 900.0, 100.0)});
    drive_active(f);
    f.eng->link_fail_rec(EventType::LinkFail, 1);
    for (const FibCall& c : f.host.fib_calls) {
        if (c.op == FibOp::RouteDelete || c.op == FibOp::DeleteNextHop) continue;
        INFO(c.prefix.to_string() << " op " << static_cast<int>(c.op));
        if (c.null0) {
            CHECK(c.out_iface == -1);  // a summary's discard route names no interface
        } else {
            CHECK(c.out_iface >= 0);
        }
    }
}
