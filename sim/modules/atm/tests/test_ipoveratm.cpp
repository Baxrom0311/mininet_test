// IP over ATM: the existing `ip` module routing over an ATM cloud.
//
// The reference's IP-over-ATM is not RFC 1577 classical IP with ATMARP, and it is not LANE
// either: its IP interface adapts straight onto AAL5 and resolves the next hop to a configured
// PVC, SVC or PVX, with address resolution supplied by an example model reading a static table.
// LANE is a separate suite. So this is what we model: an IP interface whose lower layer is ATM,
// handing datagrams down to an AAL5 entity that maps the chosen next hop to a VC from a static
// table. See sim/docs/atm.md section 11.
//
// The IP module and its test harness are used exactly as they are, which is the point: no part
// of `ip` was changed to make this work.
#include <algorithm>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "ipnet.hpp"
#include "netlab/atm/builder.hpp"
#include "netlab/ip/stats.hpp"

using namespace netlab;
using namespace netlab::atm;
using namespace netlab::ip;
using namespace netlab::ip::testing;
using Catch::Matchers::WithinAbs;

namespace {

// Two IP hosts on one subnet, each attached to an ATM switch by an OC-3 line, with a PVC in
// each direction. 10.0.1.2 <-> sw <-> 10.0.1.3.
struct IpOverAtm {
    Topology topo;
    AtmBuilder b;
    SwitchNode sw;
    HostNode a, c;
    SimTime link_delay = SimTime::from_us(50);

    explicit IpOverAtm(std::uint32_t mtu = 1500, std::uint32_t switch_buffer = 1000,
                       bool strict_mapping = false, bool wrong_next_hop = false)
        : topo(), b(topo.net()) {
        clear_atm_setups();
        topo.add("A", host({iface("10.0.1.2", "255.255.255.0", mtu, LowerLayer::Atm)}));
        topo.add("C", host({iface("10.0.1.3", "255.255.255.0", mtu, LowerLayer::Atm)}));

        SwitchOptions so;
        so.rate_bps = kRateOc3;
        so.buffer_cells = switch_buffer;
        sw = b.add_switch("sw", 2, so);

        HostOptions ho;
        ho.rate_bps = kRateOc3;
        ho.buffer_cells = 10000;
        ho.thresholds.efci = 1.0;
        ho.thresholds.clp0_epd = 1.1;
        ho.thresholds.clp1_epd = 1.1;
        ho.thresholds.clp0_ppd = 1.1;
        ho.thresholds.clp1_ppd = 1.1;
        a = b.attach_host(topo.node("A").node, ho);
        c = b.attach_host(topo.node("C").node, ho);
        REQUIRE(b.connect(a.port, sw.ports[0], link_delay));
        REQUIRE(b.connect(c.port, sw.ports[1], link_delay));

        // A -> C on 1/100, translated to 2/200 towards C; C -> A on 3/300 -> 4/400.
        PvcHop ac;
        ac.sw = &sw;
        ac.in_port = 0;
        ac.out_port = 1;
        ac.in_vpi = 1;
        ac.in_vci = 100;
        ac.out_vpi = 2;
        ac.out_vci = 200;
        PvcHop ca = ac;
        ca.in_port = 1;
        ca.out_port = 0;
        ca.in_vpi = 3;
        ca.in_vci = 300;
        ca.out_vpi = 4;
        ca.out_vci = 400;
        REQUIRE(b.add_pvc(a, c, {ac}, ServiceCategory::NrtVbr));
        REQUIRE(b.add_pvc(c, a, {ca}, ServiceCategory::NrtVbr));
        // The next hop each PVC serves: a static mapping, as the reference's example model has.
        const std::string a_hop = wrong_next_hop ? "10.0.1.9" : "10.0.1.3";
        REQUIRE(b.set_host_connection_next_hop(a, 0, *netaddr::Ipv4Address::parse(a_hop)));
        REQUIRE(b.set_host_connection_next_hop(c, 0, *netaddr::Ipv4Address::parse("10.0.1.2")));
        b.set_host_strict_mapping(a, strict_mapping);
        b.set_host_strict_mapping(c, strict_mapping);
        b.commit();

        // IP interface 0 of each node hands datagrams to its AAL5 entity and takes them back.
        // The ip module's interface k uses stream index k + 1; the AAL5 entity's higher layer
        // is stream 0 in both directions.
        wire("A", a);
        wire("C", c);
    }

    void wire(const std::string& name, const HostNode& h) {
        process::Network& net = topo.net();
        const process::ObjId ip_mod = topo.node(name).ip;
        auto down = net.add_stream(ip_mod, h.module,
                                   process::StreamAttrs{1, h.higher_in_strm, SimTime{},
                                                        process::IntrptMethod::Scheduled});
        auto up = net.add_stream(h.module, ip_mod,
                                 process::StreamAttrs{h.higher_out_strm, 1, SimTime{},
                                                      process::IntrptMethod::Scheduled});
        REQUIRE(down);
        REQUIRE(up);
        net.set_attr(*down, "ip addr index", process::AttrValue{static_cast<std::int64_t>(0)});
        net.set_attr(*up, "ip addr index dest", process::AttrValue{static_cast<std::int64_t>(0)});
    }

    const AtmUniProcess* aal(const HostNode& h) { return uni_process_of(topo.net(), h.module); }
    const AtmSwitchProcess* fabric() { return switch_process_of(topo.net(), sw.module); }
};

}  // namespace

TEST_CASE("an IP datagram crosses an ATM cloud as AAL5 cells and arrives intact") {
    IpOverAtm f;
    SendSpec s;
    s.at = 1.0;
    s.dest = "10.0.1.3";
    s.payload_bits = 8000;  // 1000 octets of payload
    f.topo.node("A").hooks->sends = {s};
    REQUIRE(f.topo.run(SimTime::from_seconds(2.0)));

    // The datagram arrived once, whole, with the right addresses.
    const std::vector<Rx>& got = f.topo.node("C").hooks->rx;
    REQUIRE(got.size() == 1);
    CHECK(got[0].src == *netaddr::Ipv4Address::parse("10.0.1.2"));
    CHECK(got[0].dest == *netaddr::Ipv4Address::parse("10.0.1.3"));
    CHECK(got[0].bits == 8000);  // the harness records the payload the transport handed down
    CHECK(got[0].incoming_iface == 0);

    // The cell arithmetic: 1020 octets of datagram, +8 for the CPCS-PDU trailer = 1028, padded
    // to 1056 = 22 cells. Hand-computed, and the AAL agrees.
    const Aal5Sizing z = aal5_sizing(1020);
    CHECK(z.pdu_octets == 1056);
    CHECK(z.pad_octets == 28);
    CHECK(z.cells == 22);

    const AtmUniProcess* sender = f.aal(f.a);
    const AtmUniProcess* receiver = f.aal(f.c);
    REQUIRE(sender != nullptr);
    REQUIRE(receiver != nullptr);
    CHECK(sender->sdus_sent() == 1);
    CHECK(sender->cells_sent() == 22);
    CHECK(receiver->cells_received() == 22);
    CHECK(receiver->sdus_delivered() == 1);
    CHECK(receiver->reassembly_errors() == 0);

    // The switch translated 1/100 to 2/200 and charged 424 bits a cell in both directions.
    const AtmSwitchProcess* sw = f.fabric();
    REQUIRE(sw != nullptr);
    CHECK(sw->fabric().counters(0).cells_rcvd == 22);
    CHECK(sw->fabric().counters(0).bits_rcvd == 22 * kCellBits);
    CHECK(sw->fabric().counters(1).cells_sent == 22);
    CHECK(sw->fabric().counters(1).cells_dropped == 0);
    CHECK(sw->fabric().counters(0).unknown_vc == 0);

    // End-to-end delay: 22 cells clocked out of A's line, then the last cell crosses the
    // switch. The last cell leaves A at t + 22 * tx, reaches the switch at + 50 us, leaves the
    // switch at + tx and reaches C at + 50 us.
    const double tx = static_cast<double>(kCellBits) / kRateOc3;
    const double expected = 23 * tx + 2 * 50e-6;
    CHECK_THAT((got[0].time - SimTime::from_seconds(1.0)).seconds(), WithinAbs(expected, 5e-9));
}

TEST_CASE("IP over ATM carries traffic both ways on separate PVCs") {
    IpOverAtm f;
    SendSpec to_c;
    to_c.at = 1.0;
    to_c.dest = "10.0.1.3";
    to_c.payload_bits = 1000;
    to_c.count = 5;
    to_c.interval = 0.01;
    SendSpec to_a;
    to_a.at = 1.5;
    to_a.dest = "10.0.1.2";
    to_a.payload_bits = 2000;
    to_a.count = 3;
    to_a.interval = 0.01;
    f.topo.node("A").hooks->sends = {to_c};
    f.topo.node("C").hooks->sends = {to_a};
    REQUIRE(f.topo.run(SimTime::from_seconds(3.0)));

    CHECK(f.topo.node("C").hooks->rx.size() == 5);
    CHECK(f.topo.node("A").hooks->rx.size() == 3);

    // 1000 bits of payload = 125 octets + 20 of header = 145, +8 = 153 -> 192 -> 4 cells.
    CHECK(aal5_sizing(145).cells == 4);
    // 2000 bits = 250 + 20 = 270, +8 = 278 -> 288 -> 6 cells.
    CHECK(aal5_sizing(270).cells == 6);
    CHECK(f.aal(f.a)->cells_sent() == 5 * 4);
    CHECK(f.aal(f.c)->cells_sent() == 3 * 6);
    CHECK(f.aal(f.c)->sdus_delivered() == 5);
    CHECK(f.aal(f.a)->sdus_delivered() == 3);

    // Each direction used its own VPI/VCI pair, so neither switch port saw the other's cells.
    const AtmSwitchProcess* sw = f.fabric();
    CHECK(sw->fabric().counters(0).cells_rcvd == 5 * 4);
    CHECK(sw->fabric().counters(1).cells_rcvd == 3 * 6);
    CHECK(sw->fabric().counters(1).cells_sent == 5 * 4);
    CHECK(sw->fabric().counters(0).cells_sent == 3 * 6);
}

TEST_CASE("an IP datagram larger than the interface MTU is fragmented before the AAL sees it") {
    // Each fragment becomes its own CPCS-PDU, so the cell count is the sum over fragments and
    // not what the unfragmented datagram would have cost. Getting this wrong is an easy way to
    // under-count cells on an ATM link.
    IpOverAtm f(576);
    SendSpec s;
    s.at = 1.0;
    s.dest = "10.0.1.3";
    s.payload_bits = 8000;  // 1000 octets, MTU 576
    f.topo.node("A").hooks->sends = {s};
    REQUIRE(f.topo.run(SimTime::from_seconds(2.0)));

    const std::vector<Rx>& got = f.topo.node("C").hooks->rx;
    REQUIRE(got.size() == 1);  // IP reassembles before handing the datagram up
    CHECK(got[0].bits == 8000);

    // 1000 octets of payload at MTU 576 with a 20-octet header. A fragment's payload has to be
    // a multiple of 8 octets, so the first fragment carries 552 and the second the remaining
    // 448: datagrams of 572 and 468 octets.
    //   572 + 8 = 580 -> 624 = 13 cells;  468 + 8 = 476 -> 480 = 10 cells.
    // 23 cells in all, where the unfragmented datagram would have cost 22. Charging the
    // unfragmented figure is an easy way to under-count the load on an ATM link.
    CHECK(aal5_sizing(572).cells == 13);
    CHECK(aal5_sizing(468).cells == 10);
    const AtmUniProcess* sender = f.aal(f.a);
    INFO("fragments produced " << sender->sdus_sent() << " PDUs and " << sender->cells_sent() << " cells");
    CHECK(sender->sdus_sent() == 2);
    CHECK(sender->cells_sent() == 23);
    CHECK(f.aal(f.c)->sdus_delivered() == 2);
    CHECK(f.aal(f.c)->reassembly_errors() == 0);
    CHECK(aal5_sizing(1020).cells == 22);
}

TEST_CASE("a datagram whose next hop has no VC is dropped by the AAL, not sent on the wrong VC") {
    // The static next-hop table is the whole of address resolution here, so a next hop that is
    // not in it must not quietly ride someone else's PVC.
    IpOverAtm f(1500, 1000, /*strict_mapping=*/true, /*wrong_next_hop=*/true);
    SendSpec s;
    s.at = 1.0;
    s.dest = "10.0.1.3";
    s.payload_bits = 1000;
    f.topo.node("A").hooks->sends = {s};
    REQUIRE(f.topo.run(SimTime::from_seconds(2.0)));

    CHECK(f.topo.node("C").hooks->rx.empty());
    CHECK(f.aal(f.a)->sdus_unroutable() == 1);
    CHECK(f.aal(f.a)->sdus_sent() == 0);
    CHECK(f.aal(f.a)->cells_sent() == 0);
    // And no cell was offered to the switch on the other PVC.
    CHECK(f.fabric()->fabric().counters(0).cells_rcvd == 0);
}

TEST_CASE("without a strict mapping the single PVC of a point-to-point link is used anyway") {
    // The other half of the same decision: on a link with one PVC there is nothing to resolve,
    // and a scenario that never set a next hop still works.
    IpOverAtm f(1500, 1000, /*strict_mapping=*/false, /*wrong_next_hop=*/true);
    SendSpec s;
    s.at = 1.0;
    s.dest = "10.0.1.3";
    s.payload_bits = 1000;
    f.topo.node("A").hooks->sends = {s};
    REQUIRE(f.topo.run(SimTime::from_seconds(2.0)));
    CHECK(f.topo.node("C").hooks->rx.size() == 1);
    CHECK(f.aal(f.a)->sdus_unroutable() == 0);
}
