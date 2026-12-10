// The route table and the decision rules of sim/docs/spec-rip.md 8, 10.2 and 10.3, each as a
// pure function: the classful helpers, the RIPv1 mask selection, the metric clamp, the route
// preference order, the split-horizon modes and the auto-summary rewrite.
#include <catch2/catch_test_macros.hpp>

#include "netlab/rip/table.hpp"

using namespace netlab;
using namespace netlab::rip;
using netaddr::Ipv4Address;
using netaddr::Ipv4Prefix;

namespace {
Ipv4Address a4(std::string_view s) { return *Ipv4Address::parse(s); }

ip::Iface iface(std::string_view addr, unsigned len, std::vector<std::pair<std::string, unsigned>> secondary = {}) {
    ip::Iface f;
    f.name = "IF0";
    f.primary.addr = a4(addr);
    f.primary.prefix = Ipv4Prefix{a4(addr), len};
    f.has_address = true;
    for (const auto& [a, l] : secondary) {
        f.secondary.push_back(ip::AddressRange{a4(a), Ipv4Prefix{a4(a), l}});
    }
    return f;
}

RteEntry learned(std::string_view dest, unsigned len, std::string_view hop, int metric, std::int32_t iface_index) {
    RteEntry e;
    e.dest_net_addr = a4(dest);
    e.dest_net_smask = Ipv4Prefix{a4(dest), len}.mask();
    e.next_addr = a4(hop);
    e.metric = metric;
    e.intf_rcvd = iface_index;
    e.route_tag = RIPC_VAL_TAG;
    return e;
}

RteEntry redistributed(std::string_view dest, unsigned len, int metric) {
    RteEntry e = learned(dest, len, "254.254.254.254", metric, -1);
    return e;
}
}  // namespace

TEST_CASE("the classful helpers mask with the destination's own natural mask") {
    CHECK(classful_default_mask(a4("10.1.2.3")) == a4("255.0.0.0"));
    CHECK(classful_default_mask(a4("172.16.5.1")) == a4("255.255.0.0"));
    CHECK(classful_default_mask(a4("192.168.9.1")) == a4("255.255.255.0"));
    CHECK(rip_net_address(a4("10.1.2.3")) == a4("10.0.0.0"));
    CHECK(rip_net_address(a4("172.16.5.1")) == a4("172.16.0.0"));
    CHECK(rip_net_address(a4("192.168.9.7")) == a4("192.168.9.0"));
}

TEST_CASE("acceptance 43: rip_smask_select is the classic RIPv1 rule") {
    const ip::Iface f = iface("10.1.1.1", 24);
    // A subnet of the interface's own major network inherits the interface's mask.
    CHECK(rip_smask_select(&f, a4("10.1.2.0")) == a4("255.255.255.0"));
    // Anything else gets its natural class mask.
    CHECK(rip_smask_select(&f, a4("172.16.5.0")) == a4("255.255.0.0"));
    // A secondary range in another major network contributes its own mask.
    const ip::Iface g = iface("10.1.1.1", 24, {{"192.168.9.1", 26}});
    CHECK(rip_smask_select(&g, a4("192.168.9.64")) == a4("255.255.255.192"));
    // No interface at all: the classful default mask of the destination (the nil branch the
    // reference's redistributed-route case always takes, spec 18.12d).
    CHECK(rip_smask_select(nullptr, a4("10.1.2.0")) == a4("255.0.0.0"));
}

TEST_CASE("the metric is the sum clamped at 16, which is also infinity") {
    CHECK(rip_metric_add(0, 1) == 1);
    CHECK(rip_metric_add(14, 1) == 15);
    CHECK(rip_metric_add(15, 1) == 16);
    CHECK(rip_metric_add(15, 3) == 16);
    CHECK(rip_metric_add(16, 1) == 16);
    CHECK(rip_metric_add(1, 0) == 1);  // a loopback's cost is 0
}

TEST_CASE("a route is directly connected, redistributed or neither") {
    const RteEntry connected = learned("10.0.2.0", 24, "10.0.2.1", 0, 1);
    CHECK(rte_entry_is_directly_connected(connected));
    CHECK_FALSE(rte_entry_is_redistributed(connected));
    const RteEntry via = learned("10.0.3.0", 24, "10.0.2.2", 1, 1);
    CHECK_FALSE(rte_entry_is_directly_connected(via));
    CHECK_FALSE(rte_entry_is_redistributed(via));
    const RteEntry ext = redistributed("192.168.7.0", 24, 5);
    CHECK(rte_entry_is_redistributed(ext));
    // A redistributed route whose metric reaches 16 stops counting as redistributed, which is
    // what lets the withdrawal path age it like an ordinary dying route (spec 8.5).
    const RteEntry dead = redistributed("192.168.7.0", 24, 16);
    CHECK_FALSE(rte_entry_is_redistributed(dead));
}

TEST_CASE("acceptance 54 and 8.4: the preference order between candidate entries") {
    const RteEntry connected = learned("10.0.2.0", 24, "10.0.2.1", 0, 1);
    const RteEntry ext = redistributed("10.0.2.0", 24, 5);
    const RteEntry near = learned("10.0.2.0", 24, "10.0.9.9", 2, 2);
    const RteEntry far = learned("10.0.2.0", 24, "10.0.9.9", 4, 2);
    const RteEntry unreachable = learned("10.0.2.0", 24, "10.0.9.9", 16, 2);

    CHECK_FALSE(new_rte_entry_is_better(&connected, nullptr));   // no candidate
    CHECK(new_rte_entry_is_better(nullptr, &ext));               // no existing route
    CHECK_FALSE(new_rte_entry_is_better(&connected, &ext));      // connected beats everything
    CHECK(new_rte_entry_is_better(&ext, &connected));            // ... including a redistribution
    CHECK(new_rte_entry_is_better(&near, &ext));                 // a redistribution beats a neighbour
    CHECK_FALSE(new_rte_entry_is_better(&ext, &near));
    CHECK(new_rte_entry_is_better(&far, &near));                 // two neighbours: the lower metric
    CHECK_FALSE(new_rte_entry_is_better(&near, &far));
    CHECK(new_rte_entry_is_better(&unreachable, &near));
    CHECK_FALSE(new_rte_entry_is_better(&near, &unreachable));
}

TEST_CASE("acceptance 29-31: the three advertisement modes") {
    // The connected route of the outgoing interface itself satisfies the back-the-way-it-came
    // test, because its next hop is the interface's own address.
    const RteEntry own = learned("10.0.2.0", 24, "10.0.2.1", 0, 1);
    const RteEntry other = learned("10.0.1.0", 24, "10.0.1.1", 0, 0);
    const RteEntry via = learned("10.0.3.0", 24, "10.0.2.2", 1, 1);

    CHECK(advertise_decision(AdvertiseMode::Actual, own, 1) == AdvertiseAction::Emit);
    CHECK(advertise_decision(AdvertiseMode::Actual, via, 1) == AdvertiseAction::Emit);
    CHECK(advertise_decision(AdvertiseMode::SplitHorizon, own, 1) == AdvertiseAction::Suppress);
    CHECK(advertise_decision(AdvertiseMode::SplitHorizon, via, 1) == AdvertiseAction::Suppress);
    CHECK(advertise_decision(AdvertiseMode::SplitHorizon, other, 1) == AdvertiseAction::Emit);
    CHECK(advertise_decision(AdvertiseMode::SplitHorizonWithPoisonReverse, own, 1) == AdvertiseAction::Poison);
    CHECK(advertise_decision(AdvertiseMode::SplitHorizonWithPoisonReverse, via, 1) == AdvertiseAction::Poison);
    CHECK(advertise_decision(AdvertiseMode::SplitHorizonWithPoisonReverse, other, 1) == AdvertiseAction::Emit);
    // A redistributed route has interface index -1, so no interface can ever suppress or poison
    // it (spec 12.2).
    const RteEntry ext = redistributed("192.168.7.0", 24, 5);
    for (std::int32_t k = 0; k < 4; ++k) {
        CHECK(advertise_decision(AdvertiseMode::SplitHorizonWithPoisonReverse, ext, k) == AdvertiseAction::Emit);
    }
}

TEST_CASE("acceptance 40-42: the auto-summary rewrite of one entry slot") {
    const RteEntry e = learned("10.1.1.0", 24, "10.9.9.9", 2, 1);
    ip::AddressRange out{a4("192.168.5.1"), Ipv4Prefix{a4("192.168.5.1"), 24}};
    SlotInput in;
    in.entry = &e;
    in.out_range = out;

    SECTION("40: crossing a major-network boundary with Auto Summary enabled summarises") {
        in.send_version = VersionMode::RIPv2;
        in.update_version = 2;
        in.auto_summary = true;
        in.metric = 2;
        const RteUpdate u = build_slot(in);
        CHECK(u.dest_net_addr == a4("10.0.0.0"));
        CHECK(u.dest_net_smask == a4("255.0.0.0"));
        CHECK(u.metric == 2);
        CHECK(u.update_version == 2);
    }
    SECTION("41: Auto Summary disabled on a pure RIPv2 interface advertises the real prefix") {
        in.send_version = VersionMode::RIPv2;
        in.update_version = 2;
        in.auto_summary = false;
        const RteUpdate u = build_slot(in);
        CHECK(u.dest_net_addr == a4("10.1.1.0"));
        CHECK(u.dest_net_smask == a4("255.255.255.0"));
    }
    SECTION("42: Auto Summary disabled with Version1&2 still summarises") {
        in.send_version = VersionMode::RIPv1_2;
        in.update_version = 2;
        in.auto_summary = false;
        const RteUpdate u = build_slot(in);
        CHECK(u.dest_net_addr == a4("10.0.0.0"));
        CHECK(u.dest_net_smask == a4("255.0.0.0"));
    }
    SECTION("a RIPv1 update carries mask 0.0.0.0 even when it summarises") {
        in.send_version = VersionMode::RIPv1;
        in.update_version = 1;
        in.auto_summary = true;
        const RteUpdate u = build_slot(in);
        CHECK(u.dest_net_addr == a4("10.0.0.0"));
        CHECK(u.dest_net_smask == Ipv4Address{});
    }
    SECTION("inside the same major network the real prefix travels") {
        ip::AddressRange same{a4("10.1.2.1"), Ipv4Prefix{a4("10.1.2.1"), 24}};
        in.out_range = same;
        in.send_version = VersionMode::RIPv2;
        in.update_version = 2;
        in.auto_summary = true;
        const RteUpdate u = build_slot(in);
        CHECK(u.dest_net_addr == a4("10.1.1.0"));
        CHECK(u.dest_net_smask == a4("255.255.255.0"));
    }
}

TEST_CASE("spec 10.3: the next hop travels only in a RIPv2 update and only inside the range") {
    const RteEntry inside = learned("10.0.3.0", 24, "10.0.2.9", 1, 1);
    ip::AddressRange out{a4("10.0.2.1"), Ipv4Prefix{a4("10.0.2.1"), 24}};
    SlotInput in;
    in.entry = &inside;
    in.out_range = out;
    in.send_version = VersionMode::RIPv2;
    in.update_version = 2;
    in.metric = 1;
    CHECK(build_slot(in).next_hop == a4("10.0.2.9"));
    in.update_version = 1;
    in.send_version = VersionMode::RIPv1;
    CHECK(build_slot(in).next_hop == ipc_addr_invalid());
    const RteEntry outside = learned("10.0.3.0", 24, "10.9.9.9", 1, 1);
    in.entry = &outside;
    in.update_version = 2;
    in.send_version = VersionMode::RIPv2;
    CHECK(build_slot(in).next_hop == ipc_addr_invalid());
}

TEST_CASE("the table holds one entry per prefix and iterates in prefix order") {
    RipRouteTable t{120};
    (void)t.insert(learned("10.0.3.0", 24, "10.0.2.2", 1, 1));
    (void)t.insert(learned("10.0.1.0", 24, "10.0.1.1", 0, 0));
    (void)t.insert(learned("10.0.2.0", 24, "10.0.2.1", 0, 1));
    CHECK(t.size() == 3);
    const auto entries = t.entries();
    REQUIRE(entries.size() == 3);
    CHECK(entries[0]->dest_net_addr == a4("10.0.1.0"));
    CHECK(entries[1]->dest_net_addr == a4("10.0.2.0"));
    CHECK(entries[2]->dest_net_addr == a4("10.0.3.0"));
    // Inserting the same prefix again replaces the entry rather than adding a second one.
    (void)t.insert(learned("10.0.3.0", 24, "10.9.9.9", 4, 2));
    CHECK(t.size() == 3);
    CHECK(t.find(*Ipv4Prefix::parse("10.0.3.0/24"))->metric == 4);
    CHECK(t.erase(*Ipv4Prefix::parse("10.0.3.0/24")));
    CHECK(t.size() == 2);
}

TEST_CASE("acceptance 44: a RIPv1 router looks up by longest prefix, a RIPv2 router exactly") {
    RipRouteTable t{120};
    (void)t.insert(learned("10.0.0.0", 8, "10.0.9.9", 2, 1));
    // best_match (the lookup a RIPv1 router does) finds the covering prefix.
    const RteEntry* lpm = t.lookup(a4("10.1.2.0"), a4("255.255.255.0"), true);
    REQUIRE(lpm != nullptr);
    CHECK(lpm->dest_net_addr == a4("10.0.0.0"));
    // The exact lookup a RIPv2 router does finds nothing.
    CHECK(t.lookup(a4("10.1.2.0"), a4("255.255.255.0"), false) == nullptr);
    CHECK(t.lookup(a4("10.0.0.0"), a4("255.0.0.0"), false) != nullptr);
}
