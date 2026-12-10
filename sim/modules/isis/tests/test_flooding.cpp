// Flooding, the SRM/SSN flags, the CSNP/PSNP synchronisation, LSP generation and the absence of
// ageing (spec-isis.md sections 11, 12 and 13; acceptance tests T-12b, T-15 to T-20).
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "isisnet.hpp"

using namespace netlab::isis;
using namespace netlab::isis::testing;

namespace {

const Id kAreaId = *Id::from_hex("490001");

void two_routers(IsisNet& t, Level circuit = Level::L1) {
    t.add("A", router("1111.1111.1111", {p2p("10.0.0.1", "255.255.255.252", circuit)}));
    t.add("B", router("2222.2222.2222", {p2p("10.0.0.2", "255.255.255.252", circuit)}));
    t.connect("A", 0, "B", 0);
}

void three_on_a_lan(IsisNet& t) {
    t.add("A", router("1111.1111.1111", {bcast("10.0.0.1")}));
    t.add("B", router("2222.2222.2222", {bcast("10.0.0.2")}));
    t.add("C", router("3333.3333.3333", {bcast("10.0.0.3")}));
    t.lan({{"A", 0}, {"B", 0}, {"C", 0}});
}

// A router whose point-to-point peer does not run IS-IS at all, so nothing ever answers: the
// adjacency is raised by injected PDUs and no PSNP or CSNP ever comes back.
void lone_router(IsisNet& t) {
    IfaceSpec quiet = p2p("10.0.0.2", "255.255.255.252", Level::L1);
    quiet.isis = false;
    t.add("A", router("1111.1111.1111", {p2p("10.0.0.1", "255.255.255.252", Level::L1)}));
    t.add("X", router("9999.9999.9999", {quiet}));
    t.connect("A", 0, "X", 0);
    // The ISH creates the neighbour and the IIH raises it, both at the start time.
    t.inject("A", 0, 10.0, make_ish(sysid("222222222222")));
    t.inject("A", 0, 10.0,
             make_p2p_iih(sysid("222222222222"), Level::L1, {kAreaId}, a4("10.0.0.2")));
}

}  // namespace

TEST_CASE("T-12b: an LSP from a system with no adjacency is installed anyway") {
    IsisNet t;
    three_on_a_lan(t);
    // A syntactically valid level-1 LSP from a system nobody has exchanged a hello with.
    SystemNeighbor nbr;
    nbr.nbr_id = Id::nbr_id(sysid("111111111111"));
    nbr.metric = 10;
    // The medium carries it to all three, as a real LAN would.
    for (const char* name : {"A", "B", "C"}) {
        t.inject(name, 0, 30.0,
                 make_lsp(sysid("444444444444"), Level::L1, 7, {kAreaId}, {nbr},
                          {IpReach{p4("10.44.0.0/24"), 10, 0, false}}));
    }
    REQUIRE(t.run(sec(29.0)));
    const std::size_t before = t.lsp_count("A", Level::L1);
    const std::uint64_t spf_before = t.counters("A").spf_runs;
    REQUIRE(t.run(sec(30.0)));
    // Installed, because PDU processing is gated on the interface state only (spec 5.7).
    CHECK(t.lsp_count("A", Level::L1) == before + 1);
    REQUIRE(t.lsp("A", Level::L1, Id::lsp_id(sysid("444444444444"), 0, 0)) != nullptr);
    CHECK(t.lsp("A", Level::L1, Id::lsp_id(sysid("444444444444"), 0, 0))->sequence_num == 7);
    // And an SPF runs 0.5 s later.
    REQUIRE(t.run(sec(30.6)));
    CHECK(t.counters("A").spf_runs > spf_before);
    CHECK(t.lsp("B", Level::L1, Id::lsp_id(sysid("444444444444"), 0, 0)) != nullptr);
    CHECK(t.lsp("C", Level::L1, Id::lsp_id(sysid("444444444444"), 0, 0)) != nullptr);
    // A has nowhere to flood it: its only interface is the one it arrived on, whose SRM flag
    // the receive path clears (spec 12.3), so it sends no LSP in that event.
    CHECK(t.count_sent("A", PduType::L1Lsp, 30.0, 30.001) == 0);
    CHECK(t.system("A")->log.count(LogKind::DiscardPacket) == 0);
    CHECK(t.errors().empty());
}

TEST_CASE("T-12b: an interface in Down discards the LSP and logs one packet discard") {
    IsisNet t;
    three_on_a_lan(t);
    t.fail_link("A", 0, sec(29.0));
    t.inject("A", 0, 30.0,
             make_lsp(sysid("444444444444"), Level::L1, 7, {kAreaId}, {},
                      {IpReach{p4("10.44.0.0/24"), 10, 0, false}}));
    REQUIRE(t.run(sec(29.5)));
    CHECK(t.fsm("A", 0, Level::L1)->state == IntfState::Down);
    const std::size_t before = t.lsp_count("A", Level::L1);
    REQUIRE(t.run(sec(31.0)));
    CHECK(t.lsp_count("A", Level::L1) == before);
    CHECK(t.lsp("A", Level::L1, Id::lsp_id(sysid("444444444444"), 0, 0)) == nullptr);
    CHECK(t.system("A")->log.count(LogKind::DiscardPacket) == 1);
    CHECK(t.errors().empty());
}

TEST_CASE("T-15: every router on a LAN sends a CSNP every 10 s, not only the DIS") {
    IsisNet t;
    three_on_a_lan(t);
    REQUIRE(t.run(sec(60.0)));
    // The CSNP timer starts on the first adjacency reaching Up, which is 20.000 on this LAN,
    // and fires at 20, 30, 40 and 50. T-15 predicts four CSNPs per router in [20, 60); the
    // first tick sends none, because at 20.000 the database is still empty -- no router has
    // generated an LSP yet, the first generation being driven by the DIS election at 25.000 --
    // and `isis_ls_snp_pdu_send` sends no PDU at all for an empty entry list (spec 12.5). So it
    // is three per router and nine in all; sim/docs/spec-isis.md records the correction.
    std::size_t total = 0;
    for (const char* name : {"A", "B", "C"}) {
        const std::size_t n = t.count_sent(name, PduType::L1Csnp, 20.0, 60.0);
        CHECK(n == 3);
        CHECK(t.count_sent(name, PduType::L1Csnp, 20.0, 21.0) == 0);
        CHECK(t.count_sent(name, PduType::L1Csnp, 30.0, 31.0) == 1);
        total += n;
    }
    CHECK(total == 9);
    // A DIS-only implementation would have produced four in all.
    CHECK(t.fsm("A", 0, Level::L1)->state == IntfState::DisOther);
    CHECK(t.errors().empty());
}

TEST_CASE("T-16: the PSNP tick drives the retransmission clock") {
    IsisNet t;
    lone_router(t);
    REQUIRE(t.run(sec(10.0)));
    IntfFsm* fsm = t.fsm("A", 0, Level::L1);
    REQUIRE(fsm != nullptr);
    CHECK(fsm->num_up_neighbors == 1);
    CHECK(fsm->retrans_count == 1);  // the tick fired once, at 10.000
    // A's own LSP is generated at 10.100 with SRM set on the point-to-point interface, and
    // nothing ever acknowledges it.
    REQUIRE(t.run(sec(10.2)));
    const Pdu* own = t.lsp("A", Level::L1, Id::lsp_id(sysid("111111111111"), 0, 0));
    REQUIRE(own != nullptr);
    CHECK(own->flag(LspFlag::Srm, 0));
    CHECK(t.counters("A").lsp_retransmitted == 0);
    // The ticks at 11, 12, 13 and 14 bring the count to 5, which is the configured Retransmit
    // Interval, so the first retransmission happens at exactly 14.000.
    REQUIRE(t.run(sec(13.9)));
    CHECK(t.counters("A").lsp_retransmitted == 0);
    REQUIRE(t.run(sec(14.0)));
    CHECK(t.counters("A").lsp_retransmitted == 1);
    REQUIRE(t.run(sec(18.9)));
    CHECK(t.counters("A").lsp_retransmitted == 1);
    REQUIRE(t.run(sec(19.0)));
    CHECK(t.counters("A").lsp_retransmitted == 2);
    REQUIRE(t.run(sec(24.0)));
    CHECK(t.counters("A").lsp_retransmitted == 3);
    CHECK(t.errors().empty());
}

TEST_CASE("T-16: a PSNP that acknowledges the LSP stops the retransmissions") {
    IsisNet t;
    lone_router(t);
    // The peer acknowledges A's LSP at 11.000 with a PSNP carrying the same sequence number.
    t.inject("A", 0, 11.0,
             make_psnp(sysid("222222222222"), Level::L1,
                       {LspEntry{Id::lsp_id(sysid("111111111111"), 0, 0), 0, 1}}));
    REQUIRE(t.run(sec(11.0)));
    const Pdu* own = t.lsp("A", Level::L1, Id::lsp_id(sysid("111111111111"), 0, 0));
    REQUIRE(own != nullptr);
    CHECK(!own->flag(LspFlag::Srm, 0));  // the merge cleared it (spec 12.4)
    REQUIRE(t.run(sec(40.0)));
    CHECK(t.counters("A").lsp_retransmitted == 0);
    CHECK(t.errors().empty());
}

TEST_CASE("T-16: on a broadcast circuit the flood itself clears SRM, so nothing is retransmitted") {
    IsisNet t;
    three_on_a_lan(t);
    REQUIRE(t.run(sec(40.0)));
    const Pdu* own = t.lsp("A", Level::L1, Id::lsp_id(sysid("111111111111"), 0, 0));
    REQUIRE(own != nullptr);
    CHECK(!own->flag(LspFlag::Srm, 0));
    CHECK(t.counters("A").lsp_retransmitted == 0);
    CHECK(t.errors().empty());
}

TEST_CASE("T-17: the PDU sizes on the wire are the modelled ones") {
    IsisNet net;
    net.add("A", router("1111.1111.1111", {p2p("10.0.0.1", "255.255.255.252", Level::L1)}));
    net.add("B", router("2222.2222.2222", {p2p("10.0.0.2", "255.255.255.252", Level::L1)}));
    net.connect("A", 0, "B", 0);
    REQUIRE(net.run(sec(11.0)));
    const std::vector<PduTraceEntry>& trace = net.trace("A");
    REQUIRE(!trace.empty());
    bool saw_ish = false;
    bool saw_iih = false;
    bool saw_lsp = false;
    for (const PduTraceEntry& e : trace) {
        if (!e.sent) continue;
        if (e.type == PduType::P2PIsh) {
            CHECK(e.bits == 64);  // 8 bytes: the format's header and nothing else
            saw_ish = true;
        }
        if (e.type == PduType::P2PIih) {
            // header 20 + MT 4 + Area 6 + IP Interface Addresses 6 = 36 bytes
            CHECK(e.bits == 288);
            saw_iih = true;
        }
        if (e.type == PduType::L1Lsp) {
            // header 27 + MT 4 + Area 6 + IS-Neighbours 67 (the TE sub-TLV!) +
            // IP-Internal-Reachability 11 + IP-Interface-Addresses 6 + TE-Router-ID 6 = 127
            CHECK(e.bits == 127 * 8);
            saw_lsp = true;
        }
    }
    CHECK(saw_ish);
    CHECK(saw_iih);
    CHECK(saw_lsp);
    CHECK(net.errors().empty());
}

TEST_CASE("T-18: our sequence numbers start at 1, OPNET's at 0") {
    IsisNet t;
    two_routers(t);
    REQUIRE(t.run(sec(10.2)));
    const Pdu* own = t.lsp("A", Level::L1, Id::lsp_id(sysid("111111111111"), 0, 0));
    REQUIRE(own != nullptr);
    CHECK(own->sequence_num == 1);
    CHECK(t.system("A")->control(Level::L1).next_lsp_seq_num == 2);
    // A topology change regenerates the LSP with the next number.
    t.fail_link("A", 0, sec(30.0));
    REQUIRE(t.run(sec(31.0)));
    CHECK(t.lsp("A", Level::L1, Id::lsp_id(sysid("111111111111"), 0, 0))->sequence_num == 2);
    CHECK(t.errors().empty());
}

TEST_CASE("the sequence-number recovery of case A jumps the counter and re-floods") {
    IsisNet t;
    two_routers(t);
    // A copy of A's own LSP comes back with a much higher sequence number (spec 12.3 case A).
    t.inject("A", 0, 20.0,
             make_lsp(sysid("111111111111"), Level::L1, 42, {kAreaId}, {}, {}));
    REQUIRE(t.run(sec(19.0)));
    CHECK(t.lsp("A", Level::L1, Id::lsp_id(sysid("111111111111"), 0, 0))->sequence_num == 1);
    const std::uint64_t sent_before = t.counters("A").lsp_sent;
    REQUIRE(t.run(sec(20.0)));
    const Pdu* own = t.lsp("A", Level::L1, Id::lsp_id(sysid("111111111111"), 0, 0));
    REQUIRE(own != nullptr);
    // The stored copy is renumbered to seq + 1 and re-flooded; its content is NOT regenerated.
    CHECK(own->sequence_num == 43);
    CHECK(t.system("A")->control(Level::L1).next_lsp_seq_num == 43);
    CHECK(t.counters("A").lsp_sent > sent_before);
    CHECK(own->tlvs.size() > 2);  // still our own content
    CHECK(t.errors().empty());
}

TEST_CASE("a CSNP that does not mention one of our LSPs sets SRM so we push it") {
    IsisNet t;
    two_routers(t);
    // A CSNP from the peer that lists only its own LSP: A's own LSP gets SRM set (spec 12.4).
    // It is injected at 25.5, between the circuit's own CSNP ticks (10, 20, 30, ...), because
    // the peer's real CSNP lists both LSPs and would clear the flag again in the same event.
    t.inject("A", 0, 25.5,
             make_csnp(sysid("222222222222"), Level::L1,
                       {LspEntry{Id::lsp_id(sysid("222222222222"), 0, 0), 0, 1}}));
    REQUIRE(t.run(sec(25.0)));
    const Pdu* own = t.lsp("A", Level::L1, Id::lsp_id(sysid("111111111111"), 0, 0));
    REQUIRE(own != nullptr);
    REQUIRE(t.run(sec(25.5)));
    CHECK(own->flag(LspFlag::Srm, 0));
    CHECK(t.errors().empty());
}

TEST_CASE("a CSNP listing an unknown LSP id materialises a sequence-0 placeholder") {
    IsisNet t;
    two_routers(t);
    t.inject("A", 0, 25.5,
             make_csnp(sysid("222222222222"), Level::L1,
                       {LspEntry{Id::lsp_id(sysid("777777777777"), 0, 0), 0, 5}}));
    REQUIRE(t.run(sec(25.0)));
    const std::size_t before = t.lsp_count("A", Level::L1);
    REQUIRE(t.run(sec(25.5)));
    CHECK(t.lsp_count("A", Level::L1) == before + 1);
    const Pdu* placeholder = t.lsp("A", Level::L1, Id::lsp_id(sysid("777777777777"), 0, 0));
    REQUIRE(placeholder != nullptr);
    CHECK(placeholder->sequence_num == 0);
    CHECK(placeholder->ip_support == IpSupport::None);
    CHECK(placeholder->flag(LspFlag::Ssn, 0));  // so the next PSNP asks for it
    CHECK(t.fsm("A", 0, Level::L1)->psnp_required);
    // The placeholder is excluded from the SPF graph, so it changes no route.
    REQUIRE(t.run(sec(26.5)));
    CHECK(!t.cost("A", "10.77.0.0/24").has_value());
    CHECK(t.errors().empty());
}

TEST_CASE("T-19: nothing ages, refreshes or purges") {
    IsisNet t;
    two_routers(t);
    REQUIRE(t.run(sec(600.0)));
    // One LSP generation per router for the whole run: no refresh timer exists.
    CHECK(t.counters("A").lsp_generated == 1);
    CHECK(t.lsp_count("A", Level::L1) == 2);
    for (const PduTraceEntry& e : t.trace("A")) {
        if (e.type == PduType::L1Lsp) CHECK(e.sequence_num <= 1);
    }
    // Every LSP in the database has Remaining Lifetime 0.
    const AreaLspDb* db = lsp_dbase_find(*t.system("A"), Level::L1);
    REQUIRE(db != nullptr);
    for (const auto& lsp : db->lsps) CHECK(lsp->remaining_life == 0);
    CHECK(t.errors().empty());
}

TEST_CASE("T-19: a failed neighbour's LSP stays in the database but its routes go") {
    IsisNet t;
    t.add("A", router("1111.1111.1111", {p2p("10.0.0.1", "255.255.255.252", Level::L1)}));
    t.add("B", router("2222.2222.2222",
                      {p2p("10.0.0.2", "255.255.255.252", Level::L1), bcast("10.2.0.1")}));
    t.connect("A", 0, "B", 0);
    REQUIRE(t.run(sec(15.0)));
    REQUIRE(t.cost("A", "10.2.0.0/24").has_value());
    CHECK(*t.cost("A", "10.2.0.0/24") == 20);
    const std::size_t lsps = t.lsp_count("A", Level::L1);
    // B's node fails at t = 100.
    t.fail_node("B", sec(100.0));
    REQUIRE(t.run(sec(200.0)));
    // A still holds B's LSP -- nothing purges it -- but A's own LSP no longer lists B, so the
    // SPF finds no path and the route is gone.
    CHECK(t.lsp_count("A", Level::L1) == lsps);
    CHECK(t.lsp("A", Level::L1, Id::lsp_id(sysid("222222222222"), 0, 0)) != nullptr);
    CHECK(!t.cost("A", "10.2.0.0/24").has_value());
    CHECK(t.errors().empty());
}

TEST_CASE("T-20: LSP generation is damped by 0.1 s and nothing else") {
    IsisNet t;
    two_routers(t);
    // Flap the link every 0.2 s for 2 s, from t = 20: every flap falls in its own 0.1 s window,
    // so each one produces an LSP. `Min Generation Interval` (5 s) is never applied (spec 13.6).
    for (int i = 0; i < 10; ++i) {
        const double at = 20.0 + static_cast<double>(i) * 0.2;
        if (i % 2 == 0) {
            t.fail_link("A", 0, sec(at));
        } else {
            t.recover_link("A", 0, sec(at));
        }
    }
    REQUIRE(t.run(sec(19.0)));
    const std::uint64_t before = t.counters("A").lsp_generated;
    REQUIRE(t.run(sec(25.0)));
    const std::uint64_t generated = t.counters("A").lsp_generated - before;
    // Ten flaps, each in its own damping window: ten generations, not one.
    CHECK(generated == 10);
    CHECK(t.errors().empty());
}

TEST_CASE("T-20: several changes inside one damping window produce one LSP") {
    IsisNet t;
    two_routers(t);
    // Four flaps inside 0.1 s: one LSP generation.
    t.fail_link("A", 0, sec(20.00));
    t.recover_link("A", 0, sec(20.01));
    t.fail_link("A", 0, sec(20.02));
    t.recover_link("A", 0, sec(20.03));
    REQUIRE(t.run(sec(19.0)));
    const std::uint64_t before = t.counters("A").lsp_generated;
    REQUIRE(t.run(sec(21.0)));
    CHECK(t.counters("A").lsp_generated - before == 1);
    CHECK(t.errors().empty());
}

TEST_CASE("T-42: an SNP entry or an LSP with a malformed LSP id never enters the database") {
    // Spec 3.3 defines one shape for an LSP id: system id + pseudonode byte + LSP number. The
    // reference model never validates it, because it passes PDUs around as structures and
    // decodes nothing off a wire; ours decodes, so a crafted id can arrive. One that does used
    // to create a database entry no lookup could ever find again -- `AreaLspDb::find` answers
    // `kIncomparable` for an empty id -- so it could not be replaced by the real LSP, could not
    // be removed, and was re-advertised in every CSNP this node sent (spec 24.20).
    auto pair_p2p = [](IsisNet& t) {
        t.add("A", router("1111.1111.1111",
                          {p2p("10.0.1.1", "255.255.255.252", Level::L1), bcast("10.1.0.1")}, Level::L1));
        t.add("B", router("2222.2222.2222",
                          {p2p("10.0.1.2", "255.255.255.252", Level::L1), bcast("10.2.0.1")}, Level::L1));
        t.connect("A", 0, "B", 0);
    };
    SECTION("five CSNPs, each advertising one empty LSP id") {
        IsisNet t;
        pair_p2p(t);
        for (int k = 0; k < 5; ++k) {
            LspEntry e;
            e.lsp_id = Id{};
            e.sequence_num = 7;
            e.remaining_life = 0;
            t.inject("A", 0, 40.0 + k, make_csnp(sysid("222222222222"), Level::L1, {e}));
        }
        REQUIRE(t.run(sec(39.0)));
        const std::size_t before = t.lsp_count("A", Level::L1);
        REQUIRE(before == 2);
        REQUIRE(t.run(sec(60.0)));
        CHECK(t.lsp_count("A", Level::L1) == before);
        CHECK(t.system("A")->log.count(LogKind::DiscardPacket) >= 5);
        // The database and the routes are untouched.
        REQUIRE(t.cost("A", "10.2.0.0/24").has_value());
        CHECK(t.errors().empty());
    }
    SECTION("a CSNP entry whose id is one byte short is dropped, the well-formed one is not") {
        IsisNet t;
        pair_p2p(t);
        LspEntry bad;
        bad.lsp_id = Id::lan_id(sysid("333333333333"), 0);  // 7 bytes, not 8
        bad.sequence_num = 4;
        LspEntry good;
        good.lsp_id = Id::lsp_id(sysid("444444444444"), 0, 0);
        good.sequence_num = 4;
        t.inject("A", 0, 40.0, make_csnp(sysid("222222222222"), Level::L1, {bad, good}));
        REQUIRE(t.run(sec(60.0)));
        // Exactly one placeholder: the well-formed entry.
        CHECK(t.lsp("A", Level::L1, Id::lsp_id(sysid("444444444444"), 0, 0)) != nullptr);
        CHECK(t.lsp_count("A", Level::L1) == 3);
        for (const auto& p : lsp_dbase_find(*t.system("A"), Level::L1)->lsps) {
            CHECK(p->lsp_id.len() == t.system("A")->system_id_len + 2);
        }
        CHECK(t.errors().empty());
    }
    SECTION("an LSP whose own id is one byte short is discarded and evicts nothing") {
        IsisNet t;
        pair_p2p(t);
        Pdu shortid = make_lsp(sysid("222222222222"), Level::L1, 99, {sysid("490001")}, {}, {});
        shortid.lsp_id = Id::lan_id(sysid("222222222222"), 0);  // 7 bytes, not 8
        t.inject("A", 0, 40.0, std::move(shortid));
        REQUIRE(t.run(sec(39.0)));
        REQUIRE(t.cost("A", "10.2.0.0/24").has_value());
        const std::uint64_t before = *t.cost("A", "10.2.0.0/24");
        const std::size_t count_before = t.lsp_count("A", Level::L1);
        REQUIRE(t.run(sec(70.0)));
        // B's real LSP is still there, with its own content, and the route is unchanged.
        CHECK(t.lsp_count("A", Level::L1) == count_before);
        CHECK(t.lsp("A", Level::L1, Id::lsp_id(sysid("222222222222"), 0, 0)) != nullptr);
        REQUIRE(t.cost("A", "10.2.0.0/24").has_value());
        CHECK(*t.cost("A", "10.2.0.0/24") == before);
        CHECK(t.errors().empty());
    }
}
