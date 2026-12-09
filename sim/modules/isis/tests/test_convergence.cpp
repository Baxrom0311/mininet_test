// Convergence on a real topology, with the whole expected routing table and every event time
// computed by hand from the spec's constants (spec-isis.md sections 4.2, 4.3, 13, 14).
//
//            10.0.1.0/30        10.0.3.0/30
//        A ----------------- B ----------------- D
//        |                                       |
//        | 10.0.2.0/30                           | 10.0.4.0/30
//        +----------------- C -------------------+
//
// Every link is point-to-point, level-1, one area, every interface metric 10, and every router
// owns one stub /24, also at metric 10. A's distance to D's stub is therefore 10 + 10 + 10 = 30
// over two equal-cost paths.
#include <catch2/catch_test_macros.hpp>

#include "isisnet.hpp"

using namespace netlab::isis;
using namespace netlab::isis::testing;

namespace {

void diamond(IsisNet& t) {
    t.add("A", router("1111.1111.1111",
                      {p2p("10.0.1.1", "255.255.255.252", Level::L1),
                       p2p("10.0.2.1", "255.255.255.252", Level::L1),
                       bcast("10.1.1.1")},
                      Level::L1));
    t.add("B", router("2222.2222.2222",
                      {p2p("10.0.1.2", "255.255.255.252", Level::L1),
                       p2p("10.0.3.1", "255.255.255.252", Level::L1),
                       bcast("10.1.2.1")},
                      Level::L1));
    t.add("C", router("3333.3333.3333",
                      {p2p("10.0.2.2", "255.255.255.252", Level::L1),
                       p2p("10.0.4.1", "255.255.255.252", Level::L1),
                       bcast("10.1.3.1")},
                      Level::L1));
    t.add("D", router("4444.4444.4444",
                      {p2p("10.0.3.2", "255.255.255.252", Level::L1),
                       p2p("10.0.4.2", "255.255.255.252", Level::L1),
                       bcast("10.1.4.1")},
                      Level::L1));
    t.connect("A", 0, "B", 0);
    t.connect("A", 1, "C", 0);
    t.connect("B", 1, "D", 0);
    t.connect("C", 1, "D", 1);
}

}  // namespace

TEST_CASE("convergence: the whole route table of a four-router diamond, and when it appears") {
    IsisNet t;
    diamond(t);
    // 10.000: every adjacency is Up (an ISH creates the neighbour and its IIH raises it in the
    // same event). 10.100: every router generates its LSP and the flood carries it everywhere.
    // 10.500: the first SPF.
    REQUIRE(t.run(sec(10.0)));
    for (const char* name : {"A", "B", "C", "D"}) {
        CHECK(t.fsm(name, 0, Level::L1)->num_up_neighbors == 1);
        CHECK(t.fsm(name, 1, Level::L1)->num_up_neighbors == 1);
        CHECK(t.lsp_count(name, Level::L1) == 0);
    }
    REQUIRE(t.run(sec(10.1)));
    for (const char* name : {"A", "B", "C", "D"}) CHECK(t.lsp_count(name, Level::L1) == 4);
    CHECK(t.system("A")->rte_table.entries.empty());
    REQUIRE(t.run(sec(10.5)));

    // A's whole table, every cost computed by hand.
    struct Expected {
        const char* prefix;
        std::uint64_t cost;
        std::size_t hops;
    };
    const Expected a_table[] = {
        {"10.0.1.0/30", 10, 1},  // its own link to B
        {"10.0.2.0/30", 10, 1},  // its own link to C
        {"10.1.1.0/24", 10, 1},  // its own stub
        {"10.0.3.0/30", 20, 1},  // B's link to D: 10 to B + 10
        {"10.0.4.0/30", 20, 1},  // C's link to D: 10 to C + 10
        {"10.1.2.0/24", 20, 1},  // B's stub
        {"10.1.3.0/24", 20, 1},  // C's stub
        {"10.1.4.0/24", 30, 2},  // D's stub, equally far through B and through C
    };
    for (const Expected& e : a_table) {
        const RteEntry* entry = t.route("A", e.prefix);
        REQUIRE(entry != nullptr);
        CHECK(entry->cost == e.cost);
        CHECK(entry->rte_type == RteType::L1Internal);
        CHECK(entry->next_hops.size() == e.hops);
    }
    CHECK(t.system("A")->rte_table.entries.size() == 8);
    // The two next hops of D's stub are B and C, and they leave by different interfaces.
    const RteEntry* far = t.route("A", "10.1.4.0/24");
    REQUIRE(far != nullptr);
    CHECK(far->next_hops[0].address == a4("10.0.1.2"));
    CHECK(far->next_hops[0].intf_index == 0);
    CHECK(far->next_hops[1].address == a4("10.0.2.2"));
    CHECK(far->next_hops[1].intf_index == 1);
    // And the IP table holds them with the administrative distance of spec 14.5.
    const netlab::ip::ModuleData* md = t.ip_data("A");
    REQUIRE(md != nullptr);
    bool found = false;
    for (const netlab::ip::RouteEntry& e : md->fib.entries()) {
        if (e.prefix != p4("10.1.4.0/24")) continue;
        CHECK(e.proto == netlab::ip::RouteProto::Isis);
        CHECK(e.admin_distance == 115);
        CHECK(e.hops.size() == 2);
        found = true;
    }
    CHECK(found);
    CHECK(t.errors().empty());
}

TEST_CASE("the administrative weight, and the per-prefix table that overrides it") {
    IsisNet t;
    // A owns two stubs: one the per-prefix row of B names, one it does not. A route to a
    // connected subnet always loses to the connected entry in the IP table, so both prefixes
    // have to be remote for B to install them at all.
    t.add("A", router("1111.1111.1111",
                      {p2p("10.0.1.1", "255.255.255.252", Level::L1), bcast("10.1.1.1"),
                       bcast("10.1.3.1")},
                      Level::L1));
    RouterSpec b = router("2222.2222.2222",
                          {p2p("10.0.1.2", "255.255.255.252", Level::L1), bcast("10.1.2.1")},
                          Level::L1);
    // B installs every IS-IS route with 90, except 10.1.1.0/24, which gets 170.
    b.admin_weight = 90;
    b.prefix_weights.push_back(ProcessConfig::PrefixWeight{"10.1.1.0", "0.0.0.255", 170});
    t.add("B", b);
    t.connect("A", 0, "B", 0);
    REQUIRE(t.run(sec(15.0)));
    CHECK(t.system("B")->rte_table.admin_weight == 90);
    const netlab::ip::ModuleData* md = t.ip_data("B");
    REQUIRE(md != nullptr);
    bool saw_override = false;
    bool saw_default = false;
    for (const netlab::ip::RouteEntry& e : md->fib.entries()) {
        if (e.proto != netlab::ip::RouteProto::Isis) continue;
        if (e.prefix == p4("10.1.1.0/24")) {
            CHECK(e.admin_distance == 170);
            saw_override = true;
        } else if (e.prefix == p4("10.1.3.0/24")) {
            CHECK(e.admin_distance == 90);
            saw_default = true;
        }
    }
    CHECK(saw_override);
    CHECK(saw_default);
    // A, with the default weight, installs the same prefixes at 115.
    const netlab::ip::ModuleData* a_md = t.ip_data("A");
    REQUIRE(a_md != nullptr);
    for (const netlab::ip::RouteEntry& e : a_md->fib.entries()) {
        if (e.proto != netlab::ip::RouteProto::Isis) continue;
        CHECK(e.admin_distance == 115);
    }
    CHECK(t.errors().empty());
}

TEST_CASE("convergence: a link failure is repaired 0.5 s after the LSPs that report it") {
    IsisNet t;
    diamond(t);
    t.fail_link("A", 0, sec(60.0));
    REQUIRE(t.run(sec(59.0)));
    REQUIRE(t.route("A", "10.1.4.0/24") != nullptr);
    CHECK(t.route("A", "10.1.4.0/24")->next_hops.size() == 2);
    CHECK(*t.cost("A", "10.0.3.0/30") == 20);
    const std::uint64_t spf_before = t.counters("A").spf_runs;
    const std::uint64_t gen_before = t.counters("A").lsp_generated;

    // 60.000: the link fails, so A's interface FSM goes Down and the root is told. 60.100: A
    // generates a new LSP without B. 60.500: the SPF that follows.
    REQUIRE(t.run(sec(60.0)));
    CHECK(t.fsm("A", 0, Level::L1)->state == IntfState::Down);
    CHECK(t.counters("A").ls_fail_recover_posted >= 1);
    CHECK(t.counters("A").lsp_generated == gen_before);
    REQUIRE(t.run(sec(60.1)));
    CHECK(t.counters("A").lsp_generated == gen_before + 1);
    CHECK(t.counters("A").spf_runs == spf_before);
    REQUIRE(t.run(sec(60.5)));
    CHECK(t.counters("A").spf_runs > spf_before);

    // The new table: everything that went through B now goes through C, one hop further. Only
    // A's side of the link failed, so B goes on advertising the link's subnet and A reaches it
    // the long way round: 10 to C + 10 to D + 10 to B + 10 for the subnet.
    REQUIRE(t.cost("A", "10.0.1.0/30").has_value());
    CHECK(*t.cost("A", "10.0.1.0/30") == 40);
    REQUIRE(t.cost("A", "10.1.4.0/24").has_value());
    CHECK(*t.cost("A", "10.1.4.0/24") == 30);        // 10 to C + 10 to D + 10
    CHECK(t.route("A", "10.1.4.0/24")->next_hops.size() == 1);
    CHECK(t.route("A", "10.1.4.0/24")->next_hops.front().address == a4("10.0.2.2"));
    REQUIRE(t.cost("A", "10.1.2.0/24").has_value());
    CHECK(*t.cost("A", "10.1.2.0/24") == 40);        // B's stub is now 10+10+10+10 away
    REQUIRE(t.cost("A", "10.0.3.0/30").has_value());
    CHECK(*t.cost("A", "10.0.3.0/30") == 30);        // B's link to D, now reached through C
    CHECK(t.errors().empty());
}

TEST_CASE("convergence: the recovery puts the table back exactly") {
    IsisNet t;
    diamond(t);
    t.fail_link("A", 0, sec(60.0));
    t.recover_link("A", 0, sec(120.0));
    REQUIRE(t.run(sec(59.0)));
    std::vector<std::pair<std::string, std::uint64_t>> before;
    for (const auto& e : t.system("A")->rte_table.entries) before.emplace_back(e->dest.to_string(), e->cost);
    REQUIRE(t.run(sec(100.0)));
    CHECK(*t.cost("A", "10.1.2.0/24") == 40);
    // The link comes back at 120.000, but the adjacency is not instant. Only an ISH creates a
    // neighbour (spec 5.7), and the two sides' ISH chains are out of step: B's periodic ISH for
    // this interface fires while A's circuit is still Down, A's own ISH reaches a B that then
    // answers with an IIH A has no neighbour for yet, and A's neighbour appears only at B's
    // next periodic ISH -- after which it still needs an IIH to reach Up. The adjacency is
    // therefore back within two hello intervals of the recovery, not inside the event.
    REQUIRE(t.run(sec(120.0)));
    CHECK(t.fsm("A", 0, Level::L1)->state == IntfState::P2P);
    CHECK(t.fsm("A", 0, Level::L1)->num_up_neighbors == 0);
    REQUIRE(t.run(sec(141.0)));
    CHECK(t.fsm("A", 0, Level::L1)->num_up_neighbors == 1);
    // And 0.1 s plus 0.5 s later the route table is exactly what it was before the failure.
    REQUIRE(t.run(sec(142.0)));
    std::vector<std::pair<std::string, std::uint64_t>> after;
    for (const auto& e : t.system("A")->rte_table.entries) after.emplace_back(e->dest.to_string(), e->cost);
    CHECK(after == before);
    CHECK(t.errors().empty());
}

TEST_CASE("convergence: every router agrees on the distances") {
    IsisNet t;
    diamond(t);
    REQUIRE(t.run(sec(15.0)));
    // The diamond is symmetric, so each router's distance to the opposite stub is 30 over two
    // paths and to a neighbour's stub 20 over one.
    CHECK(*t.cost("A", "10.1.4.0/24") == 30);
    CHECK(t.route("A", "10.1.4.0/24")->next_hops.size() == 2);
    CHECK(*t.cost("D", "10.1.1.0/24") == 30);
    CHECK(t.route("D", "10.1.1.0/24")->next_hops.size() == 2);
    CHECK(*t.cost("B", "10.1.3.0/24") == 30);
    CHECK(t.route("B", "10.1.3.0/24")->next_hops.size() == 2);
    CHECK(*t.cost("C", "10.1.2.0/24") == 30);
    CHECK(*t.cost("B", "10.1.1.0/24") == 20);
    CHECK(*t.cost("C", "10.1.4.0/24") == 20);
    // And every database holds the same four LSPs, every one at sequence number 1.
    for (const char* name : {"A", "B", "C", "D"}) {
        CHECK(t.lsp_count(name, Level::L1) == 4);
        const AreaLspDb* db = lsp_dbase_find(*t.system(name), Level::L1);
        REQUIRE(db != nullptr);
        for (const auto& lsp : db->lsps) CHECK(lsp->sequence_num == 1);
    }
    CHECK(t.errors().empty());
}
