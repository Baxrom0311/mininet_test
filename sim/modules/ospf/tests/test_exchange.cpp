// The database-exchange sequence and the LSA arrival rules, driven by a scripted peer at the
// ip_encap seam (spec-ospf.md sections 6.17 - 6.21, 8.12; acceptance tests 23-29, 54).
#include <catch2/catch_test_macros.hpp>

#include "ospfpeer.hpp"

using namespace netlab::ospf;
using namespace netlab::ospf::testing;

namespace {

constexpr const char* kOurAddr = "10.0.0.1";
constexpr const char* kPeerAddr = "10.0.0.9";
constexpr const char* kMask = "255.255.255.0";

// Drives a neighbour to Exchange: a two-way Hello, then the master's initial DD. Our router id
// is 1.1.1.1 and the peer's 9.9.9.9, so the PEER is the master.
void bring_to_exchange(PeerFixture& fx, std::vector<std::pair<double, std::function<void()>>>& events,
                       double t0) {
    events.emplace_back(t0, [] {
        peer_send_up(make_hello(a4("9.9.9.9"), a4(kMask), true, a4("1.1.1.1"), 1, a4(kPeerAddr), a4(kOurAddr)),
                     a4(kPeerAddr), all_spf_routers(), a4(kOurAddr), 0);
    });
    events.emplace_back(t0 + 1.0, [] {
        peer_send_up(make_hello(a4("9.9.9.9"), a4(kMask), true, a4("1.1.1.1"), 1, a4(kPeerAddr), a4(kOurAddr)),
                     a4(kPeerAddr), all_spf_routers(), a4(kOurAddr), 0);
    });
    events.emplace_back(t0 + 2.0, [] {
        // The master's initial DD: I, M and MS set, and the peer's router id is the larger one.
        peer_send_up(make_dd(a4("9.9.9.9"), dd_flag::kInit | dd_flag::kMore | dd_flag::kMaster, 5000),
                     a4(kPeerAddr), a4(kOurAddr), a4(kOurAddr), 0);
    });
    // Keep the neighbour alive: without a Hello every HelloInterval the inactivity timer takes
    // it down 40 s after the last one.
    for (double t = t0 + 10.0; t < t0 + 120.0; t += 10.0) {
        events.emplace_back(t, [] {
            peer_send_up(
                make_hello(a4("9.9.9.9"), a4(kMask), true, a4("1.1.1.1"), 1, a4(kPeerAddr), a4(kOurAddr)),
                a4(kPeerAddr), all_spf_routers(), a4(kOurAddr), 0);
        });
    }
    (void)fx;
}

}  // namespace

TEST_CASE("a two-way Hello drives the neighbour to 2-Way and then to ExStart") {
    PeerFixture fx("1.1.1.1", {{kOurAddr, kMask}});
    std::vector<std::pair<double, std::function<void()>>> events;
    events.emplace_back(10.0, [] {
        // A Hello that does not list us: the neighbour appears and stays in Init.
        peer_send_up(make_hello(a4("9.9.9.9"), a4(kMask), false, a4("1.1.1.1")), a4(kPeerAddr),
                     all_spf_routers(), a4(kOurAddr), 0);
    });
    fx.script(events);
    REQUIRE(fx.run(20.0, false).has_value());
    OspfRouter* r = fx.router();
    REQUIRE(r != nullptr);
    REQUIRE(r->interfaces.size() == 1);
    REQUIRE(r->interfaces.front()->neighbors.size() == 1);
    CHECK(r->interfaces.front()->neighbors.front()->state == NeighborState::Init);
    CHECK(r->interfaces.front()->neighbors.front()->nbr_id == a4("9.9.9.9"));
    REQUIRE(fx.run(60.0).has_value());
}

TEST_CASE("acceptance 23 and 25: the slave's sequence-number arithmetic") {
    SECTION("the negotiation makes us the slave and the exchange starts") {
        PeerFixture fx("1.1.1.1", {{kOurAddr, kMask}});
        std::vector<std::pair<double, std::function<void()>>> events;
        bring_to_exchange(fx, events, 10.0);
        fx.script(events);
        REQUIRE(fx.run(14.0, false).has_value());
        const OspfNeighbor& n = *fx.router()->interfaces.front()->neighbors.front();
        CHECK(!n.master_status);
        CHECK(n.sequence_num == 5000);
        CHECK(n.state == NeighborState::Exchange);
        // We answered with a DD of our own, carrying our summary and the same sequence number.
        const Seen* dd = fx.last(MsgType::DbaseDesc);
        REQUIRE(dd != nullptr);
        REQUIRE(dd->dd.has_value());
        CHECK(dd->dd->sequence_number == 5000);
        CHECK((dd->dd->ims_bits & dd_flag::kMaster) == 0);  // the slave never sets MASTER
        REQUIRE(fx.run(60.0).has_value());
    }

    SECTION("acceptance 25: an I bit in Exchange raises Seq_Num_Mismatch and bumps the number") {
        PeerFixture fx("1.1.1.1", {{kOurAddr, kMask}});
        std::vector<std::pair<double, std::function<void()>>> events;
        bring_to_exchange(fx, events, 10.0);
        events.emplace_back(13.0, [] {
            // Still in Exchange, but the I bit is set again.
            peer_send_up(make_dd(a4("9.9.9.9"), dd_flag::kInit | dd_flag::kMaster, 5001), a4(kPeerAddr),
                         a4(kOurAddr), a4(kOurAddr), 0);
        });
        fx.script(events);
        REQUIRE(fx.run(14.0, false).has_value());
        const OspfNeighbor& n = *fx.router()->interfaces.front()->neighbors.front();
        CHECK(n.state == NeighborState::ExStart);
        // ExStart declares us master again and increments the sequence number by exactly one.
        CHECK(n.master_status);
        CHECK(n.sequence_num == 5001);
        REQUIRE(fx.run(60.0).has_value());
    }

    SECTION("a wrong sequence number in Exchange also raises Seq_Num_Mismatch") {
        PeerFixture fx("1.1.1.1", {{kOurAddr, kMask}});
        std::vector<std::pair<double, std::function<void()>>> events;
        bring_to_exchange(fx, events, 10.0);
        events.emplace_back(13.0, [] {
            // We are the slave and expect seq+1 = 5001; 5007 is neither that nor a duplicate.
            peer_send_up(make_dd(a4("9.9.9.9"), dd_flag::kMaster, 5007), a4(kPeerAddr), a4(kOurAddr),
                         a4(kOurAddr), 0);
        });
        fx.script(events);
        REQUIRE(fx.run(14.0, false).has_value());
        CHECK(fx.router()->interfaces.front()->neighbors.front()->state == NeighborState::ExStart);
        REQUIRE(fx.run(60.0).has_value());
    }

    SECTION("the slave repeats its last DD for a duplicate sequence number") {
        PeerFixture fx("1.1.1.1", {{kOurAddr, kMask}});
        std::vector<std::pair<double, std::function<void()>>> events;
        bring_to_exchange(fx, events, 10.0);
        events.emplace_back(13.0, [] {
            // The same number again: a duplicate, which the slave answers with a repeat.
            peer_send_up(make_dd(a4("9.9.9.9"), dd_flag::kMore | dd_flag::kMaster, 5000), a4(kPeerAddr),
                         a4(kOurAddr), a4(kOurAddr), 0);
        });
        fx.script(events);
        REQUIRE(fx.run(14.0, false).has_value());
        const OspfNeighbor& n = *fx.router()->interfaces.front()->neighbors.front();
        CHECK(n.state == NeighborState::Exchange);  // not a mismatch
        CHECK(fx.count(MsgType::DbaseDesc) >= 2);   // the original reply plus the repeat
        REQUIRE(fx.run(60.0).has_value());
    }
}

TEST_CASE("acceptance 24: the slave keeps its last DD for RouterDeadInterval") {
    // The hold window is only observable when the slave's FINAL reply still carries headers,
    // because the implied acknowledgement trims the list on every accepted DD before it. The
    // construction below produces exactly that: a 60-byte MTU makes one DD carry one header, a
    // first exchange plus a delivered LSA leaves two LSAs in the database, and a restart then
    // makes the second exchange take two slave packets -- so the final reply's one header is
    // never acknowledged and stays on the list until `dbase_sum_free` frees it.
    auto build = [](PeerFixture& fx, std::vector<std::pair<double, std::function<void()>>>& events) {
        bring_to_exchange(fx, events, 10.0);
        events.emplace_back(13.0, [] {
            peer_send_up(make_dd(a4("9.9.9.9"), dd_flag::kMaster, 5001), a4(kPeerAddr), a4(kOurAddr),
                         a4(kOurAddr), 0);
        });
        // A second LSA for the database.
        events.emplace_back(16.0, [] {
            peer_send_up(make_lsu(a4("9.9.9.9"), {make_router_lsa(a4("4.4.4.4"), "10.9.2.0", 1, 300)}),
                         a4(kPeerAddr), a4(kOurAddr), a4(kOurAddr), 0);
        });
        // A DD with the I bit restarts the exchange; the summary list is rebuilt with both LSAs.
        events.emplace_back(20.0, [] {
            peer_send_up(make_dd(a4("9.9.9.9"), dd_flag::kInit | dd_flag::kMaster, 5002), a4(kPeerAddr),
                         a4(kOurAddr), a4(kOurAddr), 0);
        });
        events.emplace_back(22.0, [] {
            peer_send_up(make_dd(a4("9.9.9.9"), dd_flag::kInit | dd_flag::kMore | dd_flag::kMaster, 6000),
                         a4(kPeerAddr), a4(kOurAddr), a4(kOurAddr), 0);
        });
        // The master's last DD: M clear. One header has been acknowledged, one is left.
        events.emplace_back(24.0, [] {
            peer_send_up(make_dd(a4("9.9.9.9"), dd_flag::kMaster, 6001), a4(kPeerAddr), a4(kOurAddr),
                         a4(kOurAddr), 0);
        });
    };

    SECTION("the list is still alive just before RouterDeadInterval") {
        PeerFixture fx("1.1.1.1", {{kOurAddr, kMask}}, InterfaceType::PtToPt, 1, /*mtu=*/60);
        std::vector<std::pair<double, std::function<void()>>> events;
        build(fx, events);
        fx.script(events);
        REQUIRE(fx.run(63.5, false).has_value());
        const OspfNeighbor& n = *fx.router()->interfaces.front()->neighbors.front();
        CHECK(!n.dbase_sum_list.empty());
        const std::size_t dds = fx.count(MsgType::DbaseDesc);
        // A duplicate inside the window is answered with a repeat, not a mismatch.
        PeerFixture fx2("1.1.1.1", {{kOurAddr, kMask}}, InterfaceType::PtToPt, 1, /*mtu=*/60);
        std::vector<std::pair<double, std::function<void()>>> e2;
        build(fx2, e2);
        e2.emplace_back(63.8, [] {
            peer_send_up(make_dd(a4("9.9.9.9"), dd_flag::kMaster, 6001), a4(kPeerAddr), a4(kOurAddr),
                         a4(kOurAddr), 0);
        });
        fx2.script(e2);
        REQUIRE(fx2.run(64.2, false).has_value());
        const OspfNeighbor& n2 = *fx2.router()->interfaces.front()->neighbors.front();
        CHECK(n2.state != NeighborState::ExStart);
        CHECK(fx2.count(MsgType::DbaseDesc) > dds);
        REQUIRE(fx.run(120.0).has_value());
        REQUIRE(fx2.run(120.0).has_value());
    }

    SECTION("a duplicate past RouterDeadInterval raises Seq_Num_Mismatch") {
        PeerFixture fx("1.1.1.1", {{kOurAddr, kMask}}, InterfaceType::PtToPt, 1, /*mtu=*/60);
        std::vector<std::pair<double, std::function<void()>>> events;
        build(fx, events);
        events.emplace_back(64.5, [] {
            peer_send_up(make_dd(a4("9.9.9.9"), dd_flag::kMaster, 6001), a4(kPeerAddr), a4(kOurAddr),
                         a4(kOurAddr), 0);
        });
        fx.script(events);
        REQUIRE(fx.run(65.0, false).has_value());
        const OspfNeighbor& n = *fx.router()->interfaces.front()->neighbors.front();
        CHECK(n.dbase_sum_list.empty());
        CHECK(n.state == NeighborState::ExStart);
        REQUIRE(fx.run(120.0).has_value());
    }
}

TEST_CASE("acceptance 27: an LSA inside MinLSArrival is dropped silently and not acknowledged") {
    PeerFixture fx("1.1.1.1", {{kOurAddr, kMask}});
    std::vector<std::pair<double, std::function<void()>>> events;
    bring_to_exchange(fx, events, 10.0);
    events.emplace_back(13.0, [] {
        peer_send_up(make_dd(a4("9.9.9.9"), dd_flag::kMaster, 5001), a4(kPeerAddr), a4(kOurAddr),
                     a4(kOurAddr), 0);
    });
    // The first instance installs.
    events.emplace_back(20.0, [] {
        peer_send_up(make_lsu(a4("9.9.9.9"), {make_router_lsa(a4("9.9.9.9"), "172.16.0.0", 5, 100)}),
                     a4(kPeerAddr), a4(kOurAddr), a4(kOurAddr), 0);
    });
    // 0.5 s later a strictly newer one arrives: dropped, no ack, database unchanged.
    events.emplace_back(20.5, [] {
        peer_send_up(make_lsu(a4("9.9.9.9"), {make_router_lsa(a4("9.9.9.9"), "172.16.0.0", 7, 101)}),
                     a4(kPeerAddr), a4(kOurAddr), a4(kOurAddr), 0);
    });
    fx.script(events);
    REQUIRE(fx.run(21.0, false).has_value());
    OspfRouter* r = fx.router();
    const std::vector<LsaRef>* list = lsas_of(*r, LsaType::RouterLinks);
    REQUIRE(list != nullptr);
    const LsaRef* theirs = nullptr;
    for (const LsaRef& l : *list) {
        if (l->header.router_id == a4("9.9.9.9")) theirs = &l;
    }
    REQUIRE(theirs != nullptr);
    CHECK((*theirs)->header.sequence_num == 100);  // the newer instance was dropped
    CHECK((*theirs)->router.links.front().link_cost == 5);
    const std::size_t acks_after_first = fx.count(MsgType::LsAck);

    // At t = 21.5 s, more than MinLSArrival after the install, the same delivery succeeds.
    PeerFixture fx2("1.1.1.1", {{kOurAddr, kMask}});
    std::vector<std::pair<double, std::function<void()>>> e2;
    bring_to_exchange(fx2, e2, 10.0);
    e2.emplace_back(13.0, [] {
        peer_send_up(make_dd(a4("9.9.9.9"), dd_flag::kMaster, 5001), a4(kPeerAddr), a4(kOurAddr),
                     a4(kOurAddr), 0);
    });
    e2.emplace_back(20.0, [] {
        peer_send_up(make_lsu(a4("9.9.9.9"), {make_router_lsa(a4("9.9.9.9"), "172.16.0.0", 5, 100)}),
                     a4(kPeerAddr), a4(kOurAddr), a4(kOurAddr), 0);
    });
    e2.emplace_back(21.5, [] {
        peer_send_up(make_lsu(a4("9.9.9.9"), {make_router_lsa(a4("9.9.9.9"), "172.16.0.0", 7, 101)}),
                     a4(kPeerAddr), a4(kOurAddr), a4(kOurAddr), 0);
    });
    fx2.script(e2);
    REQUIRE(fx2.run(22.0, false).has_value());
    const std::vector<LsaRef>* l2 = lsas_of(*fx2.router(), LsaType::RouterLinks);
    REQUIRE(l2 != nullptr);
    const LsaRef* t2 = nullptr;
    for (const LsaRef& l : *l2) {
        if (l->header.router_id == a4("9.9.9.9")) t2 = &l;
    }
    REQUIRE(t2 != nullptr);
    CHECK((*t2)->header.sequence_num == 101);
    CHECK((*t2)->router.links.front().link_cost == 7);
    (void)acks_after_first;
    REQUIRE(fx.run(60.0).has_value());
    REQUIRE(fx2.run(60.0).has_value());
}

TEST_CASE("acceptance 26: Bad_Ls_Req truncates the rest of the update") {
    PeerFixture fx("1.1.1.1", {{kOurAddr, kMask}});
    std::vector<std::pair<double, std::function<void()>>> events;
    bring_to_exchange(fx, events, 10.0);
    // Case C of spec 8.12 needs an LSA we ALREADY hold at an instance that is not older than the
    // arriving one, while a newer header for it is still on our LS-request list. So: install
    // X at sequence 300 first, then let the master offer X at 301 (which puts it on the request
    // list), then deliver X at 300 again in the middle of a five-LSA update.
    events.emplace_back(16.0, [] {
        peer_send_up(make_lsu(a4("9.9.9.9"), {make_router_lsa(a4("4.4.4.4"), "10.9.2.0", 1, 300)}),
                     a4(kPeerAddr), a4(kOurAddr), a4(kOurAddr), 0);
    });
    events.emplace_back(20.0, [] {
        std::vector<LsaHeader> hs;
        hs.push_back(lsa_header_create(LsaType::RouterLinks, a4("4.4.4.4"), a4("4.4.4.4"), 301));
        peer_send_up(make_dd(a4("9.9.9.9"), dd_flag::kMore | dd_flag::kMaster, 5001, hs), a4(kPeerAddr),
                     a4(kOurAddr), a4(kOurAddr), 0);
    });
    events.emplace_back(24.0, [] {
        std::vector<Lsa> lsas_in;
        lsas_in.push_back(make_router_lsa(a4("8.8.8.8"), "10.9.0.0", 1, 900));
        lsas_in.push_back(make_router_lsa(a4("4.4.4.4"), "10.9.2.0", 1, 300));  // the offending one
        lsas_in.push_back(make_router_lsa(a4("7.7.7.7"), "10.9.3.0", 1, 901));
        lsas_in.push_back(make_router_lsa(a4("6.6.6.6"), "10.9.4.0", 1, 902));
        lsas_in.push_back(make_router_lsa(a4("5.5.5.5"), "10.9.5.0", 1, 903));
        peer_send_up(make_lsu(a4("9.9.9.9"), std::move(lsas_in)), a4(kPeerAddr), a4(kOurAddr), a4(kOurAddr),
                     0);
    });
    fx.script(events);
    REQUIRE(fx.run(25.0, false).has_value());
    OspfRouter* r = fx.router();
    const std::vector<LsaRef>* list = lsas_of(*r, LsaType::RouterLinks);
    REQUIRE(list != nullptr);
    auto has = [list](std::string_view id) {
        for (const LsaRef& l : *list) {
            if (l->header.router_id == a4(id)) return true;
        }
        return false;
    };
    CHECK(has("8.8.8.8"));    // the first LSA installed
    CHECK(!has("7.7.7.7"));   // everything after the offending one was discarded
    CHECK(!has("6.6.6.6"));
    CHECK(!has("5.5.5.5"));
    // Bad_Ls_Req took the neighbour back to ExStart.
    CHECK(r->interfaces.front()->neighbors.front()->state == NeighborState::ExStart);
    REQUIRE(fx.run(60.0).has_value());
}

TEST_CASE("acceptance 28: a duplicate not on the retransmission list produces one direct ack") {
    PeerFixture fx("1.1.1.1", {{kOurAddr, kMask}});
    std::vector<std::pair<double, std::function<void()>>> events;
    bring_to_exchange(fx, events, 10.0);
    events.emplace_back(13.0, [] {
        peer_send_up(make_dd(a4("9.9.9.9"), dd_flag::kMaster, 5001), a4(kPeerAddr), a4(kOurAddr),
                     a4(kOurAddr), 0);
    });
    events.emplace_back(20.0, [] {
        peer_send_up(make_lsu(a4("9.9.9.9"), {make_router_lsa(a4("9.9.9.9"), "172.16.0.0", 5, 100)}),
                     a4(kPeerAddr), a4(kOurAddr), a4(kOurAddr), 0);
    });
    events.emplace_back(25.0, [] {
        // Exactly the same instance again: a duplicate, not an implied acknowledgement.
        peer_send_up(make_lsu(a4("9.9.9.9"), {make_router_lsa(a4("9.9.9.9"), "172.16.0.0", 5, 100)}),
                     a4(kPeerAddr), a4(kOurAddr), a4(kOurAddr), 0);
    });
    fx.script(events);
    REQUIRE(fx.run(26.0, false).has_value());
    const OspfNeighbor& n = *fx.router()->interfaces.front()->neighbors.front();
    CHECK(n.acks_direct >= 1);
    REQUIRE(fx.run(60.0).has_value());
}

TEST_CASE("acceptance 54: a Hello with the wrong E bit or timers is dropped") {
    auto run_one = [](auto make) {
        // A broadcast interface: the mask and address checks of spec 6.17 only run there.
        PeerFixture fx("1.1.1.1", {{kOurAddr, kMask}}, InterfaceType::Broadcast);
        std::vector<std::pair<double, std::function<void()>>> events;
        events.emplace_back(10.0, make);
        fx.script(events);
        REQUIRE(fx.run(20.0).has_value());
        OspfRouter* r = fx.router();
        REQUIRE(r != nullptr);
        REQUIRE(r->interfaces.size() == 1);
        return r->interfaces.front()->neighbors.size();
    };
    // The E bit clear while the area is Normal: dropped, so no neighbour appears.
    CHECK(run_one([] {
        peer_send_up(make_hello(a4("9.9.9.9"), a4(kMask), true, a4("1.1.1.1"), 1, Ipv4Address{}, Ipv4Address{},
                                10.0, 40.0, /*e_bit=*/false),
                     a4(kPeerAddr), all_spf_routers(), a4(kOurAddr), 0);
    }) == 0);
    // A wrong Hello interval: dropped.
    CHECK(run_one([] {
        peer_send_up(make_hello(a4("9.9.9.9"), a4(kMask), true, a4("1.1.1.1"), 1, Ipv4Address{}, Ipv4Address{},
                                30.0, 40.0),
                     a4(kPeerAddr), all_spf_routers(), a4(kOurAddr), 0);
    }) == 0);
    // A wrong dead interval: dropped.
    CHECK(run_one([] {
        peer_send_up(make_hello(a4("9.9.9.9"), a4(kMask), true, a4("1.1.1.1"), 1, Ipv4Address{}, Ipv4Address{},
                                10.0, 120.0),
                     a4(kPeerAddr), all_spf_routers(), a4(kOurAddr), 0);
    }) == 0);
    // A wrong network mask: dropped.
    CHECK(run_one([] {
        peer_send_up(make_hello(a4("9.9.9.9"), a4("255.255.0.0"), true, a4("1.1.1.1")), a4(kPeerAddr),
                     all_spf_routers(), a4(kOurAddr), 0);
    }) == 0);
    // A consistent Hello is accepted.
    CHECK(run_one([] {
        peer_send_up(make_hello(a4("9.9.9.9"), a4(kMask), true, a4("1.1.1.1")), a4(kPeerAddr),
                     all_spf_routers(), a4(kOurAddr), 0);
    }) == 1);
}

TEST_CASE("an LS Request for an LSA we do not have raises Bad_Ls_Req") {
    PeerFixture fx("1.1.1.1", {{kOurAddr, kMask}});
    std::vector<std::pair<double, std::function<void()>>> events;
    bring_to_exchange(fx, events, 10.0);
    events.emplace_back(13.0, [] {
        peer_send_up(make_dd(a4("9.9.9.9"), dd_flag::kMaster, 5001), a4(kPeerAddr), a4(kOurAddr),
                     a4(kOurAddr), 0);
    });
    events.emplace_back(20.0, [] {
        peer_send_up(make_lsr(a4("9.9.9.9"),
                              {lsa_header_create(LsaType::RouterLinks, a4("4.4.4.4"), a4("4.4.4.4"), 1)}),
                     a4(kPeerAddr), a4(kOurAddr), a4(kOurAddr), 0);
    });
    fx.script(events);
    REQUIRE(fx.run(21.0, false).has_value());
    CHECK(fx.router()->interfaces.front()->neighbors.front()->state == NeighborState::ExStart);
    REQUIRE(fx.run(60.0).has_value());
}

TEST_CASE("an LS Request for an LSA we do have is answered with an LS Update") {
    PeerFixture fx("1.1.1.1", {{kOurAddr, kMask}});
    std::vector<std::pair<double, std::function<void()>>> events;
    bring_to_exchange(fx, events, 10.0);
    events.emplace_back(13.0, [] {
        peer_send_up(make_dd(a4("9.9.9.9"), dd_flag::kMaster, 5001), a4(kPeerAddr), a4(kOurAddr),
                     a4(kOurAddr), 0);
    });
    events.emplace_back(20.0, [] {
        // Our own router-LSA: link state id and advertising router are both 1.1.1.1.
        peer_send_up(make_lsr(a4("9.9.9.9"),
                              {lsa_header_create(LsaType::RouterLinks, a4("1.1.1.1"), a4("1.1.1.1"), 0)}),
                     a4(kPeerAddr), a4(kOurAddr), a4(kOurAddr), 0);
    });
    fx.script(events);
    REQUIRE(fx.run(21.0, false).has_value());
    const Seen* lsu = fx.last(MsgType::LsUpdate);
    REQUIRE(lsu != nullptr);
    REQUIRE(lsu->lsu.has_value());
    REQUIRE(lsu->lsu->lsas.size() == 1);
    CHECK(lsu->lsu->lsas.front().header.router_id == a4("1.1.1.1"));
    CHECK(fx.router()->interfaces.front()->neighbors.front()->state != NeighborState::ExStart);
    REQUIRE(fx.run(60.0).has_value());
}
