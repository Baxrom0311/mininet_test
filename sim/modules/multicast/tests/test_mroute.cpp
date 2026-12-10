// The multicast route table: entry classification, the three lookups, insertion order and the
// oif add/remove rules (spec 14.2, 14.3, 14.8, 14.9).
#include <chrono>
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
    const std::size_t before = f.scheduled.size();
    oif_list_copy(f.table, st, copy);
    REQUIRE(copy.oifs.size() == 2);
    CHECK(copy.oifs[0].out_intf == 1);
    // Correction 29.14: each copied downstream record gets an expiry event OF ITS OWN, at the
    // deadline it inherited, or the inherited oif would never expire.
    REQUIRE(f.scheduled.size() == before + 2);
    CHECK(f.scheduled[before] == std::make_pair(copy.id, 1));
    CHECK(f.scheduled[before + 1] == std::make_pair(copy.id, 2));
    // Deep copy: mutating one entry's oif leaves the other alone.
    copy.oifs[0].hold_time = 7.0;
    CHECK(st.oifs[0].hold_time == 210.0);
    CHECK(oif_remove(f.table, copy, 1, false));
    CHECK(st.find_oif(1) != nullptr);
}

// Correction 29.14, the other half: a LOCAL record carries an infinite holdtime, so its copy
// gets no event, and a record the copy inherits keeps the deadline it was created with.
TEST_CASE("an inherited oif keeps its own deadline and a local one is never armed") {
    Fixture f;
    RteEntry& st = f.add_st("225.1.1.1", "10.0.9.9");
    f.at(10.0);
    (void)oif_add(f.table, st, 1, a4("10.0.1.5"), 210.0, false);  // downstream
    (void)oif_add(f.table, st, 2, Ipv4Address{}, kInfiniteHoldtime, true);  // a local member
    f.at(12.0);
    RteEntry& sg = f.add_sg("225.1.1.1", "10.0.8.8");
    f.scheduled.clear();
    oif_list_copy(f.table, st, sg);
    REQUIRE(sg.oifs.size() == 2);
    REQUIRE(f.scheduled.size() == 1);
    CHECK(f.scheduled[0] == std::make_pair(sg.id, 1));
    // The deadline is the ORIGINAL one: created at t = 10 with a 210 s holdtime.
    CHECK(sg.oifs[0].expire_time() == SimTime::from_seconds(220.0));
    CHECK_FALSE(sg.oifs[1].expires());
}

// Correction 29.13: a refresh keeps the holdtime and the upstream address of creation.
TEST_CASE("an oif refresh keeps the holdtime and the address the record was created with") {
    Fixture f;
    RteEntry& st = f.add_st("225.1.1.1", "10.0.9.9");
    f.at(10.0);
    // A local member creates the oif with an infinite holdtime.
    CHECK(oif_add(f.table, st, 1, a4("10.0.1.1"), kInfiniteHoldtime, true) == OifAdd::Created);
    REQUIRE(st.find_oif(1) != nullptr);
    CHECK(st.find_oif(1)->out_intf_addr == a4("10.0.1.1"));
    CHECK(f.scheduled.empty());
    // A downstream router's Join then refreshes it with 210 s.
    f.at(40.0);
    CHECK(oif_add(f.table, st, 1, a4("10.0.1.5"), 210.0, false) == OifAdd::Refreshed);
    const OifEntry* o = st.find_oif(1);
    REQUIRE(o != nullptr);
    CHECK(o->local_entry);
    CHECK(o->downstream_entry);
    CHECK(o->hold_time == kInfiniteHoldtime);   // NOT replaced by 210
    CHECK(o->out_intf_addr == a4("10.0.1.1"));  // NOT replaced either
    CHECK(o->last_update_time == SimTime::from_seconds(40.0));
    // The reschedule is gated on the holdtime that was PASSED, and uses the stored one, so this
    // record's deadline is 40 + 65535 s: it does not expire inside any run.
    REQUIRE(f.scheduled.size() == 1);
    CHECK(f.scheduled[0] == std::make_pair(st.id, 1));
    CHECK(o->expire_time() == SimTime::from_seconds(40.0 + kInfiniteHoldtime));
    // A refresh carrying an infinite holdtime does not reschedule at all.
    f.at(50.0);
    f.scheduled.clear();
    CHECK(oif_add(f.table, st, 1, a4("10.0.1.6"), kInfiniteHoldtime, false) == OifAdd::Refreshed);
    CHECK(f.scheduled.empty());
    CHECK(st.find_oif(1)->hold_time == kInfiniteHoldtime);
}

// The table of a busy RP holds thousands of (S,G) entries, and every forwarded datagram and
// every timer callback revalidates its entry by id. With `by_id` a full scan and a non-WC entry
// inserted by shifting the whole vector, both were quadratic: 4000 entries plus 100 lookup
// passes took ~15 s in this build, where the budget below is 2 s and the indexed table needs
// well under a tenth of it.
TEST_CASE("the route table stays usable with thousands of (S,G) entries") {
    Fixture f;
    constexpr std::size_t kEntries = 4000;
    constexpr std::size_t kPasses = 100;
    std::vector<RteId> ids;
    ids.reserve(kEntries);

    const auto t0 = std::chrono::steady_clock::now();
    for (std::size_t i = 0; i < kEntries; ++i) {
        RteEntry e;
        e.src_addr = Ipv4Address{static_cast<std::uint32_t>(0x0a000000u + i)};
        e.grp_addr = a4("225.1.1.1");
        ids.push_back(f.table.add(std::move(e), false).id);
    }
    std::size_t found = 0;
    for (std::size_t pass = 0; pass < kPasses; ++pass) {
        for (const RteId id : ids) found += f.table.by_id(id) != nullptr ? 1u : 0u;
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();

    CHECK(found == kEntries * kPasses);
    CHECK(f.table.size() == kEntries);
    INFO("elapsed " << seconds << " s");
    CHECK(seconds < 2.0);

    // The order the lookups depend on is unchanged: the newest non-WC entry is at the head.
    CHECK(f.table.at(0).id == ids.back());
    CHECK(f.table.at(kEntries - 1).id == ids.front());
    // An id is forgotten exactly when its entry goes, and never confused with another.
    const RteId gone = f.table.at(0).id;
    CHECK(f.table.remove_at(0));
    CHECK(f.table.by_id(gone) == nullptr);
    CHECK(f.table.by_id(ids.front()) == &f.table.at(f.table.size() - 1));
}
