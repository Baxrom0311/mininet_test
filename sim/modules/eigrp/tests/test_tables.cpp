// The topology table itself: the id -> index map that every handler resolves its working lists
// through, the sort invariant of spec 5.3.1, and the cost of both. The engine keeps stable
// destination ids rather than indices (deviation 19.33), so these lookups are on every path.
#include <catch2/catch_test_macros.hpp>

#include <format>
#include <string>

#include "eigrpfix.hpp"

using namespace netlab;
using namespace netlab::eigrp;
using namespace netlab::eigrp::testing;

namespace {

Destination make(std::string_view p, SummaryRole role = SummaryRole::None) {
    Destination d;
    d.prefix = prefix(p);
    d.summary_status = role;
    return d;
}

// What `index_of` must agree with: a scan of the table.
std::optional<std::size_t> scan(const TopologyTable& t, DestId id) {
    for (std::size_t i = 0; i < t.num_destinations(); ++i) {
        if (t.at(i).id == id) return i;
    }
    return std::nullopt;
}

void check_index(const TopologyTable& t, const std::vector<DestId>& ids) {
    for (const DestId id : ids) CHECK(t.index_of(id) == scan(t, id));
    CHECK(t.index_of(kInvalidDestId) == std::nullopt);
    CHECK(t.index_of(999'999) == std::nullopt);
}

}  // namespace

TEST_CASE("the id index follows every insertion, erasure and sort", "[eigrp][tables]") {
    TopologyTable t;
    std::vector<DestId> ids;

    // Sorted inserts land in the middle of the table as often as at its ends, so every stored
    // index behind the insertion point has to move.
    for (const char* p : {"10.5.0.0/16", "10.1.0.0/16", "172.16.9.0/24", "10.1.0.0/24",
                          "10.9.0.0/16", "192.168.1.0/24", "10.0.0.0/8"}) {
        const std::size_t at = t.insert_sorted(make(p));
        ids.push_back(t.at(at).id);
        check_index(t, ids);
        CHECK(t.sorted());
    }
    // Ids are handed out in insertion order and are all distinct.
    for (std::size_t i = 1; i < ids.size(); ++i) CHECK(ids[i] > ids[i - 1]);

    // A summary and its explicit twin share a key; the summary sorts first and both stay findable.
    const std::size_t sum = t.insert_sorted(make("10.0.0.0/8", SummaryRole::AutoAddr));
    ids.push_back(t.at(sum).id);
    check_index(t, ids);
    REQUIRE(t.find(prefix("10.0.0.0/8"), DestType::Summary).has_value());
    REQUIRE(t.find(prefix("10.0.0.0/8"), DestType::Explicit).has_value());
    CHECK(*t.find(prefix("10.0.0.0/8"), DestType::Summary) <
          *t.find(prefix("10.0.0.0/8"), DestType::Explicit));

    SECTION("an erasure in the middle moves everything behind it") {
        const DestId gone = t.at(3).id;
        t.erase(3);
        CHECK(t.index_of(gone) == std::nullopt);
        std::vector<DestId> left;
        for (const DestId id : ids) {
            if (id != gone) left.push_back(id);
        }
        check_index(t, left);
        // And again, from the front and the back.
        const DestId first = t.at(0).id;
        const DestId last = t.at(t.num_destinations() - 1).id;
        t.erase(0);
        t.erase(t.num_destinations() - 1);
        CHECK(t.index_of(first) == std::nullopt);
        CHECK(t.index_of(last) == std::nullopt);
        check_index(t, left);
    }

    SECTION("a head insert dirties the order and a sort restores it and the index") {
        const std::size_t at = t.insert_front(make("172.31.0.0/16"));
        CHECK(at == 0);
        ids.push_back(t.at(0).id);
        CHECK_FALSE(t.sorted());
        check_index(t, ids);  // still resolvable while out of order
        t.sort();
        CHECK(t.sorted());
        check_index(t, ids);
        for (std::size_t i = 1; i < t.num_destinations(); ++i) {
            CHECK_FALSE(TopologyTable::before(t.at(i), t.at(i - 1)));
        }
        // A second sort with nothing out of place is a no-op, and leaves the index alone.
        t.sort();
        check_index(t, ids);
    }
}

TEST_CASE("an id is never handed out twice, even after its destination is erased",
          "[eigrp][tables]") {
    TopologyTable t;
    const std::size_t a = t.insert_sorted(make("10.0.1.0/24"));
    const DestId first = t.at(a).id;
    t.erase(a);
    const std::size_t b = t.insert_sorted(make("10.0.1.0/24"));
    CHECK(t.at(b).id != first);
    CHECK(t.index_of(first) == std::nullopt);
    CHECK(t.index_of(t.at(b).id) == b);
}

TEST_CASE("loading the table costs a constant number of lookups per destination",
          "[eigrp][tables][perf]") {
    // The summary scan used to re-resolve the destination it was given on every iteration, which
    // made learning n routes cubic: O(n) lookups per destination, each a scan of the table. With
    // auto summary on (the default) and 10/8 summarised, the scan runs for every one of these.
    AsConfig cfg;
    cfg.auto_summary = true;
    Fixture f{{iface(0, "10.1.1.1", 24, 100'000'000.0), iface(1, "172.16.1.1", 24, 100'000'000.0)},
              cfg};
    f.start();
    f.discover(0, "10.1.1.2");

    constexpr int kRoutes = 400;
    f.eng->topology().lookups_reset();
    for (int i = 0; i < kRoutes; ++i) {
        const std::string p = std::format("10.{}.{}.0", 10 + i / 200, i % 200);
        f.receive(Opcode::Update, 0, "10.1.1.2",
                  {Fixture::tlv(p, 24, "10.1.1.2", 0, 2000 + 10 * i, 1000, 1)});
    }
    REQUIRE(f.eng->topology().num_destinations() > static_cast<std::size_t>(kRoutes));
    REQUIRE(f.summary("10.0.0.0/8") != nullptr);
    // Measured at 8 lookups per received Update with the scan hoisted; it was ~n/2 before, i.e.
    // 80 000 for this run.
    CHECK(f.eng->topology().lookups() <= 16 * static_cast<std::uint64_t>(kRoutes));
    CHECK(f.eng->topology().sorted());
}

TEST_CASE("a withdrawal longer than the membership threshold lists each destination once",
          "[eigrp][tables][failure]") {
    // The working lists dedupe with an ordered set once they are longer than 32 entries, and with
    // a scan below that. Both paths must give the same answer: a link failure whose destinations
    // were each learned from two neighbours on that link pushes every destination twice, and the
    // triggered Query must still name it once.
    AsConfig cfg;
    cfg.auto_summary = false;
    Fixture f{{iface(0, "10.1.1.1", 24, 100'000'000.0), iface(1, "172.16.1.1", 24, 100'000'000.0)},
              cfg};
    f.start();
    f.discover(0, "10.1.1.2");
    f.discover(0, "10.1.1.3");
    f.discover(1, "172.16.1.2");  // so other neighbours exist and the destinations go active

    constexpr int kRoutes = 60;  // comfortably past the threshold
    std::vector<Ipv4Prefix> learned;
    for (int i = 0; i < kRoutes; ++i) {
        const std::string p = std::format("10.{}.{}.0", 20 + i / 50, i % 50);
        learned.push_back(prefix(p + "/24"));
        f.receive(Opcode::Update, 0, "10.1.1.2", {Fixture::tlv(p, 24, "10.1.1.2", 0, 2000, 1000, 1)});
        f.receive(Opcode::Update, 0, "10.1.1.3", {Fixture::tlv(p, 24, "10.1.1.3", 0, 2100, 1000, 1)});
    }
    for (const Ipv4Prefix& p : learned) {
        const auto di = f.eng->topology().find(p, DestType::Explicit);
        REQUIRE(di.has_value());
        CHECK(f.eng->topology().at(*di).routes.size() == 2);
    }

    f.host.clear_sent();
    f.eng->link_fail_rec(EventType::LinkFail, 0);

    std::map<std::string, int> queried;
    for (const OutMessage& m : f.host.sent) {
        if (m.opcode != Opcode::Query) continue;
        for (const RouteTlv& t : m.tlvs) ++queried[t.prefix().to_string()];
    }
    for (const Ipv4Prefix& p : learned) {
        CHECK(queried[p.to_string()] == 1);
    }
    // And the table itself is still ordered and consistent after the whole withdrawal.
    CHECK(f.eng->topology().sorted());
    for (std::size_t i = 0; i < f.eng->topology().num_destinations(); ++i) {
        const DestId id = f.eng->topology().at(i).id;
        CHECK(f.eng->topology().index_of(id) == i);
    }
}

TEST_CASE("a working list answers membership exactly, scan path and set path alike",
          "[eigrp][tables]") {
    // `add_unique` is `if (!list.contains(id)) list.push_back(id)`, so a membership answer that
    // is wrong in either direction either drops a destination from a message or names it twice.
    // The list scans itself while it is short and keeps an ordered set once it is long, and both
    // paths have to give the same answers through every erase the handlers perform.
    auto fill = [](DestIdList& l, DestId from, DestId to) {
        for (DestId id = from; id <= to; ++id) l.push_back(id);
    };

    SECTION("the scan path") {
        DestIdList l;
        fill(l, 1, 8);
        CHECK(l.size() == 8);
        CHECK(l.contains(1));
        CHECK(l.contains(8));
        CHECK_FALSE(l.contains(9));
        l.erase_at(3);  // id 4
        CHECK_FALSE(l.contains(4));
        CHECK(l.contains(5));
        l.pop_front();
        CHECK_FALSE(l.contains(1));
        CHECK(l.front() == 2);
    }

    SECTION("the set path keeps the same answers") {
        DestIdList l;
        fill(l, 1, 100);  // well past the length at which the set is built
        for (DestId id = 1; id <= 100; ++id) CHECK(l.contains(id));
        CHECK_FALSE(l.contains(0));
        CHECK_FALSE(l.contains(101));

        // Erasing every even id must leave exactly the odd ones reachable -- this is the shape
        // `exclude_active_destinations` uses, and compacting the vector in place while erasing the
        // leftover tail values from the set would drop ids the list still holds.
        l.erase_if([](DestId id) { return id % 2 == 0; });
        CHECK(l.size() == 50);
        for (DestId id = 1; id <= 100; ++id) {
            INFO("id " << id);
            CHECK(l.contains(id) == (id % 2 == 1));
        }
        // The order of what is left is the order it was added in.
        DestId expect = 1;
        for (const DestId id : l) {
            CHECK(id == expect);
            expect += 2;
        }
        // An id that was erased can be added again, and exactly once: this is the merge a
        // handler performs after excluding the active destinations.
        for (DestId id = 2; id <= 100; id += 2) {
            if (!l.contains(id)) l.push_back(id);
            if (!l.contains(id)) l.push_back(id);  // the second attempt must be refused
        }
        CHECK(l.size() == 100);
        std::vector<DestId> seen(l.begin(), l.end());
        std::sort(seen.begin(), seen.end());
        CHECK(std::unique(seen.begin(), seen.end()) == seen.end());

        // Erasing everything falls back to the scan path, still exactly.
        l.erase_if([](DestId) { return true; });
        CHECK(l.empty());
        CHECK_FALSE(l.contains(1));
        l.push_back(7);
        CHECK(l.contains(7));
        l.clear();
        CHECK(l.empty());
        CHECK_FALSE(l.contains(7));
    }

    SECTION("erase_if that removes nothing leaves the list alone") {
        DestIdList l;
        fill(l, 1, 60);
        l.erase_if([](DestId) { return false; });
        CHECK(l.size() == 60);
        for (DestId id = 1; id <= 60; ++id) CHECK(l.contains(id));
    }

    SECTION("push_front keeps the order and the membership") {
        DestIdList l;
        fill(l, 1, 40);
        l.push_front(99);
        CHECK(l.front() == 99);
        CHECK(l.contains(99));
        CHECK(l[1] == 1);
        CHECK(l.size() == 41);
    }
}
