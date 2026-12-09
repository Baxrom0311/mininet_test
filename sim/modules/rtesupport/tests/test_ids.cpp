// Identity, normalisation, custom registration, the per-interface protocol enumeration and the
// pseudo-indices (spec sections 2, 5.2-5.4; acceptance tests 1-3).
#include <catch2/catch_test_macros.hpp>

#include "netlab/rtesupport/ids.hpp"

using namespace netlab::rtesupport;

TEST_CASE("acceptance 1: routeproc ids compose and decompose") {
    REQUIRE(routeproc_id(RouteProto::Ospf, 7) == 4'294'967'303ull);
    REQUIRE(protocol_of(routeproc_id(RouteProto::Ospf, 7)) == 1);
    REQUIRE(as_of(routeproc_id(RouteProto::Ospf, 7)) == 7u);
    REQUIRE(routeproc_id(RouteProto::Rip, 0) == 8'589'934'592ull);
    REQUIRE(as_of(routeproc_id(RouteProto::Rip, 0)) == 0u);
    REQUIRE(kAsIgnoreMultiProc == 0u);
}

TEST_CASE("acceptance 2: normalisation folds the specific forms") {
    REQUIRE(normalise_protocol(8) == 5);    // External EIGRP -> EIGRP
    REQUIRE(normalise_protocol(9) == 4);    // IBGP -> BGP
    REQUIRE(normalise_protocol(100) == 17);  // custom -> Custom
    REQUIRE(normalise_protocol(137) == 17);
    for (std::int32_t c = 0; c < kProtoCount; ++c) {
        if (c == 8 || c == 9) continue;
        REQUIRE(normalise_protocol(c) == c);
    }
    // The AS number survives.
    REQUIRE(normalise(routeproc_id(RouteProto::ExternalEigrp, 65000)) == routeproc_id(RouteProto::Eigrp, 65000));
    // The invalid sentinel normalises to itself.
    REQUIRE(normalise(kRouteProcInvalid) == kRouteProcInvalid);
    REQUIRE_FALSE(routeproc_valid(kRouteProcInvalid));
}

TEST_CASE("acceptance 3: custom protocols get ids from 100 upwards, repeated labels repeat") {
    CustomProtoRegistry reg;
    REQUIRE(reg.register_label("foo") == 100);
    REQUIRE(reg.register_label("bar") == 101);
    REQUIRE(reg.register_label("foo") == 100);
    REQUIRE(reg.size() == 2);
    REQUIRE(reg.id_of("bar").value() == 101);
    REQUIRE(reg.label_of(100).value() == "foo");
    REQUIRE_FALSE(reg.id_of("baz").has_value());
}

TEST_CASE("the twenty printed protocol names are the export column's spelling") {
    REQUIRE(proto_name(0) == "Direct");
    REQUIRE(proto_name(1) == "OSPF");
    REQUIRE(proto_name(2) == "RIP");
    REQUIRE(proto_name(3) == "IGRP");
    REQUIRE(proto_name(4) == "BGP");
    REQUIRE(proto_name(5) == "EIGRP");
    REQUIRE(proto_name(6) == "IS-IS");
    REQUIRE(proto_name(7) == "Static");
    REQUIRE(proto_name(8) == "EXT_EIGRP");
    REQUIRE(proto_name(9) == "IBGP");
    REQUIRE(proto_name(10) == "Default");
    REQUIRE(proto_name(11) == "RIPng");
    REQUIRE(proto_name(12) == "TORA");
    REQUIRE(proto_name(13) == "AODV");
    REQUIRE(proto_name(14) == "OLSR");
    REQUIRE(proto_name(15) == "Mobile IP");
    REQUIRE(proto_name(16) == "LDP");
    REQUIRE(proto_name(17) == "Custom");
    REQUIRE(proto_name(18) == "Local");
    REQUIRE(proto_name(19) == "HAIPE");
    REQUIRE(proto_name(137) == "Custom");
    // Only the convergence reason strings substitute `Local` for `Direct` (spec 2.4).
    REQUIRE(proto_name_for_reason(0) == "Local");
    REQUIRE(proto_name_for_reason(2) == "RIP");
}

TEST_CASE("restricted insertion and backup eligibility follow the protocol code") {
    REQUIRE(restricted_insert(100));
    REQUIRE(restricted_insert(static_cast<std::int32_t>(RouteProto::Default)));
    REQUIRE_FALSE(restricted_insert(static_cast<std::int32_t>(RouteProto::Rip)));
    REQUIRE_FALSE(backup_eligible(100));
    REQUIRE_FALSE(backup_eligible(static_cast<std::int32_t>(RouteProto::DirectlyConnected)));
    REQUIRE(backup_eligible(static_cast<std::int32_t>(RouteProto::Rip)));
}

TEST_CASE("the per-interface protocol enumeration converts with the model's asymmetry") {
    REQUIRE(iface_proto_to_route_proto(IfaceRteProtocol::None) == kProtoInvalid);
    REQUIRE(iface_proto_to_route_proto(IfaceRteProtocol::Igrp) == 3);
    REQUIRE(iface_proto_to_route_proto(IfaceRteProtocol::Ospf) == 1);
    REQUIRE(iface_proto_to_route_proto(IfaceRteProtocol::Isis) == 6);
    REQUIRE(iface_proto_to_route_proto(IfaceRteProtocol::Bgp) == 4);
    REQUIRE(iface_proto_to_route_proto(IfaceRteProtocol::Eigrp) == 5);
    REQUIRE(iface_proto_to_route_proto(IfaceRteProtocol::Rip) == 2);
    REQUIRE(iface_proto_to_route_proto(IfaceRteProtocol::Ripng) == 11);
    // Everything else collapses to Custom, even where the route-table enumeration has a code.
    const std::int32_t custom = static_cast<std::int32_t>(RouteProto::Custom);
    REQUIRE(iface_proto_to_route_proto(IfaceRteProtocol::Static) == custom);
    REQUIRE(iface_proto_to_route_proto(IfaceRteProtocol::Ospfv3) == custom);
    REQUIRE(iface_proto_to_route_proto(IfaceRteProtocol::Dsr) == custom);
    REQUIRE(iface_proto_to_route_proto(IfaceRteProtocol::Tora) == custom);
    REQUIRE(iface_proto_to_route_proto(IfaceRteProtocol::Aodv) == custom);
    REQUIRE(iface_proto_to_route_proto(IfaceRteProtocol::Olsr) == custom);
    REQUIRE(iface_proto_to_route_proto(IfaceRteProtocol::Grp) == custom);
    REQUIRE(iface_proto_to_route_proto(IfaceRteProtocol::MobileIsis) == custom);
    // The enumeration's own numbering.
    REQUIRE(static_cast<std::int32_t>(IfaceRteProtocol::Default) == -99);
    REQUIRE(static_cast<std::int32_t>(IfaceRteProtocol::Custom) == -2);
    REQUIRE(static_cast<std::int32_t>(IfaceRteProtocol::Static) == 14);
}

TEST_CASE("the node-wide bitmask maps OSPFv3 and Mobile IS-IS onto their base protocols") {
    REQUIRE(rte_bit_of(IfaceRteProtocol::Ospfv3) == rte_bit::ospf);
    REQUIRE(rte_bit_of(IfaceRteProtocol::MobileIsis) == rte_bit::isis);
    REQUIRE(rte_bit_of(IfaceRteProtocol::None) == 0u);
    REQUIRE(rte_bit::rip == 0x001u);
    REQUIRE(rte_bit::igrp == 0x002u);
    REQUIRE(rte_bit::ospf == 0x004u);
    REQUIRE(rte_bit::bgp == 0x008u);
    REQUIRE(rte_bit::eigrp == 0x010u);
    REQUIRE(rte_bit::isis == 0x020u);
    REQUIRE(rte_bit::ripng == 0x040u);
    REQUIRE(rte_bit::stat == 0x080u);
    REQUIRE(rte_bit::dsr == 0x100u);
    REQUIRE(rte_bit::tora == 0x200u);
    REQUIRE(rte_bit::aodv == 0x400u);
    REQUIRE(rte_bit::olsr == 0x800u);
    REQUIRE(rte_bit::name_of_bit(0) == "rip");
    REQUIRE(rte_bit::name_of_bit(5) == "isis");
    REQUIRE(rte_bit::name_of_bit(6) == "ripng");
    REQUIRE(rte_bit::name_of_bit(7).empty());
}

TEST_CASE("the interface pseudo-indices and the connectivity-check exemption") {
    REQUIRE(kIfaceNull0 == -10);
    REQUIRE(kIfaceLsp == -20);
    REQUIRE(kIfaceLdpBinding == -30);
    REQUIRE(kIfaceMpls6Pe == -35);
    REQUIRE(kIfaceMpls == -40);
    REQUIRE(kIfaceInvalid == -50);
    REQUIRE(kIfaceAllMajorPorts == -60);
    REQUIRE(iface_skips_connectivity_check(kIfaceNull0));
    REQUIRE(iface_skips_connectivity_check(kIfaceLsp));
    REQUIRE(iface_skips_connectivity_check(kIfaceMpls));
    REQUIRE(iface_skips_connectivity_check(kIfaceLdpBinding));
    REQUIRE(iface_skips_connectivity_check(kIfaceMpls6Pe));
    REQUIRE_FALSE(iface_skips_connectivity_check(kIfaceInvalid));
    REQUIRE_FALSE(iface_skips_connectivity_check(0));
}

TEST_CASE("the interrupt codes of the routing core") {
    REQUIRE(kCodeRedistribute == -100);
    REQUIRE(kCodeWakeOperate == 0);
    REQUIRE(kCodeWakeImport == 1);
    REQUIRE(kCodeSlotHandoff == 89);
    REQUIRE(kCodeLinkFail == -9001);
    REQUIRE(kCodeLinkRecover == -9002);
    REQUIRE(kCodeNodeFail == -9003);
    REQUIRE(kCodeNodeRecover == -9004);
}
