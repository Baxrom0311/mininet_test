// Packet format, codec and message sizes: sim/docs/spec-rip.md section 6 and acceptance tests
// 10, 11, 12 and 14.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <vector>

#include "netlab/packet/packet.hpp"
#include "netlab/rip/formats.hpp"
#include "netlab/rip/table.hpp"

using namespace netlab;
using namespace netlab::rip;
using netaddr::Ipv4Address;

namespace {
Ipv4Address a4(std::string_view s) { return *Ipv4Address::parse(s); }

RteUpdate entry(std::string_view dest, std::string_view mask, int metric, int version = 2,
                std::string_view hop = "254.254.254.254", int tag = 1) {
    RteUpdate u;
    u.dest_net_addr = a4(dest);
    u.dest_net_smask = a4(mask);
    u.next_hop = a4(hop);
    u.metric = metric;
    u.route_tag = tag;
    u.update_version = version;
    return u;
}
}  // namespace

TEST_CASE("rip_message2 has the reference fields and the per-entry version carrier") {
    const packet::FormatDef d = rip_message2();
    REQUIRE(d.name == "rip_message2");
    REQUIRE(d.fields.size() == 4);
    CHECK(d.fields[0].name == "command");
    CHECK(d.fields[0].bits == 8);
    CHECK(d.fields[1].name == "header");
    CHECK(d.fields[1].bits == 24);
    CHECK(d.fields[2].name == "routing information");
    CHECK(d.fields[2].bits == 0);  // variable: 20 bytes per entry
    CHECK(d.fields[3].name == "update version");
    CHECK(d.fields[3].bits == 0);  // a pseudo field: it adds nothing to the packet's size
}

TEST_CASE("one route entry costs exactly 20 bytes and round-trips") {
    RteUpdateSet set{entry("10.0.3.0", "255.255.255.0", 1), entry("10.1.0.0", "255.255.0.0", 16)};
    const packet::Bytes blob = encode_updates(set);
    REQUIRE(blob.size() == 2 * 20);
    const RteUpdateSet back = decode_updates(blob, 2, 2);
    REQUIRE(back.size() == 2);
    CHECK(back[0] == set[0]);
    CHECK(back[1] == set[1]);
}

TEST_CASE("the AFI of every entry is 2 and the metric is the last word") {
    const packet::Bytes blob = encode_updates({entry("192.168.1.0", "255.255.255.0", 5)});
    REQUIRE(blob.size() == 20);
    CHECK(static_cast<unsigned>(blob[0]) == 0);
    CHECK(static_cast<unsigned>(blob[1]) == 2);
    CHECK(static_cast<unsigned>(blob[19]) == 5);
    // bytes 4..7 are the address, 8..11 the mask
    CHECK(static_cast<unsigned>(blob[4]) == 192);
    CHECK(static_cast<unsigned>(blob[8]) == 255);
}

TEST_CASE("acceptance 10 and 11: the sizes of a response with n entries") {
    // 32 + 160n bits for the RIP packet; the receive path inverts the same arithmetic.
    for (std::size_t n : {std::size_t{0}, std::size_t{1}, std::size_t{2}, std::size_t{25}, std::size_t{60}}) {
        const std::uint64_t bits = 32 + 160 * n;
        CHECK(updates_in_packet(bits) == n);
        // the UDP datagram adds the 8-byte header
        CHECK(bits + 64 == 96 + 160 * n);
        CHECK((bits + 64) / 8 == 12 + 20 * n);
    }
    CHECK(updates_in_packet(352) == 2);
    CHECK(updates_in_packet(416 - 64) == 2);
    // a packet smaller than the 4-byte header parses no entries at all
    CHECK(updates_in_packet(16) == 0);
}

TEST_CASE("acceptance 12: 60 advertisable entries split into 25, 25 and 10") {
    const std::size_t total = 60;
    std::vector<std::size_t> chunks;
    std::size_t left = total;
    while (left > 0) {
        const std::size_t take = std::min<std::size_t>(left, RIPC_MAX_NUM_UPDATES);
        chunks.push_back(take);
        left -= take;
    }
    REQUIRE(chunks == std::vector<std::size_t>{25, 25, 10});
    CHECK(32 + 160 * chunks[0] == 4032);
    CHECK(32 + 160 * chunks[1] == 4032);
    CHECK(32 + 160 * chunks[2] == 1632);
}

TEST_CASE("acceptance 14: command is 2 and header is never written") {
    packet::PacketIdGenerator ids;
    auto fmt = packet::Format::make(rip_message2());
    REQUIRE(fmt.has_value());
    packet::Packet pk = packet::Packet::create(ids, SimTime{}, *fmt);
    RteUpdateSet set{entry("10.0.1.0", "255.255.255.0", 0)};
    REQUIRE(pk.set_int("command", RIPC_COMMAND_RESPONSE));
    REQUIRE(pk.set_bytes("routing information", encode_updates(set)));
    REQUIRE(pk.set_int("update version", 2));
    CHECK(pk.get_int("command").value() == 2);
    // "never written" means the field still holds the zero a fresh record left in it.
    CHECK(pk.get_int("header").value() == 0);
    CHECK(pk.size_bits() == 32 + 160);
}
