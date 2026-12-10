// The message format, the TLVs, their sizes and the MTU-driven splitting
// (sim/docs/spec-eigrp.md section 14; acceptance tests 21.6, 21.9, 21.10, 21.16).
#include <catch2/catch_test_macros.hpp>

#include "eigrpfix.hpp"

using namespace netlab::eigrp;
using namespace netlab::eigrp::testing;

TEST_CASE("the constants of section 2 are the reference's", "[eigrp][message]") {
    // The whole table, so that a reviewer checking the spec against the code can run it.
    CHECK(kStart == -98);
    CHECK(kShutdown == -99);
    CHECK(kStartTimeJitter == 1.0e-5);
    CHECK(kPassiveIface == -1.0);
    CHECK(kConnectionClass1 == 1);
    CHECK(kInfiniteMetric == 4294967295.0);
    CHECK(kMetricCoefficient == 256.0);
    CHECK(kBwNormalizationKbps == 1.0e7);
    CHECK(kLoopbackIfaceDelay == 500.0);
    CHECK(kLoopbackIfaceBandwidth == 8'000'000.0);
    CHECK(kBwNormalizationKbps / kLoopbackIfaceBandwidth == 1.25);
    CHECK_FALSE(kConnectedNetworkMetricUpdate);
    CHECK(kMaxDelay == 16'700'000.0);
    CHECK(kMaxLoad == 255.0);
    CHECK(kMaxReliability == 255.0);
    CHECK(kMaxMtu == 8192.0);
    CHECK(kLoadInfinite == 256.0);
    CHECK(kPacketHeaderSize == 160);
    CHECK(kParametersTlvSize == 96);
    CHECK(kInternalRouteTlvSize == 224);
    CHECK(kMaxIpHeaderSize == 32);
    CHECK(kTypeParameters == 0x0001);
    CHECK(kTypeIpInternalRoute == 0x0102);
    CHECK(static_cast<int>(Opcode::Invalid) == -1);
    CHECK(static_cast<int>(Opcode::Update) == 1);
    CHECK(static_cast<int>(Opcode::Query) == 3);
    CHECK(static_cast<int>(Opcode::Reply) == 4);
    CHECK(static_cast<int>(Opcode::Hello) == 5);
    CHECK(static_cast<int>(Opcode::IpxSap) == 6);
    CHECK(kInStrm == 0);
    CHECK(kOutStrm == 0);
    CHECK(kSummaryAdminWeight == 5);
    CHECK(kDefaultAdminInternal == 90);
    CHECK(kDefaultAdminExternal == 170);
    CHECK(Ipv4Address{kAllEigrpRoutersValue} == Ipv4Address{224, 0, 0, 10});
    CHECK(kIpProtocolNumber == 88);
    CHECK(kInvalidIntfIndex == -1);
    CHECK(kInvalidAs == -1);
    CHECK(kAsIdSameAsProcessId == -1);
    CHECK(kIndexInvalid == -2);
    // The enumerations' numeric values matter, because the child switches on them.
    CHECK(static_cast<int>(EventType::MsgRcvd) == 0);
    CHECK(static_cast<int>(EventType::NodeFail) == 1);
    CHECK(static_cast<int>(EventType::NodeRec) == 2);
    CHECK(static_cast<int>(EventType::LinkFail) == 3);
    CHECK(static_cast<int>(EventType::LinkRec) == 4);
    CHECK(static_cast<int>(EventType::Redistr) == 5);
    CHECK(static_cast<int>(SummaryRole::None) == 0);
    CHECK(static_cast<int>(SummaryRole::ManualAddr) == 1);
    CHECK(static_cast<int>(SummaryRole::AutoAddr) == 2);
    CHECK(static_cast<int>(SummaryRole::SummarizedAddr) == 3);
    CHECK(static_cast<int>(DestType::Explicit) == 0);
    CHECK(static_cast<int>(DestType::Summary) == 1);
    CHECK(static_cast<int>(DestType::Any) == 2);
    CHECK(static_cast<int>(TrafficShare::Minimum) == 0);
    CHECK(static_cast<int>(TrafficShare::Balanced) == 1);
    CHECK(static_cast<int>(MetricOffsetDir::In) == 0);
    CHECK(static_cast<int>(MetricOffsetDir::Out) == 1);
    CHECK(static_cast<int>(SimEffMode::Disabled) == 0);
    CHECK(static_cast<int>(SimEffMode::Enabled) == 1);
    CHECK(static_cast<int>(ExtProtocolId::Igrp) == 1);
    CHECK(static_cast<int>(ExtProtocolId::Eigrp) == 2);
    CHECK(static_cast<int>(ExtProtocolId::StaticRoute) == 3);
    CHECK(static_cast<int>(ExtProtocolId::Rip) == 4);
    CHECK(static_cast<int>(ExtProtocolId::Hello) == 5);
    CHECK(static_cast<int>(ExtProtocolId::Ospf) == 6);
    CHECK(static_cast<int>(ExtProtocolId::IsIs) == 7);
    CHECK(static_cast<int>(ExtProtocolId::Egp) == 8);
    CHECK(static_cast<int>(ExtProtocolId::Bgp) == 9);
    CHECK(static_cast<int>(ExtProtocolId::ConnLink) == 11);  // 10 is skipped
    CHECK(static_cast<char>(DestStatus::Passive) == 'P');
    CHECK(static_cast<char>(DestStatus::Active) == 'A');
    // The derived predicates the reference keeps as macros.
    CHECK(dest_is_explicit(SummaryRole::None));
    CHECK(dest_is_explicit(SummaryRole::SummarizedAddr));
    CHECK_FALSE(dest_is_explicit(SummaryRole::ManualAddr));
    CHECK(summary_rank(SummaryRole::AutoAddr) < summary_rank(SummaryRole::ManualAddr));
    CHECK(summary_rank(SummaryRole::ManualAddr) < summary_rank(SummaryRole::None));
    // The defaults of section 16.
    CHECK(kDefaultHelloInterval == 5.0);
    CHECK(kDefaultHoldTime == 15.0);
    CHECK(kDefaultHoldTimeFactor == 3.0);
    CHECK(kHoldTimeThreeHelloTimes == -1.0);
    CHECK(kDefaultStartTime == 5.0);
    CHECK(kDefaultProcessId == 1);
    CHECK(kDefaultVariance == 1);
    CHECK(kDefaultStopTime == 365.0);
    CHECK(kStopTimeMinMargin == 125.0);
    CHECK(kDefaultConfLogLimit == 64);
    CHECK(kDefaultProtocolLogLimit == 128);
    CHECK(kDefaultResultsLogLimit == 128);
    CHECK(kDefaultLowLevelLogLimit == 32);
    // The RFC 7868 additions the optional modes use, which the reference does not have.
    CHECK(kTypeSequence == 0x0003);
    CHECK(kTypeSwVersion == 0x0004);
    CHECK(kTypeStub == 0x0005);
    CHECK(kTypeIpExternalRoute == 0x0103);
    CHECK(kSequenceTlvSize == 64);
    CHECK(kStubTlvSize == 48);
    CHECK(kExternalRouteTlvSize == 352);
}

TEST_CASE("the declared field sizes are the reference's", "[eigrp][message]") {
    const netlab::packet::FormatDef d = message_format_def();
    REQUIRE(d.name == "eigrp_message");
    REQUIRE(d.fields.size() == 5);
    CHECK(d.fields[0].name == "Opcode");
    CHECK(d.fields[0].bits == 8);
    CHECK(d.fields[1].name == "AS");
    CHECK(d.fields[1].bits == 32);
    CHECK(d.fields[2].name == "header");
    CHECK(d.fields[2].bits == 120);
    CHECK(d.fields[3].name == "Parameters TLV");
    CHECK(d.fields[4].name == "Route TLVs");
    // 8 + 32 + 120 = 160 bits = 20 bytes, the real EIGRP header length.
    CHECK(d.fields[0].bits + d.fields[1].bits + d.fields[2].bits == kPacketHeaderSize);
}

TEST_CASE("the message sizes are the ones the spec computes", "[eigrp][message]") {
    OutMessage hello;
    hello.opcode = Opcode::Hello;
    hello.params = ParametersTlv{};
    CHECK(message_bits(hello, false) == 256);  // 160 + 96 = 32 bytes

    OutMessage update;
    update.opcode = Opcode::Update;
    for (int k = 0; k < 10; ++k) {
        update.tlvs.push_back(Fixture::tlv("10.0." + std::to_string(k) + ".0", 24, "10.1.1.1", 1000.0));
    }
    CHECK(message_bits(update, false) == 2400);  // 160 + 224 * 10 = 300 bytes

    // An external route travels as the internal TLV with the internal length (19.16), unless the
    // RFC external TLV is switched on.
    RouteTlv ext = Fixture::tlv("10.9.9.0", 24, "10.1.1.1", 1000.0);
    ext.ext = ExternalData{addr("1.2.3.4"), 7.0, ExtProtocolId::StaticRoute, 0, 0, 0};
    CHECK(tlv_bits(ext, false) == kInternalRouteTlvSize);
    CHECK(tlv_bits(ext, true) == kExternalRouteTlvSize);
    CHECK(kInternalRouteTlvSize == 224);
    CHECK(kExternalRouteTlvSize == 352);
}

TEST_CASE("the TLV list round-trips through its encoding", "[eigrp][message]") {
    std::vector<RouteTlv> tlvs;
    RouteTlv a = Fixture::tlv("10.1.2.0", 24, "192.168.0.1", 281600.0, 100.0, 1000.0, 3);
    a.m.mtu = 1400;
    a.m.load = 17;
    a.m.reliability = 200;
    tlvs.push_back(a);
    RouteTlv b = Fixture::tlv("172.16.0.0", 16, "192.168.0.1", kInfiniteMetric, 0.0, 0.0, 0);
    b.m.load = kLoadInfinite;
    b.ext = ExternalData{addr("9.9.9.9"), 12345.0, ExtProtocolId::Bgp, 65001, 7, 1};
    tlvs.push_back(b);

    const netlab::packet::Bytes bytes = encode_tlvs(tlvs);
    const auto back = decode_tlvs(bytes);
    REQUIRE(back.has_value());
    REQUIRE(back->size() == 2);
    CHECK((*back)[0] == a);
    CHECK((*back)[1] == b);
    // A truncated or over-long buffer is refused rather than half-decoded.
    netlab::packet::Bytes short_buf = bytes;
    short_buf.pop_back();
    CHECK_FALSE(decode_tlvs(short_buf).has_value());
    netlab::packet::Bytes long_buf = bytes;
    long_buf.push_back(std::byte{0});
    CHECK_FALSE(decode_tlvs(long_buf).has_value());

    ParametersTlv p;
    p.value = 9.5;
    p.has_stub = true;
    p.stub_flags = stub_flag::connected;
    const auto pback = decode_parameters(encode_parameters(p));
    REQUIRE(pback.has_value());
    CHECK(*pback == p);

    // The sequence and ack numbers live in the 120-bit `header` field, not in a TLV, so they
    // cost no bits of their own (19.22).
    std::uint32_t seq = 0;
    std::uint32_t ack = 0;
    decode_header(encode_header(42, 41), seq, ack);
    CHECK(seq == 42);
    CHECK(ack == 41);
    CHECK(encode_header(42, 41).size() * 8 <= 120);
}

TEST_CASE("21.10 MTU-driven message splitting", "[eigrp][message][acceptance]") {
    // The per-packet capacity of a 1500-byte MTU: floor((1500*8 - 32*8 - 160) / 224) = 51.
    CHECK((1500 * 8 - 32 * 8 - 160) / 224 == 51);
    AsConfig cfg;
    cfg.auto_summary = false;
    // One interface towards the neighbour plus 59 more connected networks: 60 advertisable
    // destinations in all.
    std::vector<IfaceInit> ifaces;
    ifaces.push_back(iface(0, "10.0.0.1", 24, 10'000'000.0));
    for (int k = 1; k < 60; ++k) {
        ifaces.push_back(iface(k, "10." + std::to_string(k) + ".0.1", 24, 10'000'000.0));
    }
    Fixture f{ifaces, cfg};
    f.start();
    REQUIRE(f.eng->topology().num_destinations() == 60);
    f.host.clear_sent();
    // A new neighbour comes up and gets the full table.
    f.discover(0, "10.0.0.2");
    std::vector<const OutMessage*> updates;
    for (const OutMessage& m : f.host.sent) {
        if (m.opcode == Opcode::Update) updates.push_back(&m);
    }
    REQUIRE(updates.size() == 2);
    CHECK(updates[0]->tlvs.size() == 51);
    CHECK(updates[0]->total_bits == 160 + 224 * 51);
    CHECK(updates[0]->total_bits == 11584);
    CHECK(updates[1]->tlvs.size() == 9);
    CHECK(updates[1]->total_bits == 160 + 224 * 9);
    CHECK(updates[1]->total_bits == 2176);
}

TEST_CASE("a destination with no routes is advertised with an infinite-metric TLV",
          "[eigrp][message]") {
    AsConfig cfg;
    cfg.auto_summary = false;
    Fixture f{{iface(0, "10.0.0.1", 24, 10'000'000.0), iface(1, "10.0.1.1", 24, 10'000'000.0)}, cfg};
    f.start();
    f.discover(0, "10.0.0.2");
    f.discover(1, "10.0.1.2");
    // Learn a destination from A, then lose A with no other path to it.
    f.receive(Opcode::Update, 0, "10.0.0.2", {Fixture::tlv("172.16.9.0", 24, "10.0.0.2", 1000.0, 0.0)});
    REQUIRE(f.dest("172.16.9.0/24") != nullptr);
    f.host.clear_sent();
    f.expire_neighbour(0, "10.0.0.2");
    // It went active (B still exists) and was queried; B answers with infinity.
    RouteTlv unreach = Fixture::tlv("172.16.9.0", 24, "10.0.1.2", kInfiniteMetric, 0.0);
    unreach.m.load = kLoadInfinite;
    f.host.clear_sent();
    f.receive(Opcode::Reply, 1, "10.0.1.2", {unreach});
    CHECK(f.dest("172.16.9.0/24") == nullptr);
    // The triggered Update that followed carries the withdrawal.
    bool found = false;
    for (const OutMessage& m : f.host.sent) {
        if (m.opcode != Opcode::Update) continue;
        for (const RouteTlv& t : m.tlvs) {
            if (t.destination != addr("172.16.9.0")) continue;
            found = true;
            CHECK(t.cost == kInfiniteMetric);
            CHECK(t.m.load == kLoadInfinite);
            CHECK(t.m.reliability == 0.0);
            CHECK(t.hopcount == 0);
        }
    }
    CHECK(found);
}

TEST_CASE("the unreachable answers of a Reply come last and in reverse order",
          "[eigrp][message]") {
    AsConfig cfg;
    cfg.auto_summary = false;
    Fixture f{{iface(0, "10.0.0.1", 24, 10'000'000.0)}, cfg};
    f.start();
    f.discover(0, "10.0.0.2");
    f.host.clear_sent();
    // Two prefixes we know nothing about, plus our own connected network, in one Query.
    f.receive(Opcode::Query, 0, "10.0.0.2",
              {Fixture::tlv("192.168.1.0", 24, "10.0.0.2", 1000.0),
               Fixture::tlv("192.168.2.0", 24, "10.0.0.2", 1000.0),
               Fixture::tlv("10.0.0.0", 24, "10.0.0.2", 1000.0)});
    REQUIRE(f.host.count(Opcode::Reply) == 1);
    const OutMessage* reply = nullptr;
    for (const OutMessage& m : f.host.sent) {
        if (m.opcode == Opcode::Reply) reply = &m;
    }
    REQUIRE(reply != nullptr);
    REQUIRE(reply->tlvs.size() == 3);
    // The known destination first, then the unknown ones in the reverse of the Query's order.
    CHECK(reply->tlvs[0].destination == addr("10.0.0.0"));
    CHECK(reply->tlvs[1].destination == addr("192.168.2.0"));
    CHECK(reply->tlvs[2].destination == addr("192.168.1.0"));
    CHECK(reply->tlvs[1].cost == kInfiniteMetric);
    CHECK(reply->tlvs[2].cost == kInfiniteMetric);
}

TEST_CASE("a Hello carries the interface's hold time and nothing else", "[eigrp][message]") {
    AsConfig cfg;
    Fixture f{{iface(0, "10.0.0.1", 24, 10'000'000.0)}, cfg};
    f.rows[0].hello_interval = 2.0;
    f.rows[0].hold_time = 7.0;
    f.start();
    f.eng->hello_send(0, true);
    REQUIRE_FALSE(f.host.sent.empty());
    const OutMessage& m = f.host.sent.back();
    CHECK(m.opcode == Opcode::Hello);
    CHECK(m.multicast);
    CHECK(m.dest_addr == Ipv4Address{kAllEigrpRoutersValue});
    CHECK(m.dest_addr == Ipv4Address{224, 0, 0, 10});
    CHECK(m.out_intf == 0);
    REQUIRE(m.params.has_value());
    CHECK(m.params->type == kTypeParameters);
    CHECK(m.params->length == 96);
    CHECK(m.params->value == 7.0);
    CHECK_FALSE(m.params->has_stub);
    CHECK(m.tlvs.empty());
    CHECK(m.total_bits == 256);
    // The next Hello is one hello interval away.
    const auto next = f.host.next_timer();
    REQUIRE(next.has_value());
    CHECK(next->code == 0);
    CHECK(next->at.seconds() == 2.0);
}

TEST_CASE("the message trace prints the opcode by name", "[eigrp][message]") {
    // 19.30: the reference defines the opcode print procedure and never registers it, so the
    // field prints as a bare integer; here it is wired up.
    const std::string text = print_message(Opcode::Query, {Fixture::tlv("10.0.0.0", 24, "10.0.0.1", 7.0)});
    CHECK(text.find("Query") != std::string::npos);
    CHECK(text.find("10.0.0.0/24") != std::string::npos);
    CHECK(print_message(Opcode::Update, {}).find("Update") != std::string::npos);
    CHECK(print_message(Opcode::Reply, {}).find("Reply") != std::string::npos);
    CHECK(opcode_article_name(Opcode::Update) == "an Update");
    CHECK(opcode_article_name(Opcode::Query) == "a Query");
    CHECK(opcode_article_name(Opcode::Reply) == "a Reply");
    CHECK(opcode_article_name(Opcode::Hello) == "an Unknown");
}

TEST_CASE("an inbound route filter drops a prefix and an outbound one suppresses it",
          "[eigrp][message]") {
    AsConfig cfg;
    cfg.auto_summary = false;
    RouteFilter deny;
    deny.name = "deny10";
    deny.rules.push_back(RouteFilterRule{prefix("172.16.9.0/24"), false, false});
    deny.implicit_permit = true;
    cfg.filters.push_back(deny);
    Fixture f{{iface(0, "10.0.0.1", 24, 10'000'000.0), iface(1, "10.0.1.1", 24, 10'000'000.0)}, cfg};
    f.rows[0].receive_filter = "deny10";
    f.rows[1].send_filter = "deny10";
    f.host.traces.push_back(std::string(trace::acl));
    f.start();
    f.discover(0, "10.0.0.2");
    f.discover(1, "10.0.1.2");
    // Rejected on the way in.
    f.receive(Opcode::Update, 0, "10.0.0.2", {Fixture::tlv("172.16.9.0", 24, "10.0.0.2", 1000.0, 0.0)});
    CHECK(f.dest("172.16.9.0/24") == nullptr);
    CHECK_FALSE(f.host.trace_lines.empty());
    // Learned over the other interface, it is suppressed on the way out of interface 1.
    f.receive(Opcode::Update, 1, "10.0.1.2", {Fixture::tlv("172.16.9.0", 24, "10.0.1.2", 1000.0, 0.0)});
    REQUIRE(f.dest("172.16.9.0/24") != nullptr);
    f.host.clear_sent();
    (void)f.eng->hello_send(0, false);
    f.host.clear_sent();
    f.discover(1, "10.0.1.3");  // a new neighbour on interface 1 gets the full table
    for (const OutMessage& m : f.host.sent) {
        if (m.opcode != Opcode::Update || m.out_intf != 1) continue;
        for (const RouteTlv& t : m.tlvs) CHECK(t.destination != addr("172.16.9.0"));
    }
}

TEST_CASE("the received-message trace lists the TLVs the packet carried", "[eigrp][message]") {
    // `prepare_receive` hands its parsed TLV list straight to the handler rather than copying it,
    // so the trace has to be written from the list that now owns them. A trace of an empty TLV
    // list is what a move out from under it looks like.
    AsConfig cfg;
    cfg.auto_summary = false;
    Fixture f{{iface(0, "10.0.0.1", 24, 10'000'000.0)}, cfg};
    f.host.traces.push_back(std::string(trace::msg));
    f.start();
    f.discover(0, "10.0.0.2");
    f.receive(Opcode::Update, 0, "10.0.0.2",
              {Fixture::tlv("192.168.7.0", 24, "10.0.0.2", 0, 2000, 1000, 1)});
    bool found = false;
    for (const auto& [label, text] : f.host.trace_lines) {
        if (label != trace::msg) continue;
        if (text.find("Update") != std::string::npos && text.find("192.168.7.0") != std::string::npos) {
            found = true;
        }
    }
    CHECK(found);
}
