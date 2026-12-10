// Virtual links and the backbone-packet acceptance rule
// (spec-ospf.md sections 6.16 and 10.8; acceptance tests 59, 60, 62).
#include <memory>

#include <catch2/catch_test_macros.hpp>

#include "netlab/ospf/processes.hpp"
#include "ospffix.hpp"

using namespace netlab::ospf;
using namespace netlab::ospf::testing;

namespace {

// A router that is an ABR for the backbone and a transit area 1, with a virtual link configured
// through area 1 to the remote ABR 4.4.4.4.
struct VlinkFixture {
    OspfModuleData md;
    OspfRouter router;
    OspfArea* backbone = nullptr;
    OspfArea* transit = nullptr;
    OspfInterface* transit_intf = nullptr;
    OspfInterface* backbone_intf = nullptr;
    VirtualLink* vlink = nullptr;

    VlinkFixture() {
        router.module_data = &md;
        router.router_id = a4("2.2.2.2");
        router.ospf_active = true;
        router.spf_calc_delay = 5.0;
        router.spf_hold_time = 10.0;
        backbone = router.ensure_area(Ipv4Address{}, AreaType::Normal, 1);
        transit = router.ensure_area(a4("0.0.0.1"), AreaType::Normal, 1);
        backbone_intf = add_iface(*backbone, "10.0.0.2", 0, 10);
        transit_intf = add_iface(*transit, "10.0.1.2", 1, 10);
        add_neighbor(*transit_intf, "4.4.4.4", "10.0.1.4", NeighborState::Full);
    }

    OspfInterface* add_iface(OspfArea& area, const char* addr, std::int32_t index, int cost) {
        auto i = std::make_unique<OspfInterface>();
        i->router = &router;
        i->parent_area = &area;
        i->interface_address = a4(addr);
        i->interface_mask = a4("255.255.255.0");
        i->interface_type = InterfaceType::PtToPt;
        i->oper_state = InterfaceState::PtToPt;
        i->cost = cost;
        i->interface_num = index;
        OspfInterface* raw = i.get();
        router.interfaces.push_back(std::move(i));
        area.interfaces.push_back(raw);
        return raw;
    }

    OspfNeighbor* add_neighbor(OspfInterface& intf, const char* id, const char* addr, NeighborState st) {
        auto n = std::make_unique<OspfNeighbor>();
        n->interface = &intf;
        n->nbr_id = a4(id);
        n->ip_address = a4(addr);
        n->state = st;
        OspfNeighbor* raw = n.get();
        intf.neighbors.push_back(std::move(n));
        return raw;
    }

    // What `start_process` does for one configured `Virtual Links` row.
    void configure_vlink() {
        VirtualLinkConfig vc;
        vc.transit_area = a4("0.0.0.1");
        vc.neighbor_router_id = a4("4.4.4.4");
        router.cfg.virtual_links = {vc};
        auto vl = std::make_unique<VirtualLink>();
        vl->neighbor_router_id = vc.neighbor_router_id;
        vl->transit_area_id = vc.transit_area;
        vl->transit_area = transit;
        vl->cfg = vc;
        auto i = std::make_unique<OspfInterface>();
        i->router = &router;
        i->parent_area = backbone;
        i->interface_type = InterfaceType::VirtualLink;
        i->interface_num = -1;
        i->mtu = 1500;
        i->vlink = vl.get();
        vl->virtual_intf = i.get();
        OspfInterface* raw_intf = i.get();
        VirtualLink* raw_vl = vl.get();
        router.interfaces.push_back(std::move(i));
        router.vlinks.push_back(std::move(vl));
        backbone->interfaces.push_back(raw_intf);
        transit->virtual_links.push_back(raw_vl);
        vlink = raw_vl;
        REQUIRE(interface_process_create(*raw_intf, nullptr, 1e8));
    }

    // The remote ABR's router-LSA in the transit area, plus our own.
    void install_transit_lsdb(int cost) {
        std::vector<LsaRef> flood;
        (void)area_router_links_lsa_originate(*transit, flood, true);
        (void)area_router_links_lsa_originate(*backbone, flood, true);
        auto lsa = std::make_shared<Lsa>();
        lsa->header = lsa_header_create(LsaType::RouterLinks, a4("4.4.4.4"), a4("4.4.4.4"),
                                        router.next_lsa_seq());
        lsa->router.router_options |= router_lsa_flag::kAbr;
        RouterLink back;
        back.link_id = a4("2.2.2.2");
        back.link_data = a4("10.0.1.4");
        back.link_type = RouterLinkType::PointToPoint;
        back.link_cost = cost;
        lsa->router.links.push_back(back);
        lsa_install(*transit, lsa);
    }
};

}  // namespace

TEST_CASE("acceptance 59: a virtual link comes up when its remote ABR appears in the SPF") {
    auto fx = std::make_shared<VlinkFixture>();
    ScheduledProcess::Script script;
    script.emplace_back(1.0, [fx] {
        fx->configure_vlink();
        // Before any SPF the virtual interface sits in Down and the link is not up.
        CHECK(fx->vlink->virtual_intf->oper_state == InterfaceState::Down);
        CHECK(!fx->vlink->virtual_interface_up);
        CHECK(!virtual_link_endpoint_check(*fx->transit));
    });
    script.emplace_back(2.0, [fx] {
        fx->install_transit_lsdb(10);
        fx->router.table.dirty_flag = true;
        routing_table_calc(fx->router);
        // The ABR entry exists, so the virtual interface was invoked with Intf_Up.
        const RteEntry* abr =
            fx->router.table.find(netlab::netaddr::Ipv4Prefix{a4("4.4.4.4"), 32}, RouteDestType::Abr);
        REQUIRE(abr != nullptr);
        CHECK(abr->cost == 10);
        OspfInterface& vi = *fx->vlink->virtual_intf;
        CHECK(vi.oper_state == InterfaceState::PtToPt);
        CHECK(fx->vlink->virtual_interface_up);
        // The virtual interface's cost is the intra-area path cost to the remote ABR.
        CHECK(vi.cost == 10);
        // A neighbour was created for the remote endpoint, at the first path's next hop.
        REQUIRE(vi.neighbors.size() == 1);
        CHECK(vi.neighbors.front()->nbr_id == a4("4.4.4.4"));
        CHECK(vi.neighbors.front()->ip_address == a4("10.0.1.4"));
    });
    (void)in_process_at(std::move(script), 5.0);
}

TEST_CASE("acceptance 60: the V bit appears once the virtual neighbour is Full") {
    auto fx = std::make_shared<VlinkFixture>();
    ScheduledProcess::Script script;
    script.emplace_back(1.0, [fx] {
        fx->configure_vlink();
        fx->install_transit_lsdb(10);
        fx->router.table.dirty_flag = true;
        routing_table_calc(fx->router);
        OspfInterface& vi = *fx->vlink->virtual_intf;
        REQUIRE(vi.neighbors.size() == 1);
        // The neighbour is not Full yet, so no V bit anywhere.
        CHECK(!virtual_link_endpoint_check(*fx->transit));
        const LsaRef before = area_router_links_lsa_create(*fx->transit, true);
        REQUIRE(before);
        CHECK((before->router.router_options & router_lsa_flag::kVirtualEndpoint) == 0);
        // Once it is Full the transit area's router-LSA carries the V bit ...
        vi.neighbors.front()->state = NeighborState::Full;
        CHECK(virtual_link_endpoint_check(*fx->transit));
        const LsaRef after = area_router_links_lsa_create(*fx->transit, true);
        REQUIRE(after);
        CHECK((after->router.router_options & router_lsa_flag::kVirtualEndpoint) != 0);
        // ... and the backbone's router-LSA carries the virtual link as a type-4 entry.
        const LsaRef backbone_lsa = area_router_links_lsa_create(*fx->backbone, true);
        REQUIRE(backbone_lsa);
        const RouterLink* vl_entry = nullptr;
        for (const RouterLink& k : backbone_lsa->router.links) {
            if (k.link_type == RouterLinkType::VirtualLink) vl_entry = &k;
        }
        REQUIRE(vl_entry != nullptr);
        CHECK(vl_entry->link_id == a4("4.4.4.4"));
        CHECK(vl_entry->link_cost == 10);
    });
    (void)in_process_at(std::move(script), 5.0);
}

TEST_CASE("acceptance 61: a virtual interface's Hello timer has no jitter at all") {
    auto fx = std::make_shared<VlinkFixture>();
    fx->md.setup.record_history = true;
    fx->md.sim_efficiency = false;  // let the timer run to the end of the run
    ScheduledProcess::Script script;
    script.emplace_back(1.0, [fx] {
        fx->configure_vlink();
        fx->install_transit_lsdb(10);
        fx->router.table.dirty_flag = true;
        routing_table_calc(fx->router);
        REQUIRE(fx->vlink->virtual_interface_up);
    });
    (void)in_process_at(std::move(script), 1200.0);
    const OspfInterface& vi = *fx->vlink->virtual_intf;
    // About 1200 / 10 Hellos, every one exactly HelloInterval after the previous: variance 0.
    CHECK(vi.hello_interval == 10.0);
    REQUIRE(vi.hello_times.size() > 100);
    for (std::size_t k = 1; k < vi.hello_times.size(); ++k) {
        CHECK((vi.hello_times[k] - vi.hello_times[k - 1]).seconds() == vi.hello_interval);
    }
}

TEST_CASE("simulation efficiency silences a virtual interface too") {
    auto fx = std::make_shared<VlinkFixture>();
    fx->md.setup.record_history = true;
    fx->md.sim_efficiency = true;
    fx->md.stop_time = 260.0;
    ScheduledProcess::Script script;
    script.emplace_back(1.0, [fx] {
        fx->configure_vlink();
        fx->install_transit_lsdb(10);
        fx->router.table.dirty_flag = true;
        routing_table_calc(fx->router);
    });
    (void)in_process_at(std::move(script), 600.0);
    const OspfInterface& vi = *fx->vlink->virtual_intf;
    REQUIRE(!vi.hello_times.empty());
    for (const netlab::SimTime t : vi.hello_times) CHECK(t.seconds() < 260.0);
    // The reschedule stops as soon as now + HelloInterval reaches the stop time.
    CHECK(vi.hello_times.back().seconds() <= 250.0);
}

TEST_CASE("acceptance 62: a backbone packet on a non-backbone interface needs two areas") {
    auto fx = std::make_shared<VlinkFixture>();
    ScheduledProcess::Script script;
    script.emplace_back(1.0, [fx] {
        fx->configure_vlink();
        PktHeader hdr;
        hdr.router_id = a4("4.4.4.4");
        hdr.area_id = Ipv4Address{};  // the backbone
        hdr.ospf_version = 2;
        // Arriving on the area-1 interface: accepted, and mapped onto the VIRTUAL interface.
        OspfInterface* got = rcvd_pkt_header_check(fx->router, hdr, a4("10.0.1.2"), a4("10.0.1.4"));
        REQUIRE(got != nullptr);
        CHECK(got == fx->vlink->virtual_intf);
        // An ordinary area-1 packet on the same interface maps onto the physical interface.
        hdr.area_id = a4("0.0.0.1");
        CHECK(rcvd_pkt_header_check(fx->router, hdr, a4("10.0.1.2"), a4("10.0.1.4")) == fx->transit_intf);
        // A third area nobody is in: rejected, with the header-mismatch log.
        const std::size_t before = fx->md.journal.count_log("ospfnl_pkt_header_mismatch");
        hdr.area_id = a4("0.0.0.9");
        CHECK(rcvd_pkt_header_check(fx->router, hdr, a4("10.0.1.2"), a4("10.0.1.4")) == nullptr);
        CHECK(fx->md.journal.count_log("ospfnl_pkt_header_mismatch") == before + 1);
        // A packet on an interface address we do not own: rejected with the same log.
        hdr.area_id = Ipv4Address{};
        CHECK(rcvd_pkt_header_check(fx->router, hdr, a4("192.168.9.9"), a4("10.0.1.4")) == nullptr);
        CHECK(fx->md.journal.count_log("ospfnl_pkt_header_mismatch") == before + 2);
        // A version mismatch is the one silent drop: no log entry.
        hdr.ospf_version = 3;
        hdr.area_id = a4("0.0.0.1");
        CHECK(rcvd_pkt_header_check(fx->router, hdr, a4("10.0.1.2"), a4("10.0.1.4")) == nullptr);
        CHECK(fx->md.journal.count_log("ospfnl_pkt_header_mismatch") == before + 2);
    });
    (void)in_process_at(std::move(script), 3.0);
}

TEST_CASE("acceptance 62: a router with one area rejects a backbone packet on it") {
    (void)in_process([] {
        OspfModuleData md;
        OspfRouter router;
        router.module_data = &md;
        router.router_id = a4("2.2.2.2");
        OspfArea* only = router.ensure_area(a4("0.0.0.1"), AreaType::Normal, 1);
        auto i = std::make_unique<OspfInterface>();
        i->router = &router;
        i->parent_area = only;
        i->interface_address = a4("10.0.1.2");
        i->interface_mask = a4("255.255.255.0");
        i->interface_num = 0;
        only->interfaces.push_back(i.get());
        router.interfaces.push_back(std::move(i));
        PktHeader hdr;
        hdr.router_id = a4("4.4.4.4");
        hdr.area_id = Ipv4Address{};
        hdr.ospf_version = 2;
        CHECK(rcvd_pkt_header_check(router, hdr, a4("10.0.1.2"), a4("10.0.1.4")) == nullptr);
        CHECK(md.journal.count_log("ospfnl_pkt_header_mismatch") == 1);
    });
}

TEST_CASE("an adjacency over a virtual link is always formed") {
    (void)in_process([] {
        OspfModuleData md;
        OspfRouter router;
        router.module_data = &md;
        router.router_id = a4("2.2.2.2");
        OspfArea* backbone = router.ensure_area(Ipv4Address{}, AreaType::Normal, 1);
        auto i = std::make_unique<OspfInterface>();
        i->router = &router;
        i->parent_area = backbone;
        i->interface_type = InterfaceType::VirtualLink;
        OspfInterface* raw = i.get();
        router.interfaces.push_back(std::move(i));
        auto n = std::make_unique<OspfNeighbor>();
        n->interface = raw;
        n->nbr_id = a4("4.4.4.4");
        n->state = NeighborState::Init;
        CHECK(neighbor_adj_eval(*n));
        raw->neighbors.push_back(std::move(n));
    });
}

TEST_CASE("the transit area's router-LSA is flooded out of the backbone, not the transit area") {
    // Spec 10.8: a virtual-link endpoint whose neighbour reaches Full re-originates both its own
    // area's router-LSA and the transit area's, but the reference model puts both into ONE list
    // and issues ONE flood, over the interfaces of the virtual interface's own area -- which for
    // a virtual interface is the backbone. The transit-area router-LSA therefore leaves through
    // the backbone's interfaces. Ours is not the RFC-correct scope; it is the reference's, and
    // the LSDB digests and per-area `LSA Origination Rate` samples of a capture depend on it.
    auto fx = std::make_shared<VlinkFixture>();
    ScheduledProcess::Script script;
    script.emplace_back(1.0, [fx] {
        fx->configure_vlink();
        fx->install_transit_lsdb(10);
        fx->router.table.dirty_flag = true;
        routing_table_calc(fx->router);
        OspfInterface& vi = *fx->vlink->virtual_intf;
        REQUIRE(vi.neighbors.size() == 1);
        // A neighbour on the backbone interface, so that the backbone flood has somewhere to go.
        OspfNeighbor* backbone_nbr = fx->add_neighbor(*fx->backbone_intf, "9.9.9.9", "10.0.0.9",
                                                      NeighborState::Full);
        OspfNeighbor* transit_nbr = fx->transit_intf->neighbors.front().get();
        for (OspfNeighbor* n : {backbone_nbr, transit_nbr}) {
            n->ls_transmit_list.clear();
        }

        (void)backbone_nbr;
        (void)transit_nbr;
    });
    script.emplace_back(20.0, [fx] {
        // Well past MinLSInterval, so the re-origination is not suppressed (spec 8.7).
        OspfInterface& vi = *fx->vlink->virtual_intf;
        OspfNeighbor* backbone_nbr = fx->backbone_intf->neighbors.front().get();
        OspfNeighbor* transit_nbr = fx->transit_intf->neighbors.front().get();
        backbone_nbr->ls_transmit_list.clear();
        transit_nbr->ls_transmit_list.clear();

        // The virtual neighbour reaches Full.
        OspfNeighbor& vnbr = *vi.neighbors.front();
        vnbr.state = NeighborState::ExStart;
        neighbor_state_change(vnbr, NeighborState::Full, NeighborEvent::LoadDone);

        auto carries = [](const OspfNeighbor& n, Ipv4Address area_lsid, LsaType t) {
            for (const LsaRef& l : n.ls_transmit_list) {
                if (l && l->header.type == t && l->header.link_state_id == area_lsid) return true;
            }
            return false;
        };
        // Both router-LSAs went out of the BACKBONE interface ...
        CHECK(carries(*backbone_nbr, a4("2.2.2.2"), LsaType::RouterLinks));
        // ... and nothing at all went out of the transit area's interface.
        CHECK(transit_nbr->ls_transmit_list.empty());
        // Both instances were re-originated, so both are in their own area's database.
        const std::vector<LsaRef>* t_list = fx->transit->list_for(LsaType::RouterLinks);
        REQUIRE(t_list != nullptr);
        std::size_t mine = 0;
        for (const LsaRef& l : *t_list) {
            if (l && l->header.router_id == a4("2.2.2.2")) ++mine;
        }
        CHECK(mine == 1);
        CHECK((*t_list)[0] != nullptr);
    });
    (void)in_process_at(std::move(script), 25.0);
}
