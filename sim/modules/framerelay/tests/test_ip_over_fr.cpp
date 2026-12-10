// IP over Frame Relay, end to end: the existing `ip` module routes over a Frame Relay cloud.
//
// This file builds its IP nodes with the `ip` module's own test topology helper
// (`sim/modules/ip/tests/ipnet.hpp`, reached through an include path in this module's
// CMakeLists) rather than with a second copy of it, so the IP side of the test is the one the
// IP module itself is tested against: the real `ip_dispatch`, `ip_encap` and forwarding path,
// with a transport stub above `ip_encap`. The `udp` module's own header/port machinery is not
// in this path; section 10 of the module document says so.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>

#include "ipnet.hpp"
#include "netlab/framerelay/access.hpp"
#include "netlab/framerelay/builder.hpp"
#include "netlab/framerelay/fr_switch.hpp"

using namespace netlab::framerelay;
using netlab::SimTime;
namespace ipt = netlab::ip::testing;

namespace {

inline SimTime fsec(double s) { return SimTime::from_seconds(s); }

// r1 (10.0.0.1/24) --DLCI 16-- S --DLCI 100-- r2 (10.0.0.2/24)
//
// One subnet across one PVC, with a different DLCI on each link, so a datagram only arrives if
// the switch translated the DLCI. Each router's IP interface 0 declares `LowerLayer::FrameRelay`
// and its stream pair joins the IP module to the FR access module instead of to the far router.
struct IpOverFr {
    ipt::Topology topo;
    Builder b;
    netlab::process::ObjId fr1 = netlab::process::kInvalidObjId;
    netlab::process::ObjId fr2 = netlab::process::kInvalidObjId;
    netlab::process::ObjId sw = netlab::process::kInvalidObjId;

    IpOverFr(std::vector<ipt::SendSpec> r1_sends, std::vector<ipt::SendSpec> r2_sends = {},
             double cir = 1e9, double bc = 1e9, double be = 0,
             netlab::process::NetworkConfig cfg = {})
        : topo(cfg), b(topo.net()) {
        using netlab::ip::LowerLayer;
        auto& n1 = topo.add("r1", ipt::router({ipt::iface("10.0.0.1", "255.255.255.0", 1500,
                                                          LowerLayer::FrameRelay)}));
        auto& n2 = topo.add("r2", ipt::router({ipt::iface("10.0.0.2", "255.255.255.0", 1500,
                                                          LowerLayer::FrameRelay)}));
        n1.hooks->sends = std::move(r1_sends);
        n2.hooks->sends = std::move(r2_sends);

        AccessConfig c1;
        c1.pvcs = {[&] {
            AccessPvc p;
            p.dlci = 16;
            p.port = 0;
            p.rate = PvcRate{cir, bc, be};
            p.name = "r1 to r2";
            return p;
        }()};
        c1.default_rate_bps = kRateT1;
        AccessConfig c2 = c1;
        c2.pvcs[0].dlci = 100;
        c2.pvcs[0].name = "r2 to r1";

        fr1 = b.attach_access(n1.node, "fr", c1, 1);
        fr2 = b.attach_access(n2.node, "fr", c2, 1);

        SwitchConfig cs;
        cs.port_count = 2;
        cs.default_rate_bps = kRateT1;
        cs.table = {{0, 16, 1, 100}, {1, 100, 0, 16}};
        sw = b.add_switch("s", cs);

        // IP interface 0 <-> the access module's higher-layer stream. `ip addr index` is what
        // makes `ip_dispatch` treat the pair as interface 0's stream rather than as its
        // `ip_encap` neighbour.
        wire_iface(n1.ip, fr1, 0);
        wire_iface(n2.ip, fr2, 0);

        REQUIRE(b.link(fr1, 0, sw, 0, fsec(0.001)));
        REQUIRE(b.link(sw, 1, fr2, 0, fsec(0.001)));
    }

    void wire_iface(netlab::process::ObjId ip, netlab::process::ObjId fr, std::int32_t iface) {
        using namespace netlab::process;
        auto up = topo.net().add_stream(ip, fr, StreamAttrs{iface + 1, 0, SimTime{}, IntrptMethod::Scheduled});
        auto down = topo.net().add_stream(fr, ip, StreamAttrs{0, iface + 1, SimTime{}, IntrptMethod::Scheduled});
        REQUIRE(up.has_value());
        REQUIRE(down.has_value());
        topo.net().set_attr(*up, "ip addr index", AttrValue{static_cast<std::int64_t>(iface)});
        topo.net().set_attr(*down, "ip addr index", AttrValue{static_cast<std::int64_t>(iface)});
    }

    const FrAccess* access(netlab::process::ObjId fr) {
        const auto* m = topo.net().module(fr);
        if (m == nullptr) return nullptr;
        return dynamic_cast<const FrAccess*>(m->process(m->root()));
    }
    const FrSwitch* sw_proc() {
        const auto* m = topo.net().module(sw);
        if (m == nullptr) return nullptr;
        return dynamic_cast<const FrSwitch*>(m->process(m->root()));
    }
};

}  // namespace

TEST_CASE("an IP datagram crosses a Frame Relay cloud and is delivered", "[framerelay][ip]") {
    IpOverFr n({ipt::SendSpec{1.0, "10.0.0.2", "", 8000}});
    REQUIRE(n.topo.run(fsec(2.0)));
    CHECK(n.topo.net().errors().empty());

    const auto& rx = n.topo.node("r2").hooks->rx;
    REQUIRE(rx.size() == 1);
    CHECK(rx[0].src == netlab::netaddr::Ipv4Address::parse("10.0.0.1").value());
    CHECK(rx[0].dest == netlab::netaddr::Ipv4Address::parse("10.0.0.2").value());
    CHECK(rx[0].incoming_iface == 0);

    // The frame-relay layer saw exactly one frame in each place it should have.
    const FrAccess* a1 = n.access(n.fr1);
    const FrAccess* a2 = n.access(n.fr2);
    REQUIRE(a1 != nullptr);
    REQUIRE(a2 != nullptr);
    CHECK(a1->counters(0).frames_sent == 1);
    CHECK(a1->counters(0).frames_received == 0);
    CHECK(a2->counters(0).frames_received == 1);
    CHECK(a2->counters(0).frames_sent == 0);
    CHECK(a1->frames_without_pvc() == 0);
    CHECK(a2->frames_without_pvc() == 0);
    const FrSwitch* s = n.sw_proc();
    REQUIRE(s != nullptr);
    CHECK(s->counters().frames_in == 1);
    CHECK(s->counters().frames_out == 1);
    CHECK(s->counters().dropped_total() == 0);
}

TEST_CASE("the frame charges exactly 72 bits over the IP datagram", "[framerelay][ip]") {
    // The datagram is 8000 bits of transport payload plus IP's own 160-bit header; the frame
    // adds 72 and nothing else, which is visible both in the per-PVC Load and in the delay.
    IpOverFr n({ipt::SendSpec{1.0, "10.0.0.2", "", 8000}});
    REQUIRE(n.topo.run(fsec(2.0)));

    const auto* load = n.topo.net().local_stat(n.fr1, stat_name::kPvcLoadBits, 0);
    REQUIRE(load != nullptr);
    REQUIRE(load->size() == 1);
    const double frame_bits = (*load)[0].value;
    const auto* tput = n.topo.net().local_stat(n.fr2, stat_name::kPvcThroughputBits, 0);
    REQUIRE(tput != nullptr);
    REQUIRE(tput->size() == 1);
    CHECK((*tput)[0].value == frame_bits);  // nothing was added or removed in the cloud

    // Whatever IP's header costs, the frame is exactly 72 bits more than the datagram, and the
    // delivered payload is the transport PDU again.
    const auto& rx = n.topo.node("r2").hooks->rx;
    REQUIRE(rx.size() == 1);
    CHECK(rx[0].bits == 8000);
    CHECK(frame_bits == 8000 + 160 + 72);

    // Two hops at T1 plus two propagations of 1 ms. The routers charge no forwarding delay
    // (`router(...)` leaves the rate in efficiency mode), so this is the whole path.
    const double tx = frame_bits / kRateT1;
    const SimTime expect = fsec(1.0) + SimTime::from_seconds(tx) + fsec(0.001) +
                           SimTime::from_seconds(tx) + fsec(0.001);
    CHECK(rx[0].time == expect);
}

TEST_CASE("traffic flows both ways over the same PVC", "[framerelay][ip]") {
    IpOverFr n({ipt::SendSpec{1.0, "10.0.0.2", "", 4000, 0, netlab::ip::kTtlUnset, false,
                              netlab::ip::kIfaceInvalid, -1, 1024, 80, 5, 0.01}},
               {ipt::SendSpec{1.5, "10.0.0.1", "", 2000, 0, netlab::ip::kTtlUnset, false,
                              netlab::ip::kIfaceInvalid, -1, 1024, 80, 3, 0.01}});
    REQUIRE(n.topo.run(fsec(3.0)));
    CHECK(n.topo.net().errors().empty());
    CHECK(n.topo.node("r2").hooks->rx.size() == 5);
    CHECK(n.topo.node("r1").hooks->rx.size() == 3);
    CHECK(n.access(n.fr1)->counters(0).frames_sent == 5);
    CHECK(n.access(n.fr1)->counters(0).frames_received == 3);
    CHECK(n.access(n.fr2)->counters(0).frames_sent == 3);
    CHECK(n.access(n.fr2)->counters(0).frames_received == 5);
}

TEST_CASE("the PVC's CIR policing acts on IP traffic too", "[framerelay][ip]") {
    // CIR = 64 kbit/s, Bc = 8232 bits, Be = 0, so T = 0.128625 s and an interval holds exactly
    // two 4232-bit frames (4000 payload + 160 of IP + 72 of frame); the third does not fit.
    // Six datagrams 1 ms apart all land in the first interval.
    IpOverFr n({ipt::SendSpec{1.0, "10.0.0.2", "", 4000, 0, netlab::ip::kTtlUnset, false,
                              netlab::ip::kIfaceInvalid, -1, 1024, 80, 6, 0.001}},
               {}, 64'000, 8464, 0);
    REQUIRE(n.topo.run(fsec(2.0)));
    const FrAccess* a1 = n.access(n.fr1);
    REQUIRE(a1 != nullptr);
    const PolicerCounters& pc = a1->policer_counters(0);
    CHECK(pc.frames_offered == 6);
    CHECK(pc.frames_conforming == 2);
    CHECK(pc.frames_tagged == 0);
    CHECK(pc.frames_discarded == 4);
    // Only the conforming two were delivered to the far IP layer: the Frame Relay layer dropped
    // the rest, and IP never saw them again.
    CHECK(n.topo.node("r2").hooks->rx.size() == 2);
}

TEST_CASE("the access module tells the higher layer which PVC a datagram came from",
          "[framerelay][ip]") {
    // The `fr_ind` ICI the access module installs is what a higher layer would read to learn the
    // PVC, the DLCI and the three notification bits. IP ignores it, which is why the datagram
    // still arrives; the test checks the statistics that are written from the same values.
    IpOverFr n({ipt::SendSpec{1.0, "10.0.0.2", "", 1000}});
    REQUIRE(n.topo.run(fsec(2.0)));
    for (std::string_view name : {stat_name::kPvcFecnStatus, stat_name::kPvcBecnStatus, stat_name::kPvcDeStatus}) {
        const auto* s = n.topo.net().local_stat(n.fr2, name, 0);
        REQUIRE(s != nullptr);
        REQUIRE(s->size() == 1);
        CHECK((*s)[0].value == 0.0);
    }
    const auto* delay = n.topo.net().local_stat(n.fr2, stat_name::kPvcDelay, 0);
    REQUIRE(delay != nullptr);
    REQUIRE(delay->size() == 1);
    CHECK((*delay)[0].value > 0.0);
    // The global Frame Relay delay carries the same value, from the receiving FRAD.
    const auto global = n.topo.net().global_stat(stat_name::kDelay);
    REQUIRE(global.size() == 1);
    CHECK(global[0].value == (*delay)[0].value);
}
