// RSVP messages, their objects and the size arithmetic (spec-mpls.md section 14), plus the
// fast-reroute session flags of 22.2.
// Acceptance test 28.
#include <catch2/catch_test_macros.hpp>

#include "netlab/mpls/rsvp.hpp"

using namespace netlab;
using namespace netlab::mpls;
using namespace netlab::mpls::rsvp;

namespace {

SenderDescr one_sender() {
    SenderDescr d;
    Tspec t;
    t.bucket_rate = 1000;
    t.bucket_size = 2000;
    t.lsp_label = 16;
    d.traff_spec = t;
    Sender s;
    s.sender_addr = netaddr::Ipv4Address{10, 0, 0, 1};
    s.sender_port = 1;
    d.senders = {s};
    return d;
}

}  // namespace

TEST_CASE("the message types and error codes are the model's, gap included") {
    CHECK(static_cast<int>(MessageType::RsvpC_Path) == 1);
    CHECK(static_cast<int>(MessageType::RsvpC_Resv) == 2);
    CHECK(static_cast<int>(MessageType::RsvpC_Path_Error) == 3);
    CHECK(static_cast<int>(MessageType::RsvpC_Resv_Error) == 4);
    CHECK(static_cast<int>(MessageType::RsvpC_Path_Tear) == 5);
    CHECK(static_cast<int>(MessageType::RsvpC_Resv_Tear) == 6);
    CHECK(static_cast<int>(MessageType::RsvpC_Resv_Conf) == 7);
    CHECK(static_cast<int>(MessageType::RsvpC_Set_LSP) == 8);
    CHECK(static_cast<int>(MessageType::RsvpC_Message_Type_Undef) == -1);

    CHECK(static_cast<int>(ErrorCode::RsvpC_Err_Confirmation) == 0);
    CHECK(static_cast<int>(ErrorCode::RsvpC_Err_Admis_Cntrl_Fail) == 1);
    CHECK(static_cast<int>(ErrorCode::RsvpC_Err_No_Path_Inf) == 3);  // 2 is never used
    CHECK(static_cast<int>(ErrorCode::RsvpC_Err_LSP_Res_Not_Avail) == 7);

    CHECK(static_cast<int>(Style::RsvpC_Wild_Card) == 1);
    CHECK(static_cast<int>(Style::RsvpC_Fixed_Filter) == 2);
    CHECK(static_cast<int>(Style::RsvpC_Shared_Explicit) == 3);
}

TEST_CASE("the interrupt codes keep the enumerator ordering quirk") {
    CHECK(static_cast<int>(IntrptCode::RsvpC_Ip_Notif) == 0);
    CHECK(static_cast<int>(IntrptCode::RsvpC_State_Refresh) == 5);
    CHECK(static_cast<int>(IntrptCode::RsvpC_Setup_Lsp) == 7);
    CHECK(static_cast<int>(IntrptCode::RsvpC_Send_Label) == 8);
    CHECK(static_cast<int>(IntrptCode::RsvpC_Wait) == 10);
    CHECK(static_cast<int>(IntrptCode::RsvpC_Reroute_LSP) == 12);
    CHECK(static_cast<int>(IntrptCode::RsvpC_Setup_Bypass_Tunnel) == 13);
    // A comment sits between the two in the reference header, so this is 14, not 13.
    CHECK(static_cast<int>(IntrptCode::RsvpC_Lsp_End) == 14);
    // The two codes MPLS and RSVP share.
    CHECK(static_cast<int>(IntrptCode::RsvpC_Mpls_Ingress_Ler_Notif) == MplsC_Ingress_Ler_Intrpt);
    CHECK(static_cast<int>(IntrptCode::RsvpC_Mpls_Notif) == MplsC_Rsvp_TE_Intrpt);
}

// Acceptance test 28.
TEST_CASE("acceptance 28: the message sizes are the model's arithmetic") {
    MessageFields f;
    f.sender_descrs = {one_sender()};

    // A Path is always 112 bytes, however many senders or ERO hops it carries.
    CHECK(msg_size_bytes(MessageType::RsvpC_Path, f) == 112);
    ExplicitRoute ero;
    for (int i = 0; i < 6; ++i) ero.hops.push_back(RouteHop{});
    f.explicit_route = ero;
    f.sender_descrs.push_back(one_sender());
    CHECK(msg_size_bytes(MessageType::RsvpC_Path, f) == 112);
    CHECK(msg_size_bytes(MessageType::RsvpC_Path_Tear, f) == 76);

    MessageFields r;
    r.sender_descrs = {one_sender()};
    CHECK(msg_size_bytes(MessageType::RsvpC_Resv, r) == 48 + 32 + 12);  // 92
    r.nd_to_confirm_valid = true;
    CHECK(msg_size_bytes(MessageType::RsvpC_Resv, r) == 100);
    r.scope_list = {netaddr::Ipv4Address{10, 0, 0, 1}, netaddr::Ipv4Address{10, 0, 0, 2}};
    CHECK(msg_size_bytes(MessageType::RsvpC_Resv, r) == 100 + 4 + 2 * 4);  // 112

    MessageFields t;
    t.sender_descrs = {one_sender()};
    CHECK(msg_size_bytes(MessageType::RsvpC_Resv_Tear, t) == 40 + 44);   // 84
    CHECK(msg_size_bytes(MessageType::RsvpC_Resv_Error, t) == 52 + 44);  // 96
    CHECK(msg_size_bytes(MessageType::RsvpC_Resv_Conf, t) == 48 + 44);   // 92
}

TEST_CASE("the simulation-only members contribute nothing to the size") {
    MessageFields f;
    f.sender_descrs = {one_sender()};
    const std::uint64_t base = msg_size_bytes(MessageType::RsvpC_Resv, f);
    f.in_tspec = Tspec{};
    f.sender_nd_objid = 3;
    f.downstream_nd_objid = 4;
    f.msg_tunnel_type = TunnelType::MplsC_Bypass_Tunnel;
    f.route_data = {"a", "b", "c"};
    CHECK(msg_size_bytes(MessageType::RsvpC_Resv, f) == base);
}

TEST_CASE("a message packet carries the header length and the whole size in bits") {
    packet::FormatRegistry reg;
    register_formats(reg);
    packet::PacketIdGenerator ids(0);
    MessageFields f;
    Session s;
    s.dest_address = netaddr::Ipv4Address{10, 0, 3, 1};
    s.dest_port = 7;
    s.protocol_id = 4;
    s.lsp_id = LspIdentifier{"L1", 2};
    f.session = s;
    f.hop = netaddr::Ipv4Address{10, 0, 1, 1};
    f.time_values = 30.0;
    f.label_request = LabelRequest{0, 0x0800};
    ExplicitRoute ero;
    ero.hops = {RouteHop{STRICT_HOP, 1, netaddr::Ipv4Address{10, 0, 1, 2}, "R2", 0, 0},
                RouteHop{LOOSE_HOP, 1, netaddr::Ipv4Address{10, 0, 2, 3}, "R3", 0, 0}};
    f.explicit_route = ero;
    f.sender_descrs = {one_sender()};

    packet::Packet pk = msg_packet_create(ids, SimTime{}, reg.find(kRsvpFormat), MessageType::RsvpC_Path, f);
    CHECK(message_type(pk) == MessageType::RsvpC_Path);
    // The message length is the WHOLE message in bytes, header included -- `msg_size_bytes`
    // already counts the eight header bytes, so a Path is 112 bytes on the wire with a message
    // length of 112, not 120 (spec 14.4).
    CHECK(message_length(pk) == 112);
    CHECK(pk.size_bits() == 112 * 8);

    const MessageFields back = fields_get(pk);
    REQUIRE(back.session.has_value());
    CHECK(back.session->dest_address == netaddr::Ipv4Address{10, 0, 3, 1});
    CHECK(back.session->dest_port == 7);
    REQUIRE(back.session->lsp_id.has_value());
    CHECK(back.session->lsp_id->lsp_name == "L1");
    CHECK(back.session->lsp_id->lsp_objid == 2u);
    CHECK(back.hop == netaddr::Ipv4Address{10, 0, 1, 1});
    CHECK(back.time_values == 30.0);
    REQUIRE(back.label_request.has_value());
    CHECK(back.label_request->layer_3_protocol_id == 0x0800);
    REQUIRE(back.explicit_route.has_value());
    REQUIRE(back.explicit_route->hops.size() == 2);
    CHECK(back.explicit_route->hops[0].node_name == "R2");
    CHECK(back.explicit_route->hops[1].L == LOOSE_HOP);
    REQUIRE(back.sender_descrs.size() == 1);
    REQUIRE(back.sender_descrs[0].traff_spec.has_value());
    CHECK(back.sender_descrs[0].traff_spec->lsp_label == 16u);  // the label rides in the flowspec
    REQUIRE(back.sender_descrs[0].senders.size() == 1);
    CHECK(back.sender_descrs[0].senders[0].sender_addr == netaddr::Ipv4Address{10, 0, 0, 1});
}

TEST_CASE("a record route round-trips its labels and its flags") {
    packet::FormatRegistry reg;
    register_formats(reg);
    packet::PacketIdGenerator ids(0);
    MessageFields f;
    SenderDescr d = one_sender();
    RecordRoute rr;
    rr.hops = {RouteHop{STRICT_HOP, 1, netaddr::Ipv4Address{10, 0, 2, 2}, "R2", 16,
                        RSVPC_LOCAL_PROTECTION_AVAILABLE},
               RouteHop{STRICT_HOP, 1, netaddr::Ipv4Address{10, 0, 3, 3}, "R3", 17, 0}};
    d.record_route = rr;
    f.sender_descrs = {d};
    packet::Packet pk = msg_packet_create(ids, SimTime{}, reg.find(kRsvpFormat), MessageType::RsvpC_Resv, f);
    const MessageFields back = fields_get(pk);
    REQUIRE(back.sender_descrs.size() == 1);
    REQUIRE(back.sender_descrs[0].record_route.has_value());
    const std::vector<RouteHop>& hops = back.sender_descrs[0].record_route->hops;
    REQUIRE(hops.size() == 2);
    CHECK(hops[0].node_name == "R2");
    CHECK(hops[0].incoming_label == 16u);
    CHECK(hops[0].frr_flags == RSVPC_LOCAL_PROTECTION_AVAILABLE);
    CHECK(hops[1].incoming_label == 17u);
}

TEST_CASE("the fast-reroute session flags follow the two asymmetric branches of 22.2") {
    PathAttrs attrs;
    attrs.protection_scheme = FrrProtectionScheme::RsvpC_Frr_Protection_Scheme_None;

    SECTION("node Enabled requests the three bits for every LSP, whatever the LSP asked for") {
        Session s;
        s.lsp_id = LspIdentifier{"L1", 1};
        s.fast_reroute_flags = 0xF0;  // the branch clears first
        fast_reroute_flags_in_session_set(s, FRR_STATUS_ENABLED, attrs);
        CHECK((s.fast_reroute_flags & RSVPC_LOCAL_PROTECTION_DESIRED) != 0);
        CHECK((s.fast_reroute_flags & RSVPC_LABEL_RECORDING_DESIRED) != 0);
        CHECK((s.fast_reroute_flags & RSVPC_BANDWIDTH_PROTECTION_DESIRED) != 0);
        CHECK((s.fast_reroute_flags & RSVPC_NODE_PROTECTION_DESIRED) == 0);
        CHECK(s.fast_reroute_flags == 0x07);  // nothing of the old value survives
    }

    SECTION("node protection follows the LSP's many-to-one scheme") {
        PathAttrs node_attrs;
        node_attrs.protection_scheme = FrrProtectionScheme::RsvpC_Frr_Protection_Scheme_Manytoone;
        node_attrs.manytoone_scheme = ManytooneScheme::RsvpC_Manytoone_Scheme_Node;
        Session s;
        s.lsp_id = LspIdentifier{"L1", 1};
        fast_reroute_flags_in_session_set(s, FRR_STATUS_ENABLED, node_attrs);
        CHECK((s.fast_reroute_flags & RSVPC_NODE_PROTECTION_DESIRED) != 0);
    }

    SECTION("Use LSP Configuration only reacts to the many-to-one scheme and does not clear") {
        PathAttrs one_to_one;
        one_to_one.protection_scheme = FrrProtectionScheme::RsvpC_Frr_Protection_Scheme_Onetoone;
        Session s;
        s.lsp_id = LspIdentifier{"L1", 1};
        s.fast_reroute_flags = 0x40;
        fast_reroute_flags_in_session_set(s, FRR_STATUS_PER_LSP_CONFIG, one_to_one);
        CHECK(s.fast_reroute_flags == 0x40);  // one-to-one gets no flags at all

        PathAttrs many;
        many.protection_scheme = FrrProtectionScheme::RsvpC_Frr_Protection_Scheme_Manytoone;
        many.manytoone_scheme = ManytooneScheme::RsvpC_Manytoone_Scheme_Link;
        fast_reroute_flags_in_session_set(s, FRR_STATUS_PER_LSP_CONFIG, many);
        CHECK(s.fast_reroute_flags == (0x40 | 0x07));  // accumulated, not cleared
    }

    SECTION("Disabled sets nothing at all") {
        Session s;
        s.lsp_id = LspIdentifier{"L1", 1};
        fast_reroute_flags_in_session_set(s, FRR_STATUS_DISABLED, attrs);
        CHECK(s.fast_reroute_flags == RSVPC_INITIALIZE_FLAGS);
    }

    SECTION("a session with no LSP identifier tests the initialised values, not junk") {
        Session s;
        fast_reroute_flags_in_session_set(s, FRR_STATUS_PER_LSP_CONFIG, attrs);
        CHECK(s.fast_reroute_flags == RSVPC_INITIALIZE_FLAGS);
    }
}
