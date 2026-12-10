// The optional modes of section 19 that are off by default -- the reliable transport, stub
// routing, the RFC external TLV -- plus the IGRP metric EIGRP shares (section 7.7) and the
// several-AS case of 19.12.
#include <catch2/catch_test_macros.hpp>

#include <cmath>

#include "eigrpfix.hpp"
#include "eigrpnet.hpp"

using namespace netlab::eigrp;
using namespace netlab::eigrp::testing;

TEST_CASE("7.7 the IGRP metric is its own expression, not EIGRP's divided by 256",
          "[eigrp][igrp]") {
    const MetricComponents c{100.0, 1000.0, kMaxReliability, 0.0, 1500.0};
    // With the default K values the two agree up to the x256 scaling, which is the only part of
    // the claim that was ever true.
    CHECK(metric_compute(c, KValues{}) == (1000.0 + 100.0) * 256.0);
    CHECK(igrp_metric_compute(c, KValues{}) == 1000.0 + 100.0);
    // The same five components and the same accumulation rules: an IGRP update record carries
    // exactly what a route TLV does.
    const MetricComponents hop = route_fields_fill(c, MetricComponents{100.0, 2000.0, 200.0, 7.0, 1400.0});
    CHECK(igrp_metric_compute(hop, KValues{}) == 2000.0 + 200.0);
    CHECK(metric_compute(hop, KValues{}) == (2000.0 + 200.0) * 256.0);

    // 1. IGRP's infinity is IGRPC_METRIC_INFINITY = 0x7FFFFFFF, not EIGRP's 0xFFFFFFFF.
    CHECK(kIgrpInfiniteMetric == 2147483647.0);
    MetricComponents dead = c;
    dead.load = kLoadInfinite;
    CHECK(igrp_metric_compute(dead, KValues{}) == kIgrpInfiniteMetric);
    CHECK(metric_compute(dead, KValues{}) == kInfiniteMetric);
    // 2. An inverse bandwidth at or above that infinity answers infinity; EIGRP has no such test
    //    and reaches its own clamp instead.
    MetricComponents wide = c;
    wide.bandwidth = kIgrpInfiniteMetric;
    CHECK(igrp_metric_compute(wide, KValues{}) == kIgrpInfiniteMetric);
    // 3. There is no "all Ks are zero => 1" case: with every K zero the metric is simply 0.
    const KValues zero{0.0, 0.0, 0.0, 0.0, 0.0};
    CHECK(igrp_metric_compute(c, zero) == 0.0);
    CHECK(metric_compute(c, zero) == 1.0);
    // 4. The K5 != 0 branch keeps K3*delay out of the K2 denominator, so IGRP has no counterpart
    //    of deviation 19.1 and ignores its switch.
    const KValues k5{1.0, 1.0, 1.0, 0.0, 1.0};
    const double expected =
        (1.0 * 1000.0 + (1.0 * 1000.0) / (256.0 - 0.0) + 1.0 * 100.0) * (1.0 / kMaxReliability);
    CHECK(igrp_metric_compute(c, k5) == expected);
    Deviations opnet;
    opnet.opnet_k5_formula = true;
    CHECK(igrp_metric_compute(c, k5, opnet) == expected);
    CHECK(igrp_metric_compute(c, k5) != std::floor(metric_compute(c, k5) / kMetricCoefficient));
    // 5. Neither the x256 scaling nor the floor runs, so a fractional result survives.
    CHECK(expected != std::floor(expected));
    MetricComponents loaded = c;
    loaded.load = 100.0;
    const KValues k2{1.0, 1.0, 1.0, 0.0, 0.0};
    CHECK(igrp_metric_compute(loaded, k2) ==
          1000.0 + 1000.0 / (256.0 - 100.0) + 100.0);
    // Zero reliability with K5 != 0 is infinite; an all-invalid vector stays invalid.
    MetricComponents unreliable = c;
    unreliable.reliability = 0.0;
    CHECK(igrp_metric_compute(unreliable, k5) == kIgrpInfiniteMetric);
    const MetricComponents invalid{kInvalidMetric, kInvalidMetric, kInvalidMetric, kInvalidMetric,
                                   kInvalidMetric};
    CHECK(igrp_metric_compute(invalid, KValues{}) == kInvalidMetric);
}

TEST_CASE("19.22 the reliable transport mode numbers, acknowledges and retransmits",
          "[eigrp][rtp]") {
    Deviations dev;
    dev.reliable_transport = true;
    dev.rtp_retransmit_timeout = 4.0;
    dev.rtp_max_retries = 2;
    AsConfig cfg;
    cfg.auto_summary = false;
    Fixture f{{iface(0, "10.0.0.1", 24, 10'000'000.0), iface(1, "10.0.1.1", 24, 10'000'000.0)}, cfg,
              dev};
    f.start();
    f.discover(0, "10.0.0.2");
    // The full Update that followed the discovery carries a sequence number and an ack, and a
    // retransmission timer is pending for it.
    const OutMessage* update = nullptr;
    for (const OutMessage& m : f.host.sent) {
        if (m.opcode == Opcode::Update) update = &m;
    }
    REQUIRE(update != nullptr);
    CHECK(update->sequence == 1);
    CHECK(update->ack == 0);
    // The numbers ride in the 120-bit header field, which already reserves 32 bits for each, so
    // the reliable Update is exactly the size of an unreliable one: no Parameters TLV and no
    // Sequence TLV are added to an Update.
    CHECK_FALSE(update->params.has_value());
    CHECK(update->total_bits == message_bits(*update, false));
    CHECK(update->total_bits == kPacketHeaderSize + kInternalRouteTlvSize * update->tlvs.size());
    const Neighbour& n = f.eng->interfaces().at(0).neighbours.front();
    CHECK(n.awaiting_ack);
    REQUIRE(n.outstanding.has_value());
    CHECK(n.outstanding->sequence == 1);
    CHECK(n.retransmit_timer.valid());
    CHECK(n.retransmit_timer.at.seconds() == 4.0);

    SECTION("an acknowledgement clears the outstanding packet") {
        RxMessage rx;
        rx.opcode = Opcode::Hello;
        rx.src_addr = addr("10.0.0.2");
        rx.iface_received = addr("10.0.0.1");
        ParametersTlv p;
        p.value = kDefaultHoldTime;
        rx.params = p;
        rx.sequence = 5;
        rx.ack = 1;
        (void)f.eng->prepare_receive(rx);
        const Neighbour& after = f.eng->interfaces().at(0).neighbours.front();
        CHECK_FALSE(after.awaiting_ack);
        CHECK_FALSE(after.outstanding.has_value());
        // The peer's sequence number was recorded, so the next packet out acknowledges it.
        CHECK(after.last_seq_received == 5);
    }
    SECTION("an unacknowledged packet is sent again, unchanged") {
        const std::size_t before = f.host.sent.size();
        const OutMessage expected = *f.eng->interfaces().at(0).neighbours.front().outstanding;
        const int code = f.eng->rtp_code(0, 0);
        f.eng->rtp_retransmit(code);
        REQUIRE(f.host.sent.size() == before + 1);
        const OutMessage& again = f.host.sent.back();
        CHECK(again.opcode == expected.opcode);
        CHECK(again.sequence == expected.sequence);
        CHECK(again.dest_addr == expected.dest_addr);
        CHECK(again.tlvs.size() == expected.tlvs.size());
        CHECK(again.total_bits == expected.total_bits);
        CHECK(f.eng->interfaces().at(0).neighbours.front().retries == 1);
        // And again, with the same sequence number.
        f.eng->rtp_retransmit(code);
        REQUIRE(f.host.sent.size() == before + 2);
        CHECK(f.host.sent.back().sequence == expected.sequence);
    }
    SECTION("the retry limit resets the adjacency") {
        const int code = f.eng->rtp_code(0, 0);
        f.eng->rtp_retransmit(code);
        CHECK(f.eng->interfaces().at(0).neighbours.front().retries == 1);
        f.eng->rtp_retransmit(code);
        CHECK(f.eng->interfaces().at(0).neighbours.front().retries == 2);
        const std::size_t sent = f.host.sent.size();
        f.eng->rtp_retransmit(code);
        // The third expiry is past the limit: the neighbour is gone and nothing was re-emitted.
        CHECK(f.eng->interfaces().at(0).neighbours.empty());
        bool resent = false;
        for (std::size_t i = sent; i < f.host.sent.size(); ++i) {
            if (f.host.sent[i].sequence == 1) resent = true;
        }
        CHECK_FALSE(resent);
    }
}

TEST_CASE("19.22 two reliable-transport peers keep their adjacency", "[eigrp][rtp]") {
    // Each side's ack used to be hard-wired to 0, because `last_seq_received` was never written;
    // the peer rejected every ack, never cleared `awaiting_ack` and tore the adjacency down once
    // the retry limit ran out. The two engines here exchange real packets, with each side's
    // output fed to the other as input.
    Deviations dev;
    dev.reliable_transport = true;
    dev.rtp_retransmit_timeout = 4.0;
    dev.rtp_max_retries = 2;
    AsConfig cfg;
    cfg.auto_summary = false;
    Fixture a{{iface(0, "10.0.0.1", 24, 10'000'000.0)}, cfg, dev};
    Fixture b{{iface(0, "10.0.0.2", 24, 10'000'000.0)}, cfg, dev};
    a.start();
    b.start();
    a.discover(0, "10.0.0.2");
    b.discover(0, "10.0.0.1");

    // Deliver everything each side sent to the other, in order, three rounds.
    auto deliver = [](Fixture& from, Fixture& to, std::string_view src, std::string_view dst) {
        std::vector<OutMessage> out = from.host.sent;
        from.host.clear_sent();
        for (const OutMessage& m : out) {
            RxMessage rx;
            rx.opcode = m.opcode;
            rx.src_addr = addr(src);
            rx.iface_received = addr(dst);
            rx.params = m.params;
            rx.tlvs = m.tlvs;
            rx.sequence = m.sequence;
            rx.ack = m.ack;
            rx.total_bits = m.total_bits;
            const RxPrepared r = to.eng->prepare_receive(rx);
            if (r.opcode == Opcode::Update && r.have_neighbour) {
                to.eng->update_process(r.tlvs, r.intf_index, r.neighbour_index);
            }
        }
    };
    for (int round = 0; round < 3; ++round) {
        deliver(a, b, "10.0.0.1", "10.0.0.2");
        deliver(b, a, "10.0.0.2", "10.0.0.1");
    }
    REQUIRE(a.eng->interfaces().at(0).neighbours.size() == 1);
    REQUIRE(b.eng->interfaces().at(0).neighbours.size() == 1);
    const Neighbour& na = a.eng->interfaces().at(0).neighbours.front();
    const Neighbour& nb = b.eng->interfaces().at(0).neighbours.front();
    CHECK_FALSE(na.awaiting_ack);
    CHECK_FALSE(nb.awaiting_ack);
    CHECK_FALSE(na.outstanding.has_value());
    CHECK_FALSE(nb.outstanding.has_value());
    CHECK(na.last_seq_received >= 1);
    CHECK(nb.last_seq_received >= 1);
    CHECK(na.queue.empty());
    CHECK(nb.queue.empty());
}

TEST_CASE("without the reliable transport mode nothing is numbered or retransmitted",
          "[eigrp][rtp]") {
    AsConfig cfg;
    cfg.auto_summary = false;
    Fixture f{{iface(0, "10.0.0.1", 24, 10'000'000.0)}, cfg};
    f.start();
    f.discover(0, "10.0.0.2");
    for (const OutMessage& m : f.host.sent) {
        if (m.opcode == Opcode::Hello) continue;
        // An Update/Query/Reply carries no Parameters TLV at all, and no sequence or ack.
        CHECK_FALSE(m.params.has_value());
        CHECK(m.sequence == 0);
        CHECK(m.ack == 0);
        CHECK_FALSE(m.multicast);  // one unicast datagram per neighbour (19.22)
    }
    const Neighbour& n = f.eng->interfaces().at(0).neighbours.front();
    CHECK_FALSE(n.awaiting_ack);
    CHECK_FALSE(n.retransmit_timer.valid());
    CHECK(n.queue.empty());
    CHECK_FALSE(n.outstanding.has_value());
    for (const FakeTimer& t : f.host.timers) CHECK_FALSE(AsEngine::is_rtp_code(t.code));
}

TEST_CASE("19.25 stub routing is inert by default and suppresses queries when switched on",
          "[eigrp][stub]") {
    auto build = [](bool enabled, std::uint32_t flags) {
        Deviations dev;
        dev.stub_routing = enabled;
        AsConfig cfg;
        cfg.auto_summary = false;
        cfg.stub = true;
        cfg.stub_flags = flags;
        Fixture f{{iface(0, "10.0.0.1", 24, 10'000'000.0), iface(1, "10.0.1.1", 24, 10'000'000.0)},
                  cfg, dev};
        f.start();
        return f;
    };
    SECTION("inert: the Hello carries no Stub TLV and a stub neighbour is queried like any other") {
        Fixture f = build(false, stub_flag::connected | stub_flag::summary);
        f.eng->hello_send(0, false);
        REQUIRE_FALSE(f.host.sent.empty());
        REQUIRE(f.host.sent.back().params.has_value());
        CHECK_FALSE(f.host.sent.back().params->has_stub);
    }
    SECTION("switched on: the Hello carries the Stub TLV's flags, and grows by its size") {
        Fixture f = build(true, stub_flag::connected | stub_flag::summary);
        f.eng->hello_send(0, false);
        REQUIRE_FALSE(f.host.sent.empty());
        REQUIRE(f.host.sent.back().params.has_value());
        CHECK(f.host.sent.back().params->has_stub);
        CHECK(f.host.sent.back().params->stub_flags == (stub_flag::connected | stub_flag::summary));
        CHECK(f.host.sent.back().total_bits == kPacketHeaderSize + kParametersTlvSize + kStubTlvSize);
        // Without the mode the Hello is the reference's 256 bits.
        Fixture g = build(false, stub_flag::connected);
        g.eng->hello_send(0, false);
        REQUIRE_FALSE(g.host.sent.empty());
        CHECK(g.host.sent.back().total_bits == 256);
    }
    SECTION("switched on: a stub neighbour is never queried") {
        Deviations dev;
        dev.stub_routing = true;
        AsConfig cfg;
        cfg.auto_summary = false;
        Fixture f{{iface(0, "10.0.0.1", 24, 10'000'000.0), iface(1, "10.0.1.1", 24, 10'000'000.0),
                   iface(2, "10.0.2.1", 24, 10'000'000.0)},
                  cfg, dev};
        f.start();
        // The neighbour on interface 1 announces itself as a stub router.
        RxMessage rx;
        rx.opcode = Opcode::Hello;
        rx.src_addr = addr("10.0.1.2");
        rx.iface_received = addr("10.0.1.1");
        ParametersTlv p;
        p.value = kDefaultHoldTime;
        p.has_stub = true;
        p.stub_flags = stub_flag::connected;
        rx.params = p;
        const RxPrepared r = f.eng->prepare_receive(rx);
        f.eng->hello_process(r.src_addr, r.intf_index, *rx.params);
        f.discover(0, "10.0.0.2");
        f.discover(2, "10.0.2.2");
        CHECK(f.eng->interfaces().at(1).neighbours.front().stub);
        f.receive(Opcode::Update, 0, "10.0.0.2",
                  {Fixture::tlv("172.16.9.0", 24, "10.0.0.2", 1000.0, 0.0)});
        f.host.clear_sent();
        // The sole successor reports it unreachable, so the destination goes active.
        RouteTlv dead = Fixture::tlv("172.16.9.0", 24, "10.0.0.2", kInfiniteMetric, 0.0);
        dead.m.load = kLoadInfinite;
        f.receive(Opcode::Update, 0, "10.0.0.2", {dead});
        const Destination* d = f.dest("172.16.9.0/24");
        REQUIRE(d != nullptr);
        CHECK(d->status == DestStatus::Active);
        // Only the non-stub neighbour was queried, and the query count reflects that.
        std::vector<Ipv4Address> queried;
        for (const OutMessage& m : f.host.sent) {
            if (m.opcode == Opcode::Query) queried.push_back(m.dest_addr);
        }
        CHECK(queried == std::vector<Ipv4Address>{addr("10.0.2.2")});
        CHECK(d->query_count == 1);
    }
    SECTION("switched on: a receive-only stub advertises nothing") {
        Fixture f = build(true, stub_flag::receive_only);
        f.discover(0, "10.0.0.2");
        for (const OutMessage& m : f.host.sent) {
            if (m.opcode == Opcode::Update) CHECK(m.tlvs.empty());
        }
    }
    SECTION("switched on: a connected-only stub advertises its connected networks") {
        Fixture f = build(true, stub_flag::connected);
        f.host.clear_sent();
        f.discover(0, "10.0.0.2");
        bool advertised = false;
        for (const OutMessage& m : f.host.sent) {
            for (const RouteTlv& t : m.tlvs) {
                if (t.destination == addr("10.0.1.0")) advertised = true;
            }
        }
        CHECK(advertised);
    }
}

TEST_CASE("19.16 the RFC external TLV mode changes the type and the size", "[eigrp][modes]") {
    Deviations dev;
    dev.rfc_external_tlv = true;
    AsConfig cfg;
    cfg.auto_summary = false;
    cfg.redist.enabled = true;
    RedistSource s;
    s.protocol = "static";
    s.enabled = true;
    cfg.redist.sources.push_back(s);
    Fixture f{{iface(0, "10.0.0.1", 24, 10'000'000.0)}, cfg, dev};
    f.start();
    f.discover(0, "10.0.0.2");
    f.host.clear_sent();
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
    REQUIRE(f.host.count(Opcode::Update) == 1);
    const OutMessage& m = f.host.sent.front();
    REQUIRE(m.tlvs.size() == 1);
    CHECK(m.tlvs.front().type == kTypeIpExternalRoute);
    CHECK(m.tlvs.front().length == static_cast<std::int32_t>(kExternalRouteTlvSize));
    CHECK(m.total_bits == kPacketHeaderSize + kExternalRouteTlvSize);
}

TEST_CASE("19.28 a summary of an external route is advertised as internal by default",
          "[eigrp][modes]") {
    auto build = [](bool opnet, SummaryRole role) {
        Deviations dev;
        dev.opnet_summary_ext_data = opnet;
        AsConfig cfg;
        cfg.auto_summary = role == SummaryRole::AutoAddr;
        // Interface 1 carries the connected 10.x network over a slow link, so the external
        // route learned over the fast interface 0 is the summary's cheapest component.
        Fixture f{{iface(0, "192.168.1.1", 24, 10'000'000.0), iface(1, "10.5.5.1", 24, 1'544'000.0)},
                  cfg, dev};
        if (role == SummaryRole::ManualAddr) {
            f.rows[0].summary_addresses.push_back(SummaryAddressRow{kInvalidAs, prefix("10.0.0.0/8")});
        }
        f.start();
        f.discover(0, "192.168.1.2");
        f.discover(1, "10.5.5.2");
        // An external 10.x route arrives and becomes the summary's cheapest component.
        RouteTlv ext = Fixture::tlv("10.9.9.0", 24, "192.168.1.2", 10.0, 0.0);
        ext.ext = ExternalData{addr("1.1.1.1"), 5.0, ExtProtocolId::StaticRoute, 0, 0, 0};
        f.receive(Opcode::Update, 0, "192.168.1.2", {ext});
        f.host.clear_sent();
        f.discover(0, "192.168.1.3");  // a new neighbour gets the full table
        for (const OutMessage& m : f.host.sent) {
            for (const RouteTlv& t : m.tlvs) {
                if (t.destination == addr("10.0.0.0")) return t.external();
            }
        }
        return false;
    };
    // The default: a summary is advertised as internal whatever its components are.
    CHECK_FALSE(build(false, SummaryRole::AutoAddr));
    CHECK_FALSE(build(false, SummaryRole::ManualAddr));
    // The reference's condition: the manual summary loses the external data and the auto summary
    // keeps it, which is the inverse of what its own comment says.
    CHECK(build(true, SummaryRole::AutoAddr));
    CHECK_FALSE(build(true, SummaryRole::ManualAddr));
}

TEST_CASE("two autonomous systems on one node keep their own tables", "[eigrp][modes]") {
    Topology topo;
    NodeConfig cfg = no_sim_efficiency();
    AsConfig as1;
    as1.process_id = 100;
    as1.auto_summary = false;
    AsConfig as2;
    as2.process_id = 200;
    as2.auto_summary = true;  // 19.12: with the module-wide flag this would win for both
    cfg.processes.push_back(as1);
    cfg.processes.push_back(as2);
    // Interface 0 belongs to AS 100 only, interface 1 to AS 200 only.
    IfaceConfig if0;
    if0.name = "IF0";
    if0.runs_eigrp = true;
    if0.ases = {100};
    IfaceConfig if1;
    if1.name = "IF1";
    if1.runs_eigrp = true;
    if1.ases = {200};
    cfg.interfaces = {if0, if1};
    topo.add("R", {nif("10.0.0.1"), nif("172.16.0.1")}, 100, cfg);
    REQUIRE(topo.run(sec(10)).has_value());

    ModuleMemory* mm = topo.memory("R");
    REQUIRE(mm != nullptr);
    REQUIRE(mm->ases.size() == 2);
    REQUIRE(mm->children.size() == 2);
    AsEngine* e100 = topo.engine("R", 0);
    AsEngine* e200 = topo.engine("R", 1);
    REQUIRE(e100 != nullptr);
    REQUIRE(e200 != nullptr);
    CHECK(e100->as_id() == 100);
    CHECK(e200->as_id() == 200);
    // Each AS runs EIGRP on its own interface only.
    CHECK(e100->interfaces().at(0).eigrp_used);
    CHECK_FALSE(e100->interfaces().at(1).eigrp_used);
    CHECK_FALSE(e200->interfaces().at(0).eigrp_used);
    CHECK(e200->interfaces().at(1).eigrp_used);
    // And has only its own connected network in its topology table.
    CHECK(e100->topology().num_destinations() == 1);
    CHECK(e100->topology().at(0).prefix == Ipv4Prefix::parse("10.0.0.0/24").value());
    // AS 200's auto summary is its own: AS 100 keeps auto summary off (19.12 fixed).
    CHECK_FALSE(e100->auto_summary_enabled());
    CHECK(e200->auto_summary_enabled());
}

TEST_CASE("19.12 the reference's module-wide auto summary flag lets the last AS win",
          "[eigrp][modes]") {
    Topology topo;
    NodeConfig cfg = no_sim_efficiency();
    cfg.deviations.opnet_module_wide_auto_summary = true;
    AsConfig as1;
    as1.process_id = 100;
    as1.auto_summary = false;
    AsConfig as2;
    as2.process_id = 200;
    as2.auto_summary = true;
    cfg.processes.push_back(as1);
    cfg.processes.push_back(as2);
    IfaceConfig if0;
    if0.name = "IF0";
    if0.runs_eigrp = true;
    cfg.interfaces = {if0};
    topo.add("R", {nif("10.0.0.1")}, 100, cfg);
    REQUIRE(topo.run(sec(10)).has_value());
    AsEngine* e100 = topo.engine("R", 0);
    REQUIRE(e100 != nullptr);
    // The last AS read set the module-wide flag, so AS 100 now reports it too.
    CHECK(e100->auto_summary_enabled());
}

TEST_CASE("19.22 reliable transport over the real packet keeps two routers adjacent",
          "[eigrp][rtp][network]") {
    // The same thing through the process models, so the sequence and ack really travel in the
    // 120-bit header field and the retransmission timer really fires. The run is longer than
    // rtp_max_retries x rtp_retransmit_timeout, so a mode that never acknowledged anything would
    // have reset both adjacencies by the end.
    NodeConfig cfg = no_sim_efficiency();
    cfg.deviations.reliable_transport = true;
    cfg.deviations.rtp_retransmit_timeout = 4.0;
    cfg.deviations.rtp_max_retries = 3;
    Topology topo;
    topo.add("A", {nif("10.0.0.1"), nif("10.1.0.1")}, 100, cfg);
    topo.add("B", {nif("10.0.0.2"), nif("10.2.0.1")}, 100, cfg);
    topo.connect("A", 0, "B", 0, SimTime::from_ms(1));
    REQUIRE(topo.run(sec(120)).has_value());

    for (const char* name : {"A", "B"}) {
        AsEngine* e = topo.engine(name);
        REQUIRE(e != nullptr);
        REQUIRE(e->interfaces().at(0).neighbours.size() == 1);
        const Neighbour& n = e->interfaces().at(0).neighbours.front();
        CHECK_FALSE(n.awaiting_ack);
        CHECK_FALSE(n.outstanding.has_value());
        CHECK(n.queue.empty());
        CHECK(n.retries == 0);
        CHECK(n.last_seq_received >= 1);
    }
    // Both learned the other's far network, so the queue really drained.
    CHECK(topo.engine("A")->topology().find(Ipv4Prefix::parse("10.2.0.0/24").value(),
                                            DestType::Explicit) != std::nullopt);
    CHECK(topo.engine("B")->topology().find(Ipv4Prefix::parse("10.1.0.0/24").value(),
                                            DestType::Explicit) != std::nullopt);
    CHECK(topo.invariant_violations() == std::vector<std::string>{});
}
