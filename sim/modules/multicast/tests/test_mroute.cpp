// The multicast route table: entry classification, the three lookups, insertion order and the
// oif add/remove rules (spec 14.2, 14.3, 14.8, 14.9).
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "netlab/multicast/mroute.hpp"

using namespace netlab::multicast;
using netlab::SimTime;
using netlab::netaddr::Ipv4Address;

namespace {

Ipv4Address a4(std::string_view s) { return *Ipv4Address::parse(s); }

// A table with recording hooks and a scriptable clock.
struct Fixture {
    MrouteTable table;
    SimTime clock{};
    std::vector<std::pair<RteId, std::int32_t>> scheduled;  // (entry, interface)
    std::vector<std::int32_t> cancelled;
    std::vector<RteId> entry_timers_cancelled;
    std::vector<Ipv4Address> convergence;

    Fixture() {
        MrouteHooks h;
        h.clock = [this] { return clock; };
        h.schedule_oif_timeout = [this](RteEntry& e, OifEntry& o) { scheduled.emplace_back(e.id, o.out_intf); };
        h.cancel_oif_timeout = [this](OifEntry& o) { cancelled.push_back(o.out_intf); };
        h.cancel_entry_timers = [this](RteEntry& e) { entry_timers_cancelled.push_back(e.id); };
        h.convergence = [this](Ipv4Address g) { convergence.push_back(g); };
        table.set_hooks(h);
    }

    RteEntry& add_st(std::string_view grp, std::string_view rp) {
        RteEntry e;
        e.grp_addr = a4(grp);
        e.src_addr = a4(rp);
        e.wc_flag = true;
        e.rpt_flag = true;
        return table.add(std::move(e), true);
    }
    RteEntry& add_sg(std::string_view grp, std::string_view src, bool spt = false, bool rpt = false) {
        RteEntry e;
        e.grp_addr = a4(grp);
        e.src_addr = a4(src);
        e.spt_flag = spt;
        e.rpt_flag = rpt;
        return table.add(std::move(e), false);
    }
    void at(double seconds) { clock = SimTime::from_seconds(seconds); }
};

}  // namespace

TEST_CASE("only four flag combinations classify; anything else is invalid") {
    RteEntry e;
    e.wc_flag = true;
    e.rpt_flag = true;
    CHECK(classify(e) == EntryType::SharedTree);
    e.wc_flag = false;
    CHECK(classify(e) == EntryType::SgRpt);
    e.rpt_flag = false;
    e.spt_flag = true;
    CHECK(classify(e) == EntryType::SgSpt);
    e.spt_flag = false;
    CHECK(classify(e) == EntryType::Sg);
    // Illegal: wc set without rpt.
    e.wc_flag = true;
    CHECK(classify(e) == EntryType::Invalid);
    // Illegal: rpt and spt together.
    e.wc_flag = false;
    e.rpt_flag = true;
    e.spt_flag = true;
    CHECK(classify(e) == EntryType::Invalid);
}

TEST_CASE("insertion order: (S,G) at the head, (*,G) at the tail (spec 14.9)") {
    Fixture f;
    f.add_st("225.1.1.1", "10.0.2.2");
    f.add_sg("225.1.1.1", "10.0.9.9");
    f.add_sg("225.1.1.1", "10.0.8.8");
    f.add_st("225.2.2.2", "10.0.2.2");
    REQUIRE(f.table.size() == 4);
    CHECK(f.table.at(0).src_addr == a4("10.0.8.8"));
    CHECK(f.table.at(1).src_addr == a4("10.0.9.9"));
    CHECK(f.table.at(2).wc_flag);
    CHECK(f.table.at(2).grp_addr == a4("225.1.1.1"));
    CHECK(f.table.at(3).grp_addr == a4("225.2.2.2"));
    // Every add triggers a convergence event for its group.
    REQUIRE(f.convergence.size() == 4);
    CHECK(f.convergence[0] == a4("225.1.1.1"));
    CHECK(f.convergence[3] == a4("225.2.2.2"));
}

TEST_CASE("lookup (a) exact() is one-sided and keys a (*,G) entry on the RP address") {
    Fixture f;
    f.add_st("225.1.1.1", "10.0.2.2");
    f.add_sg("225.1.1.1", "10.0.9.9");
    CHECK(f.table.exact(a4("225.1.1.1"), a4("10.0.2.2"), true) != nullptr);
    // The (*,G) entry is not found with wc = false, nor with the source's address.
    CHECK(f.table.exact(a4("225.1.1.1"), a4("10.0.2.2"), false) == nullptr);
    CHECK(f.table.exact(a4("225.1.1.1"), a4("10.0.9.9"), true) == nullptr);
    CHECK(f.table.exact(a4("225.1.1.1"), a4("10.0.9.9"), false) != nullptr);
    CHECK(f.table.exact(a4("225.9.9.9"), a4("10.0.2.2"), true) == nullptr);
}

TEST_CASE("lookup (b) forward() applies the RPF check and the SPT short circuit") {
    Fixture f;
    RteEntry& st = f.add_st("225.1.1.1", "10.0.2.2");
    st.in_intf = 0;
    st.in_intf_addr = a4("10.0.0.2");
    RteEntry& sg = f.add_sg("225.1.1.1", "10.0.9.9");
    sg.in_intf = 1;

    // RPF ok on the (S,G) entry.
    CHECK(f.table.forward(a4("225.1.1.1"), a4("10.0.9.9"), 1) == &sg);
    // RPF fails on a non-SPT (S,G) entry: the (*,G) entry may still match.
    CHECK(f.table.forward(a4("225.1.1.1"), a4("10.0.9.9"), 0) == &st);
    // RPF fails on an SPT entry: the whole search aborts and the packet is dropped.
    sg.spt_flag = true;
    CHECK(f.table.forward(a4("225.1.1.1"), a4("10.0.9.9"), 0) == nullptr);
    // "I am the RP": an undefined iif accepts from anywhere.
    sg.spt_flag = false;
    sg.in_intf = kIfaceUndef;
    CHECK(f.table.forward(a4("225.1.1.1"), a4("10.0.9.9"), 7) == &sg);
    // The caller says "do not RPF-check".
    sg.in_intf = 1;
    CHECK(f.table.forward(a4("225.1.1.1"), a4("10.0.9.9"), kIfaceUndef) == &sg);
    // A source with no (S,G) entry falls through to the (*,G) entry when the iif matches.
    CHECK(f.table.forward(a4("225.1.1.1"), a4("10.0.7.7"), 0) == &st);
    CHECK(f.table.forward(a4("225.1.1.1"), a4("10.0.7.7"), 3) == nullptr);
    CHECK(f.table.forward(a4("225.3.3.3"), a4("10.0.7.7"), 0) == nullptr);
}

TEST_CASE("a new oif is created with the right flags and triggers convergence once") {
    Fixture f;
    RteEntry& st = f.add_st("225.1.1.1", "10.0.2.2");
    f.convergence.clear();
    f.at(10.0);

    // A downstream oif: the address and holdtime are stored and an expiry is scheduled.
    CHECK(oif_add(f.table, st, 1, a4("10.0.1.5"), 210.0, false) == OifAdd::Created);
    REQUIRE(st.oifs.size() == 1);
    CHECK(st.oifs[0].out_intf == 1);
    CHECK(st.oifs[0].downstream_entry);
    CHECK_FALSE(st.oifs[0].local_entry);
    CHECK(st.oifs[0].out_intf_addr == a4("10.0.1.5"));
    CHECK(st.oifs[0].hold_time == 210.0);
    CHECK(st.oifs[0].last_update_time == SimTime::from_seconds(10.0));
    CHECK(st.oifs[0].expire_time() == SimTime::from_seconds(220.0));
    REQUIRE(f.scheduled.size() == 1);
    CHECK(f.scheduled[0].second == 1);
    REQUIRE(f.convergence.size() == 1);

    // A local oif: nothing is scheduled and an infinite holdtime never expires.
    CHECK(oif_add(f.table, st, 2, a4("10.0.2.9"), kInfiniteHoldtime, true) == OifAdd::Created);
    REQUIRE(st.oifs.size() == 2);
    CHECK(st.oifs[1].local_entry);
    CHECK_FALSE(st.oifs[1].downstream_entry);
    CHECK_FALSE(st.oifs[1].expires());
    CHECK(f.scheduled.size() == 1);
    CHECK(f.convergence.size() == 2);
}

TEST_CASE("refreshing a downstream oif reschedules it and triggers no convergence") {
    Fixture f;
    RteEntry& st = f.add_st("225.1.1.1", "10.0.2.2");
    f.at(10.0);
    (void)oif_add(f.table, st, 1, a4("10.0.1.5"), 210.0, false);
    f.convergence.clear();
    f.scheduled.clear();
    f.at(70.0);
    CHECK(oif_add(f.table, st, 1, a4("10.0.1.5"), 210.0, false) == OifAdd::Refreshed);
    REQUIRE(st.oifs.size() == 1);
    CHECK(st.oifs[0].last_update_time == SimTime::from_seconds(70.0));
    CHECK(st.oifs[0].expire_time() == SimTime::from_seconds(280.0));
    CHECK(f.scheduled.size() == 1);
    CHECK(f.convergence.empty());
}

TEST_CASE("a local join on an existing downstream oif only sets the local flag") {
    Fixture f;
    RteEntry& st = f.add_st("225.1.1.1", "10.0.2.2");
    (void)oif_add(f.table, st, 1, a4("10.0.1.5"), 210.0, false);
    f.scheduled.clear();
    CHECK(oif_add(f.table, st, 1, a4("10.0.1.9"), kInfiniteHoldtime, true) == OifAdd::Refreshed);
    CHECK(st.oifs[0].local_entry);
    CHECK(st.oifs[0].downstream_entry);
    CHECK(st.oifs[0].out_intf_addr == a4("10.0.1.5"));  // untouched by the local arm
    CHECK(st.oifs[0].hold_time == 210.0);
    CHECK(f.scheduled.empty());
}

TEST_CASE("an oif disappears only when both flags are clear") {
    Fixture f;
    RteEntry& st = f.add_st("225.1.1.1", "10.0.2.2");
    (void)oif_add(f.table, st, 1, a4("10.0.1.5"), 210.0, false);
    (void)oif_add(f.table, st, 1, a4("10.0.1.5"), kInfiniteHoldtime, true);
    REQUIRE(st.oifs.size() == 1);
    CHECK_FALSE(oif_remove(f.table, st, 1, true));  // only the local flag goes
    CHECK(st.oifs.size() == 1);
    CHECK_FALSE(st.oifs[0].local_entry);
    CHECK(st.oifs[0].downstream_entry);
    CHECK(oif_remove(f.table, st, 1, false));
    CHECK(st.oifs.empty());
    REQUIRE(f.cancelled.size() == 1);
    CHECK(f.cancelled[0] == 1);
    CHECK_FALSE(oif_remove(f.table, st, 1, false));  // nothing left to remove
}

TEST_CASE("removing an entry cancels its timers and triggers convergence") {
    Fixture f;
    RteEntry& st = f.add_st("225.1.1.1", "10.0.2.2");
    const RteId id = st.id;
    (void)oif_add(f.table, st, 1, a4("10.0.1.5"), 210.0, false);
    f.convergence.clear();
    CHECK(f.table.remove(a4("225.1.1.1"), a4("10.0.2.2"), true));
    CHECK(f.table.size() == 0);
    CHECK(f.table.by_id(id) == nullptr);
    REQUIRE(f.entry_timers_cancelled.size() == 1);
    CHECK(f.entry_timers_cancelled[0] == id);
    REQUIRE(f.cancelled.size() == 1);
    REQUIRE(f.convergence.size() == 1);
    CHECK(f.convergence[0] == a4("225.1.1.1"));
    CHECK_FALSE(f.table.remove(a4("225.1.1.1"), a4("10.0.2.2"), true));
}

TEST_CASE("entry ids are dense, stable and never reused") {
    Fixture f;
    const RteId a = f.add_st("225.1.1.1", "10.0.2.2").id;
    const RteId b = f.add_sg("225.1.1.1", "10.0.9.9").id;
    CHECK(a == 1);
    CHECK(b == 2);
    CHECK(f.table.index_of(a) == 1);  // the (*,G) entry moved to the tail
    CHECK(f.table.index_of(b) == 0);
    REQUIRE(f.table.remove_id(b));
    CHECK(f.table.index_of(a) == 0);
    const RteId c = f.add_sg("225.1.1.1", "10.0.7.7").id;
    CHECK(c == 3);
}

TEST_CASE("clear() removes every entry with one convergence event each") {
    Fixture f;
    f.add_st("225.1.1.1", "10.0.2.2");
    f.add_sg("225.1.1.1", "10.0.9.9");
    f.add_st("225.2.2.2", "10.0.2.2");
    f.convergence.clear();
    f.table.clear();
    CHECK(f.table.size() == 0);
    CHECK(f.convergence.size() == 3);
}

TEST_CASE("per-source byte counters are created lazily and only where asked for") {
    Fixture f;
    RteEntry& st = f.add_st("225.1.1.1", "10.0.2.2");
    CHECK_FALSE(st.pkt_counts_created);
    CHECK(st.find_count(a4("10.0.9.9")) == nullptr);
    PktCount& c = st.count_for(a4("10.0.9.9"));
    CHECK(st.pkt_counts_created);
    c.byte_count += 1000;
    CHECK(st.find_count(a4("10.0.9.9"))->byte_count == 1000);
    CHECK(st.count_for(a4("10.0.9.9")).byte_count == 1000);  // the same record
    CHECK(st.pkt_counts.size() == 1);
    CHECK(st.remove_count(a4("10.0.9.9")));
    CHECK(st.pkt_counts.empty());
    CHECK(st.pkt_counts_created);  // the list exists even when empty
    CHECK_FALSE(st.remove_count(a4("10.0.9.9")));
}

TEST_CASE("oif lists compare as SETS and are deep-copied (deviations 26.4b, 26.4c)") {
    Fixture f;
    RteEntry& st = f.add_st("225.1.1.1", "10.0.2.2");
    (void)oif_add(f.table, st, 1, a4("10.0.1.5"), 210.0, false);
    (void)oif_add(f.table, st, 2, a4("10.0.2.5"), 210.0, false);
    RteEntry& sg = f.add_sg("225.1.1.1", "10.0.9.9");
    // The same two interfaces in the OTHER order still compare equal as sets.
    (void)oif_add(f.table, sg, 2, a4("10.0.2.5"), 210.0, false);
    (void)oif_add(f.table, sg, 1, a4("10.0.1.5"), 210.0, false);
    CHECK(oif_sets_equal(st, sg));
    (void)oif_add(f.table, sg, 3, a4("10.0.3.5"), 210.0, false);
    CHECK_FALSE(oif_sets_equal(st, sg));

    RteEntry& copy = f.add_sg("225.1.1.1", "10.0.8.8");
    oif_list_copy(st, copy);
    REQUIRE(copy.oifs.size() == 2);
    CHECK(copy.oifs[0].out_intf == 1);
    CHECK_FALSE(copy.oifs[0].timeout.valid());
    // Deep copy: mutating one entry's oif leaves the other alone.
    copy.oifs[0].hold_time = 7.0;
    CHECK(st.oifs[0].hold_time == 210.0);
    CHECK(oif_remove(f.table, copy, 1, false));
    CHECK(st.find_oif(1) != nullptr);
}
