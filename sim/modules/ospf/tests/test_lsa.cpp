// LSA headers, bodies, the freshness comparison and the wire encoding
// (spec-ospf.md section 8; acceptance tests 40, 37).
#include <catch2/catch_test_macros.hpp>

#include "netlab/ospf/lsa.hpp"

using namespace netlab::ospf;
using netlab::netaddr::Ipv4Address;

namespace {

Ipv4Address a(std::string_view s) { return *Ipv4Address::parse(s); }

LsaHeader h(std::int32_t seq, int age) {
    LsaHeader x = lsa_header_create(LsaType::RouterLinks, a("1.1.1.1"), a("1.1.1.1"), seq);
    x.age = age;
    return x;
}

}  // namespace

TEST_CASE("a fresh header has age 0, checksum 0 and no retransmissions") {
    const LsaHeader x = lsa_header_create(LsaType::NetworkLinks, a("2.2.2.2"), a("10.0.0.1"), 42);
    CHECK(x.age == 0);
    CHECK(x.checksum == 0);
    CHECK(x.num_retrans == 0);
    CHECK(x.type == LsaType::NetworkLinks);
    CHECK(x.router_id == a("2.2.2.2"));
    CHECK(x.link_state_id == a("10.0.0.1"));
    CHECK(x.sequence_num == 42);
}

TEST_CASE("acceptance 40: the freshness comparison, five exact assertions") {
    // A higher sequence number wins regardless of age.
    CHECK(lsa_compare(h(5, 3000), h(4, 0)) == 1);
    CHECK(lsa_compare(h(4, 0), h(5, 3000)) == -1);
    // Equal sequence numbers: MaxAge wins.
    CHECK(lsa_compare(h(4, kMaxAge), h(4, 10)) == 1);
    CHECK(lsa_compare(h(4, 10), h(4, kMaxAge)) == -1);
    // 1000 s older than the other, i.e. more than MaxAgeDiff: the older one loses.
    CHECK(lsa_compare(h(4, 1100), h(4, 100)) == -1);
    CHECK(lsa_compare(h(4, 100), h(4, 1100)) == 1);
    // Exactly MaxAgeDiff apart, one less, and identical: all three are "the same instance".
    CHECK(lsa_compare(h(4, 1000), h(4, 100)) == 0);
    CHECK(lsa_compare(h(4, 999), h(4, 100)) == 0);
    CHECK(lsa_compare(h(4, 100), h(4, 100)) == 0);
}

TEST_CASE("the checksum is never consulted by the comparison") {
    LsaHeader x = h(4, 100);
    LsaHeader y = h(4, 100);
    x.checksum = 0x1234;
    y.checksum = 0xABCD;
    CHECK(lsa_compare(x, y) == 0);
}

TEST_CASE("identity is (type, link state id, advertising router)") {
    LsaHeader x = lsa_header_create(LsaType::RouterLinks, a("1.1.1.1"), a("1.1.1.1"), 1);
    LsaHeader y = lsa_header_create(LsaType::RouterLinks, a("1.1.1.1"), a("1.1.1.1"), 99);
    CHECK(x.same_lsa(y));
    y.type = LsaType::NetworkLinks;
    CHECK(!x.same_lsa(y));
    y = x;
    y.link_state_id = a("1.1.1.2");
    CHECK(!x.same_lsa(y));
    y = x;
    y.router_id = a("1.1.1.2");
    CHECK(!x.same_lsa(y));
}

TEST_CASE("modelled body sizes follow the per-type formulas") {
    Lsa r;
    r.header.type = LsaType::RouterLinks;
    CHECK(r.body_bytes() == 4);
    r.router.links.resize(5);
    CHECK(r.body_bytes() == 4 + 5 * 12);
    CHECK(r.size_bytes() == 84);

    Lsa n;
    n.header.type = LsaType::NetworkLinks;
    n.network.router_list.resize(3);
    CHECK(n.body_bytes() == 4 + 3 * 4);
    CHECK(n.size_bytes() == 36);
}

TEST_CASE("header encoding round-trips, including MaxAge and negative sequence numbers") {
    std::vector<LsaHeader> hs;
    hs.push_back(h(0, 0));
    hs.push_back(h(-7, kMaxAge));
    LsaHeader e = lsa_header_create(LsaType::AsExternalLinks, a("5.5.5.5"), a("0.0.0.0"), 2147483647);
    e.checksum = 0xBEEF;
    e.num_retrans = 9;
    hs.push_back(e);
    const auto bytes = encode_lsa_headers(hs);
    CHECK(bytes.size() == hs.size() * kEncodedHeaderBytes);
    const auto back = decode_lsa_headers(bytes);
    REQUIRE(back.has_value());
    REQUIRE(back->size() == 3);
    CHECK((*back)[1].sequence_num == -7);
    CHECK((*back)[1].age == kMaxAge);
    CHECK((*back)[2].checksum == 0xBEEF);
    CHECK((*back)[2].num_retrans == 9);
    CHECK((*back)[2].sequence_num == 2147483647);
    CHECK((*back)[2].type == LsaType::AsExternalLinks);
}

TEST_CASE("every LSA body round-trips through the encoding") {
    std::vector<Lsa> ls;
    {
        Lsa l;
        l.header = lsa_header_create(LsaType::RouterLinks, a("1.1.1.1"), a("1.1.1.1"), 1);
        l.router.router_options = router_lsa_flag::kAbr | router_lsa_flag::kAsbr;
        RouterLink k1{a("2.2.2.2"), a("10.0.0.1"), RouterLinkType::PointToPoint, 10, std::nullopt};
        RouterLink k2{a("10.0.0.0"), a("255.255.255.0"), RouterLinkType::StubNet, 10, std::nullopt};
        LsaMplsInfo m;
        m.link_bandwidth = 1.5e7;
        m.link_delay = 2.5e-5;
        m.link_name = "IF0";
        m.supported_resource_class = 3;
        m.iface_mpls_status = 1;
        RouterLink k3{a("10.0.1.1"), a("10.0.1.2"), RouterLinkType::TransitNet, 7, m};
        l.router.links = {k1, k2, k3};
        ls.push_back(l);
    }
    {
        Lsa l;
        l.header = lsa_header_create(LsaType::NetworkLinks, a("1.1.1.1"), a("10.0.0.1"), 2);
        l.network.network_mask = a("255.255.255.0");
        l.network.router_list = {a("2.2.2.2"), a("1.1.1.1")};
        ls.push_back(l);
    }
    {
        Lsa l;
        l.header = lsa_header_create(LsaType::NetworkSummaryLinks, a("1.1.1.1"), a("172.16.0.0"), 3);
        l.summary.network_mask = a("255.255.0.0");
        l.summary.network_cost = 25;
        ls.push_back(l);
    }
    {
        Lsa l;
        l.header = lsa_header_create(LsaType::AsExternalLinks, a("5.5.5.5"), a("192.168.0.0"), 4);
        l.external.network_mask = a("255.255.255.0");
        l.external.network_cost = 100;
        l.external.type = ExternalMetricType::Type1;
        l.external.forwarding_address = a("10.9.9.9");
        l.external.area_id = a("0.0.0.0");
        ls.push_back(l);
    }
    const auto bytes = encode_lsas(ls);
    const auto back = decode_lsas(bytes);
    REQUIRE(back.has_value());
    REQUIRE(back->size() == 4);
    CHECK((*back)[0].router.links.size() == 3);
    CHECK((*back)[0].router.links[2].mpls.has_value());
    CHECK((*back)[0].router.links[2].mpls->link_name == "IF0");
    CHECK((*back)[0].router.links[2].mpls->supported_resource_class == 3);
    CHECK(!(*back)[0].router.links[0].mpls.has_value());
    CHECK((*back)[0].router.router_options == (router_lsa_flag::kAbr | router_lsa_flag::kAsbr));
    CHECK((*back)[1].network.router_list.size() == 2);
    CHECK((*back)[1].network.router_list[1] == a("1.1.1.1"));
    CHECK((*back)[2].summary.network_cost == 25);
    CHECK((*back)[3].external.type == ExternalMetricType::Type1);
    CHECK((*back)[3].external.forwarding_address == a("10.9.9.9"));
    CHECK((*back)[3].external.network_cost == 100);
}

TEST_CASE("a truncated or invalid encoding is rejected rather than guessed") {
    auto bytes = encode_lsa_headers({h(1, 0)});
    bytes.pop_back();
    CHECK(!decode_lsa_headers(bytes).has_value());
    auto bad = encode_lsa_headers({h(1, 0)});
    bad[4] = static_cast<std::byte>(9);  // the type byte
    CHECK(!decode_lsa_headers(bad).has_value());
}

TEST_CASE("the router-LSA option accessors check the LSA type first") {
    Lsa l;
    l.header.type = LsaType::NetworkLinks;
    l.router.router_options = router_lsa_flag::kAbr | router_lsa_flag::kAsbr | router_lsa_flag::kVirtualEndpoint;
    CHECK(!lsa_router_abr(l));
    CHECK(!lsa_router_asbr(l));
    CHECK(!lsa_router_virtual_endpoint(l));
    l.header.type = LsaType::RouterLinks;
    CHECK(lsa_router_abr(l));
    CHECK(lsa_router_asbr(l));
    CHECK(lsa_router_virtual_endpoint(l));
}
