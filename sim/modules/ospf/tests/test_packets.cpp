// Packet formats and the modelled sizes (spec-ospf.md section 7; acceptance tests 1-10).
#include <catch2/catch_test_macros.hpp>

#include "ospffix.hpp"

using namespace netlab::ospf;
using namespace netlab::ospf::testing;

namespace {

LsaHeader hdr(LsaType t, std::string_view lsid, std::string_view rid, std::int32_t seq, int age = 0) {
    LsaHeader h = lsa_header_create(t, a4(rid), a4(lsid), seq);
    h.age = age;
    return h;
}

}  // namespace

TEST_CASE("acceptance 1: a Hello with no neighbours is 352 bits") {
    std::uint64_t bits = 0;
    (void)in_process([&] {
        HelloFields f;
        f.hdr.router_id = a4("1.1.1.1");
        f.network_mask = a4("255.255.255.0");
        auto pk = build_hello(f);
        REQUIRE(pk.has_value());
        bits = pk->size_bits();
        (void)netlab::process::kp::op_pk_destroy(*pk);
    });
    CHECK(bits == 352);
    CHECK(hello_size_bits(0) == 352);
}

TEST_CASE("acceptance 2: a Hello grows by 32 bits per listed neighbour") {
    std::uint64_t bits = 0;
    std::size_t listed = 0;
    (void)in_process([&] {
        HelloFields f;
        f.hdr.router_id = a4("1.1.1.1");
        f.neighbors = {a4("2.2.2.2"), a4("3.3.3.3"), a4("4.4.4.4")};
        auto pk = build_hello(f);
        REQUIRE(pk.has_value());
        bits = pk->size_bits();
        auto back = parse_hello(*pk);
        REQUIRE(back.has_value());
        listed = back->neighbors.size();
        CHECK(back->neighbors[0] == a4("2.2.2.2"));
        CHECK(back->neighbors[2] == a4("4.4.4.4"));
        (void)netlab::process::kp::op_pk_destroy(*pk);
    });
    CHECK(bits == 352 + 3 * 32);
    CHECK(bits == 448);
    CHECK(listed == 3);
}

TEST_CASE("acceptance 3: an LS Request with 7 entries is 864 bits") {
    std::uint64_t bits = 0;
    (void)in_process([&] {
        LsRequestFields f;
        f.hdr.router_id = a4("1.1.1.1");
        for (int i = 0; i < 7; ++i) f.headers.push_back(hdr(LsaType::RouterLinks, "10.0.0.1", "2.2.2.2", i));
        auto pk = build_ls_request(f);
        REQUIRE(pk.has_value());
        bits = pk->size_bits();
        auto back = parse_ls_request(*pk);
        REQUIRE(back.has_value());
        CHECK(back->headers.size() == 7);
        CHECK(back->headers[3].sequence_num == 3);
        (void)netlab::process::kp::op_pk_destroy(*pk);
    });
    CHECK(bits == 192 + 7 * 96);
    CHECK(bits == 864);
}

TEST_CASE("acceptance 4: the LS Ack packet size and the MTU-accounting header size differ") {
    std::uint64_t bits = 0;
    (void)in_process([&] {
        LsAckFields f;
        f.hdr.router_id = a4("1.1.1.1");
        for (int i = 0; i < 5; ++i) f.headers.push_back(hdr(LsaType::NetworkLinks, "10.0.0.1", "2.2.2.2", i));
        auto pk = build_ls_ack(f);
        REQUIRE(pk.has_value());
        bits = pk->size_bits();
        (void)netlab::process::kp::op_pk_destroy(*pk);
    });
    // The packet's total size includes the 8-bit `type`.
    CHECK(bits == 192 + 5 * 160);
    CHECK(bits == 992);
    // The model's own "header size" for MTU arithmetic excludes it.
    CHECK(kLsAckHeaderBits == 184);
    CHECK(kLsAckHeaderBits + 5 * 160 == 984);
}

TEST_CASE("acceptance 5: an LS Update carrying one router-LSA with 3 links is 704 bits") {
    std::uint64_t bits = 0;
    std::uint64_t lsa_bits = 0;
    (void)in_process([&] {
        Lsa l;
        l.header = hdr(LsaType::RouterLinks, "1.1.1.1", "1.1.1.1", 0);
        for (int i = 0; i < 3; ++i) {
            RouterLink k;
            k.link_type = RouterLinkType::PointToPoint;
            k.link_cost = 10;
            l.router.links.push_back(k);
        }
        lsa_bits = l.size_bits();
        LsUpdateFields f;
        f.hdr.router_id = a4("1.1.1.1");
        f.lsas.push_back(l);
        auto pk = build_ls_update(f);
        REQUIRE(pk.has_value());
        bits = pk->size_bits();
        auto back = parse_ls_update(*pk);
        REQUIRE(back.has_value());
        CHECK(back->num_advertisements == 1);
        CHECK(back->lsas.size() == 1);
        CHECK(back->lsas[0].router.links.size() == 3);
        (void)netlab::process::kp::op_pk_destroy(*pk);
    });
    CHECK(lsa_bits == (4 + 3 * 12 + 20) * 8);
    CHECK(lsa_bits == 480);
    CHECK(bits == 8 + 32 + 184 + 480);
    CHECK(bits == 704);
}

TEST_CASE("acceptance 6: an LS Update carrying one network-LSA with 4 routers is 544 bits") {
    std::uint64_t bits = 0;
    (void)in_process([&] {
        Lsa l;
        l.header = hdr(LsaType::NetworkLinks, "10.0.0.1", "1.1.1.1", 0);
        l.network.network_mask = a4("255.255.255.0");
        l.network.router_list = {a4("1.1.1.1"), a4("2.2.2.2"), a4("3.3.3.3"), a4("4.4.4.4")};
        CHECK(l.size_bytes() == 40);
        LsUpdateFields f;
        f.lsas.push_back(l);
        auto pk = build_ls_update(f);
        REQUIRE(pk.has_value());
        bits = pk->size_bits();
        (void)netlab::process::kp::op_pk_destroy(*pk);
    });
    CHECK(bits == 8 + 32 + 184 + 320);
    CHECK(bits == 544);
}

TEST_CASE("acceptance 7: summary LSAs are always 28 bytes and externals always 36") {
    Lsa s3;
    s3.header.type = LsaType::NetworkSummaryLinks;
    s3.summary.network_mask = a4("255.255.0.0");
    s3.summary.network_cost = 12345;
    CHECK(s3.size_bytes() == 28);
    Lsa s4 = s3;
    s4.header.type = LsaType::AsbrSummaryLinks;
    CHECK(s4.size_bytes() == 28);
    Lsa e5;
    e5.header.type = LsaType::AsExternalLinks;
    e5.external.network_mask = a4("255.255.255.255");
    e5.external.type = ExternalMetricType::Type1;
    e5.external.forwarding_address = a4("10.1.2.3");
    CHECK(e5.size_bytes() == 36);
    e5.external.type = ExternalMetricType::Type2;
    e5.external.forwarding_address = Ipv4Address{};
    CHECK(e5.size_bytes() == 36);
}

TEST_CASE("acceptance 8: 123 LS-Request entries fit a 1500-byte MTU") {
    CHECK(max_lsr_headers(1500) == 123);
    CHECK((1500 * 8 - 192) / 96 == 123);
}

TEST_CASE("acceptance 9: 73 LS-Ack headers fit a 1500-byte MTU") {
    CHECK(max_lsack_headers(1500) == 73);
    CHECK((1500 * 8 - 184) / 160 == 73);
}

TEST_CASE("acceptance 10: 73 DD headers fit a 1500-byte MTU") {
    CHECK(max_dd_headers(1500) == 73);
    CHECK((1500 * 8 - 256) / 160 == 73);
}

TEST_CASE("every packet carries the common header and survives a round trip") {
    (void)in_process([&] {
        DbaseDescFields f;
        f.hdr.router_id = a4("9.9.9.9");
        f.hdr.area_id = a4("0.0.0.1");
        f.hdr.ospf_version = 2;
        f.options = 2;
        f.ims_bits = 7;
        f.sequence_number = 424242;
        f.headers.push_back(hdr(LsaType::AsExternalLinks, "0.0.0.0", "5.5.5.5", 17, 900));
        auto pk = build_dbase_desc(f);
        REQUIRE(pk.has_value());
        CHECK(pk->size_bits() == 256 + 160);
        CHECK(packet_type(*pk) == MsgType::DbaseDesc);
        auto h = packet_header(*pk);
        REQUIRE(h.has_value());
        CHECK(h->router_id == a4("9.9.9.9"));
        CHECK(h->area_id == a4("0.0.0.1"));
        auto back = parse_dbase_desc(*pk);
        REQUIRE(back.has_value());
        CHECK(back->options == 2);
        CHECK(back->ims_bits == 7);
        CHECK(back->sequence_number == 424242);
        REQUIRE(back->headers.size() == 1);
        CHECK(back->headers[0].type == LsaType::AsExternalLinks);
        CHECK(back->headers[0].router_id == a4("5.5.5.5"));
        CHECK(back->headers[0].age == 900);
        (void)netlab::process::kp::op_pk_destroy(*pk);
    });
}
