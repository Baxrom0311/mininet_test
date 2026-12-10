// The LDP PDU, its TLVs, the per-message sizes, the adjacency table, the role rule and the four
// configuration clamps (spec-mpls.md sections 7 to 12).
// Acceptance tests 15, 16 (the clamp half), 17, 18, 20, 21.
#include <catch2/catch_test_macros.hpp>

#include "netlab/mpls/codec.hpp"
#include "netlab/mpls/ldp.hpp"

using namespace netlab;
using namespace netlab::mpls;

namespace {

struct LdpBench {
    packet::FormatRegistry formats;
    packet::PacketIdGenerator ids{0};
    std::shared_ptr<const packet::Format> fmt;

    LdpBench() {
        register_formats(formats);
        fmt = formats.find(kLdpPduFormat);
    }

    packet::Packet make(LdpMessageType type, std::int32_t ldp_type = MPLSC_LDP_TYPE_CR_LDP,
                        const LdpIdentifier* id = nullptr, std::uint32_t message_id = 0) {
        return ldp_packet_create(ids, SimTime{}, fmt, type, ldp_type, id, message_id);
    }
};

}  // namespace

TEST_CASE("the message-type and status-code numbering is the model's") {
    CHECK(static_cast<int>(LdpMessageType::MplsC_Ldp_Notification) == 0x0001);
    CHECK(static_cast<int>(LdpMessageType::MplsC_Ldp_Hello) == 0x0100);
    CHECK(static_cast<int>(LdpMessageType::MplsC_Ldp_Initialization) == 0x0200);
    CHECK(static_cast<int>(LdpMessageType::MplsC_Ldp_KeepAlive) == 0x0201);
    CHECK(static_cast<int>(LdpMessageType::MplsC_Ldp_Label_Mapping) == 0x0400);
    CHECK(static_cast<int>(LdpMessageType::MplsC_Ldp_Label_Request) == 0x0401);
    CHECK(static_cast<int>(LdpMessageType::MplsC_Ldp_Label_Withdraw) == 0x0402);
    CHECK(static_cast<int>(LdpMessageType::MplsC_Ldp_Label_Release) == 0x0403);
    CHECK(static_cast<int>(LdpMessageType::MplsC_Ldp_Label_Abort_Request) == 0x0404);

    CHECK(static_cast<int>(StatusCode::MplsC_LDP_Success) == 0);
    CHECK(static_cast<int>(StatusCode::MplsC_LDP_Loop_Detected) == 11);
    CHECK(static_cast<int>(StatusCode::MplsC_LDP_No_Route) == 13);
    CHECK(static_cast<int>(StatusCode::MplsC_LDP_Label_Request_Aborted) == 20);
    CHECK(static_cast<int>(StatusCode::MplsC_LDP_Internal_Error) == 24);
    CHECK(static_cast<int>(StatusCode::MplsC_LDP_Route_Recovered) == 25);

    // Only three of the twenty-six are ever sent.
    int forwarded = 0;
    for (int c = 0; c <= 25; ++c) {
        if (status_code_is_forwarded(static_cast<StatusCode>(c))) ++forwarded;
    }
    CHECK(forwarded == 3);
}

TEST_CASE("the TLV type codes are the model's") {
    CHECK(static_cast<int>(LdpTlvType::MplsC_Ldp_FEC) == 0x0100);
    CHECK(static_cast<int>(LdpTlvType::MplsC_Ldp_Hop_Count) == 0x0103);
    CHECK(static_cast<int>(LdpTlvType::MplsC_Ldp_Path_Vector) == 0x0104);
    CHECK(static_cast<int>(LdpTlvType::MplsC_Ldp_Generic_Label) == 0x0200);
    CHECK(static_cast<int>(LdpTlvType::MplsC_Ldp_Status) == 0x0300);
    CHECK(static_cast<int>(LdpTlvType::MplsC_Ldp_Common_Hello_Params) == 0x0400);
    CHECK(static_cast<int>(LdpTlvType::MplsC_Ldp_Common_Session_Params) == 0x0500);
    CHECK(static_cast<int>(LdpTlvType::MplsC_Ldp_Label_Request_Message_Id) == 0x0600);
}

// Acceptance test 21.
TEST_CASE("acceptance 21: every PDU size is the fixed 168 bits plus the per-message constants") {
    CHECK(kLdpPduFixedBits == 168);
    CHECK(pdu_sizes(LdpMessageType::MplsC_Ldp_Hello, true).total_bits() == 200);
    CHECK(pdu_sizes(LdpMessageType::MplsC_Ldp_Initialization, true).total_bits() == 240);
    CHECK(pdu_sizes(LdpMessageType::MplsC_Ldp_KeepAlive, true).total_bits() == 168);
    CHECK(pdu_sizes(LdpMessageType::MplsC_Ldp_Label_Request, true).total_bits() == 464);
    CHECK(pdu_sizes(LdpMessageType::MplsC_Ldp_Label_Mapping, true).total_bits() == 392);
    CHECK(pdu_sizes(LdpMessageType::MplsC_Ldp_Label_Release, true).total_bits() == 232);
    CHECK(pdu_sizes(LdpMessageType::MplsC_Ldp_Notification, true, true).total_bits() == 312);
    CHECK(pdu_sizes(LdpMessageType::MplsC_Ldp_Label_Request, false).total_bits() == 264);
    CHECK(pdu_sizes(LdpMessageType::MplsC_Ldp_Label_Mapping, false).total_bits() == 264);
    // A notification with any other status code carries no optional parameter.
    CHECK(pdu_sizes(LdpMessageType::MplsC_Ldp_Notification, true, false).total_bits() == 280);
}

TEST_CASE("a declared TLV size does not depend on the contents") {
    LdpBench b;
    LdpPdu one;
    one.fec = TlvFec{{"a"}};
    one.er = TlvEr{};
    one.lsp_id = LspIdentifier{};
    packet::Packet p1 = b.make(LdpMessageType::MplsC_Ldp_Label_Request);
    REQUIRE(ldp_pdu_set(p1, one, LdpMessageType::MplsC_Ldp_Label_Request, true));

    LdpPdu many;
    many.fec = TlvFec{{"a", "b", "c", "d", "e"}};
    TlvEr er;
    for (int i = 0; i < 8; ++i) er.routes.push_back(TlvErHop{0, "R" + std::to_string(i), {}, "link"});
    many.er = er;
    many.lsp_id = LspIdentifier{};
    packet::Packet p2 = b.make(LdpMessageType::MplsC_Ldp_Label_Request);
    REQUIRE(ldp_pdu_set(p2, many, LdpMessageType::MplsC_Ldp_Label_Request, true));

    CHECK(p1.size_bits() == 464);
    CHECK(p2.size_bits() == 464);
}

TEST_CASE("a PDU round-trips through the three structure fields") {
    LdpBench b;
    const LdpIdentifier id{"R2", 3};
    packet::Packet pk = b.make(LdpMessageType::MplsC_Ldp_Label_Mapping, MPLSC_LDP_TYPE_CR_LDP, &id);
    LdpPdu pdu;
    pdu.fec = TlvFec{{"10.0.5.0", "10.0.6.0"}};
    pdu.label = 16;
    LspIdentifier lsp;
    lsp.router_name = "R1";
    lsp.lsp_id = 7;
    lsp.lsp_name = "L1";
    lsp.lsp_objid = 42;
    lsp.next_hop_addr = netaddr::Ipv4Address{10, 0, 1, 1};
    pdu.opt_lsp_id = lsp;
    REQUIRE(ldp_pdu_set(pk, pdu, LdpMessageType::MplsC_Ldp_Label_Mapping, true));

    CHECK(ldp_message_type(pk) == LdpMessageType::MplsC_Ldp_Label_Mapping);
    CHECK(ldp_packet_is_cr_ldp(pk));
    REQUIRE(ldp_identifier_get(pk).has_value());
    CHECK(ldp_identifier_get(pk)->router_name == "R2");
    CHECK(ldp_identifier_get(pk)->label_space_id == 3);
    CHECK(ldp_identifier_get(pk)->key() == "R2:3");

    const LdpPdu back = ldp_pdu_get(pk);
    REQUIRE(back.fec.has_value());
    CHECK(back.fec->fecs == std::vector<std::string>{"10.0.5.0", "10.0.6.0"});
    REQUIRE(back.label.has_value());
    CHECK(*back.label == 16);
    REQUIRE(back.opt_lsp_id.has_value());
    CHECK(back.opt_lsp_id->router_name == "R1");
    CHECK(back.opt_lsp_id->lsp_id == 7);
    CHECK(back.opt_lsp_id->lsp_name == "L1");
    CHECK(back.opt_lsp_id->lsp_objid == 42u);
    CHECK(back.opt_lsp_id->next_hop_addr == netaddr::Ipv4Address{10, 0, 1, 1});
    CHECK(back.opt_lsp_id->key() == "R1:7");
}

TEST_CASE("an explicit route round-trips hop by hop, names and all") {
    LdpBench b;
    packet::Packet pk = b.make(LdpMessageType::MplsC_Ldp_Label_Request);
    LdpPdu pdu;
    TlvEr er;
    er.priority = 2;
    er.routes = {TlvErHop{MPLSC_Node_Specification_Strict, "R2", netaddr::Ipv4Address{10, 0, 1, 2}, "l12"},
                 TlvErHop{MPLSC_Node_Specification_Loose, "R3", netaddr::Ipv4Address{10, 0, 2, 3}, "l23"}};
    pdu.er = er;
    pdu.lsp_id = LspIdentifier{};
    pdu.fec = TlvFec{{"f"}};
    REQUIRE(ldp_pdu_set(pk, pdu, LdpMessageType::MplsC_Ldp_Label_Request, true));
    const LdpPdu back = ldp_pdu_get(pk);
    REQUIRE(back.er.has_value());
    CHECK(back.er->priority == 2);
    REQUIRE(back.er->routes.size() == 2);
    CHECK(back.er->routes[0].hop_address == "R2");
    CHECK(back.er->routes[0].L == MPLSC_Node_Specification_Strict);
    CHECK(back.er->routes[0].hop_ip_address == netaddr::Ipv4Address{10, 0, 1, 2});
    CHECK(back.er->routes[0].link_name == "l12");
    CHECK(back.er->routes[1].hop_address == "R3");
    CHECK(back.er->routes[1].L == MPLSC_Node_Specification_Loose);
}

// Acceptance test 20.
TEST_CASE("acceptance 20: the Initialization carries a hard-coded keepalive time and A = 1") {
    LdpBench b;
    packet::Packet pk = b.make(LdpMessageType::MplsC_Ldp_Initialization);
    LdpPdu pdu;
    TlvInitMand init;
    init.keep_alive_time = 100;  // not the configured hold time
    init.A = 1;                  // always downstream on demand
    pdu.init = init;
    REQUIRE(ldp_pdu_set(pk, pdu, LdpMessageType::MplsC_Ldp_Initialization, true));
    const LdpPdu back = ldp_pdu_get(pk);
    REQUIRE(back.init.has_value());
    CHECK(back.init->keep_alive_time == 100u);
    CHECK(back.init->A == 1);
    CHECK(pdu_sizes(LdpMessageType::MplsC_Ldp_Initialization, true).mandatory_bits == 72);
    CHECK(pk.size_bits() == 240);
}

TEST_CASE("the notification status TLV carries the three bits the model sets") {
    LdpBench b;
    packet::Packet pk = b.make(LdpMessageType::MplsC_Ldp_Notification);
    LdpPdu pdu;
    TlvStatus s;
    s.U = 0;
    s.F = 1;
    s.Error_Bit = 1;
    s.Status_Data = StatusCode::MplsC_LDP_Label_Request_Aborted;
    pdu.status = s;
    pdu.opt_lsp_id = LspIdentifier{};
    REQUIRE(ldp_pdu_set(pk, pdu, LdpMessageType::MplsC_Ldp_Notification, true));
    const LdpPdu back = ldp_pdu_get(pk);
    REQUIRE(back.status.has_value());
    CHECK(back.status->U == 0);
    CHECK(back.status->F == 1);
    CHECK(back.status->Error_Bit == 1);
    CHECK(back.status->Status_Data == StatusCode::MplsC_LDP_Label_Request_Aborted);
    CHECK(back.status->Forward_Bit == 0);  // never written
    CHECK(pk.size_bits() == 312);
}

// Acceptance test 18.
TEST_CASE("acceptance 18: the node whose own name sorts earlier is the passive one") {
    CHECK(session_role_determine("R2", "R1") == SessionRole::LDP_Session_Passive);
    CHECK(session_role_determine("R1", "R2") == SessionRole::LDP_Session_Active);
    // A tie gives Active for both, which cannot happen with unique node names.
    CHECK(session_role_determine("R1", "R1") == SessionRole::LDP_Session_Active);
    // The comparison is the plain string one, so it is not numeric: R10 sorts before R2.
    CHECK(session_role_determine("R10", "R2") == SessionRole::LDP_Session_Active);
}

// Acceptance test 15.
TEST_CASE("acceptance 15: a hold time is the minimum of the local and the advertised one") {
    CHECK(hello_hold_time_resolve(30.0, 15.0) == 15.0);
    CHECK(hello_hold_time_resolve(10.0, 15.0) == 10.0);
    CHECK(hello_hold_time_resolve(15.0, 15.0) == 15.0);
}

// Acceptance test 16, the clamp half.
TEST_CASE("acceptance 16: the four clamps, with the asymmetry the model has") {
    DiscoveryConfig d;
    d.link_hello_hold_time = 0;
    d.link_hello_interval = 0;
    clamp_discovery_config(d);
    CHECK(d.link_hello_hold_time == 1000000.0);
    CHECK(d.link_hello_interval == 20.0);

    DiscoveryConfig neg;
    neg.link_hello_hold_time = -5;
    neg.link_hello_interval = -1;
    clamp_discovery_config(neg);
    CHECK(neg.link_hello_hold_time == 1000000.0);  // anything non-positive is corrected
    CHECK(neg.link_hello_interval == 20.0);

    SessionConfig s;
    s.hold_time = 0.0;
    s.keepalive_interval = 0.0;
    clamp_session_config(s);
    CHECK(s.hold_time == -1.0);
    CHECK(s.keepalive_interval == -1.0);

    // A negative session value is NOT corrected: only an exact zero is.
    SessionConfig sn;
    sn.hold_time = -7.0;
    sn.keepalive_interval = -7.0;
    clamp_session_config(sn);
    CHECK(sn.hold_time == -7.0);
    CHECK(sn.keepalive_interval == -7.0);

    // The shipped defaults already arrive as -1.0, so the two session clamps are dead defences.
    const SessionConfig def;
    CHECK(def.hold_time == -1.0);
    CHECK(def.keepalive_interval == -1.0);
    const DiscoveryConfig dd;
    CHECK(dd.link_hello_interval == 20.0);
    CHECK(dd.link_hello_hold_time == 1000000.0);
    CHECK(dd.link_hellos);
    CHECK_FALSE(dd.targeted_hellos);
}

// Acceptance test 17.
TEST_CASE("acceptance 17: one adjacency is stored under exactly five keys") {
    AdjacencyTable table;
    HelloAdjacency adj;
    adj.remote_ldp_identifier = LdpIdentifier{"R2", 3};
    adj.local_ldp_identifier = LdpIdentifier{"R1", 3};
    adj.iface_index = 3;
    adj.link_name = "R1<->R2";
    adj.session_identifier = adj.remote_ldp_identifier.key();
    table.add(std::move(adj));

    CHECK(table.size() == 1);
    CHECK(table.key_count() == 5);
    const std::vector<std::string> keys = table.keys();
    CHECK(std::find(keys.begin(), keys.end(), "R2-3") != keys.end());
    CHECK(std::find(keys.begin(), keys.end(), "R2:3") != keys.end());
    CHECK(std::find(keys.begin(), keys.end(), "R2") != keys.end());
    CHECK(std::find(keys.begin(), keys.end(), "3") != keys.end());
    CHECK(std::find(keys.begin(), keys.end(), "R1<->R2") != keys.end());

    // All five keys reach the same adjacency.
    const HelloAdjacency* by_id = table.find_by_ldp_id(LdpIdentifier{"R2", 3});
    REQUIRE(by_id != nullptr);
    CHECK(table.find_by_iface(3) == by_id);
    CHECK(table.find_by_node_and_iface("R2", 3) == by_id);
    CHECK(table.find(LdpSearchType::MplsC_LDP_Search_By_Link_Name, "R1<->R2") == by_id);
    CHECK(table.find(LdpSearchType::MplsC_LDP_Search_By_Address, "R2") == by_id);
    // The hyphen key space cannot collide with the colon one.
    CHECK(table.find(LdpSearchType::MplsC_LDP_Search_By_Node_And_Iface, "R2:3") == nullptr);
}

TEST_CASE("the key/value codec round-trips nested lists and escapes") {
    codec::Writer w;
    w.put("plain", "value");
    w.put("tricky", "a=b\\c\nd");
    w.put_int("n", -17);
    w.put_dbl("d", 1.5);
    w.put("list", "one");
    w.put("list", "two");
    w.open("hop", 0);
    w.put("name", "R1");
    w.close();
    w.open("hop", 1);
    w.put("name", "R2");
    w.close();

    const codec::Reader r(w.str());
    CHECK(r.get("plain") == "value");
    CHECK(r.get("tricky") == "a=b\\c\nd");
    CHECK(r.get_int("n") == -17);
    CHECK(r.get_dbl("d") == 1.5);
    CHECK(r.get_all("list") == std::vector<std::string>{"one", "two"});
    CHECK(r.count("hop") == 2);
    CHECK(r.get(codec::Reader::element("hop", 0, "name")) == "R1");
    CHECK(r.get(codec::Reader::element("hop", 1, "name")) == "R2");
    CHECK_FALSE(r.get("absent").has_value());
    CHECK(r.get_int("absent", 9) == 9);
}

TEST_CASE("the LDP type field tells plain LDP from CR-LDP on one shared format") {
    LdpBench b;
    packet::Packet cr = b.make(LdpMessageType::MplsC_Ldp_Label_Request, MPLSC_LDP_TYPE_CR_LDP);
    packet::Packet plain = b.make(LdpMessageType::MplsC_Ldp_Label_Request, MPLSC_LDP_TYPE_LDP);
    CHECK(ldp_packet_is_cr_ldp(cr));
    CHECK_FALSE(ldp_packet_is_cr_ldp(plain));
    CHECK(ldp_type_get(plain) == 1);
    CHECK(ldp_type_get(cr) == 2);
}

TEST_CASE("the PDU carries the version and the sender's own message id, never the packet id") {
    LdpBench b;
    packet::Packet pk = b.make(LdpMessageType::MplsC_Ldp_Hello, MPLSC_LDP_TYPE_CR_LDP, nullptr, 7);
    CHECK(*pk.get_uint(ldp_field::version) == 1u);
    // The sender's own per-run sequence number. The packet id must never reach a packet field:
    // its high bits are the partition number, so the field's value would depend on how the
    // scenario was partitioned (spec 12.1, CONTRACT.md).
    CHECK(*pk.get_double(ldp_field::message_id) == 7.0);
    CHECK(*pk.get_double(ldp_field::message_id) != static_cast<double>(pk.id()));
    // The two fields no sender ever writes stay at their defaults.
    CHECK(*pk.get_uint(ldp_field::pdu_length) == 0u);
    CHECK(*pk.get_uint(ldp_field::message_length) == 0u);
    CHECK(*pk.get_uint(ldp_field::u_bit) == 0u);
}
