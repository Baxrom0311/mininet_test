// The two packet formats, field by field, and the datagrams that carry them
// (spec 6.1-6.5; acceptance tests 1-8).
#include <catch2/catch_test_macros.hpp>

#include "netlab/multicast/formats.hpp"

using namespace netlab::multicast;
using netlab::SimTime;
using netlab::netaddr::Ipv4Address;

namespace {

Ipv4Address a4(std::string_view s) { return *Ipv4Address::parse(s); }

struct Env {
    netlab::packet::FormatRegistry reg;
    netlab::packet::PacketIdGenerator ids{0};
    Env() { register_formats(reg); }
    netlab::packet::Packet igmp() {
        return netlab::packet::Packet::create(ids, SimTime{}, reg.find(fmt_name::igmp));
    }
    netlab::packet::Packet pim(PimType t) { return pim_create(ids, SimTime{}, reg, t); }
};

}  // namespace

TEST_CASE("acceptance 1: an ip_igmp message is 64 bits with the RFC 2236 layout") {
    Env e;
    CHECK(kIgmpTypeBits == 8);
    CHECK(kIgmpMaxRespBits == 8);
    CHECK(kIgmpChecksumBits == 16);
    CHECK(kIgmpGroupBits == 32);
    CHECK(kIgmpMsgBits == 64);

    auto pk = e.igmp();
    REQUIRE(pk.valid());
    REQUIRE(is_igmp(pk));
    IgmpMsg m;
    m.type = IgmpType::MembershipReport;
    m.max_resp_time = 0;
    m.group = a4("225.1.1.1");
    REQUIRE(igmp_set(pk, m));
    pk.set_abstract_size(kIgmpMsgBits);
    CHECK(pk.size_bits() == 64);

    const auto back = igmp_get(pk);
    REQUIRE(back.has_value());
    CHECK(back->type == IgmpType::MembershipReport);
    CHECK(back->group == a4("225.1.1.1"));
    CHECK(back->checksum == 0);  // never written, never read
}

TEST_CASE("igmp message type codes are the real IGMP codes") {
    CHECK(static_cast<int>(IgmpType::MembershipQuery) == 0x11);
    CHECK(static_cast<int>(IgmpType::MembershipReport) == 0x16);
    CHECK(static_cast<int>(IgmpType::LeaveGroup) == 0x17);
}

TEST_CASE("a general query is type 17 with group 0, a group-specific query carries the group") {
    IgmpMsg general;
    general.type = IgmpType::MembershipQuery;
    CHECK(general.is_general_query());
    CHECK_FALSE(general.is_group_specific_query());

    IgmpMsg gs = general;
    gs.group = a4("225.1.1.1");
    CHECK(gs.is_group_specific_query());
    CHECK_FALSE(gs.is_general_query());
}

TEST_CASE("max resp time is read in tenths of a second, including the model's unit defects") {
    IgmpMsg m;
    m.type = IgmpType::MembershipQuery;
    // The router writes `Query Response Time` (10 s) into the field: the host reads 1.0 s
    // (spec 11.4, deviation 26.2i).
    m.max_resp_time = 10;
    CHECK(m.max_resp_seconds() == 1.0);
    // The group process writes `Last Member Query Interval` (1000 ms): the host reads 100 s
    // (spec 12.3). The field therefore has to carry 1000, which an 8-bit field could not.
    m.max_resp_time = 1000;
    CHECK(m.max_resp_seconds() == 100.0);

    Env e;
    auto pk = e.igmp();
    REQUIRE(igmp_set(pk, m));
    const auto back = igmp_get(pk);
    REQUIRE(back.has_value());
    CHECK(back->max_resp_time == 1000);
}

TEST_CASE("acceptance 2: an IGMP datagram is 224 bits with TTL 1") {
    Env e;
    auto msg = e.igmp();
    IgmpMsg m;
    m.type = IgmpType::MembershipReport;
    m.group = a4("225.1.1.1");
    REQUIRE(igmp_set(msg, m));
    msg.set_abstract_size(kIgmpMsgBits);

    DgramSpec spec;
    spec.dest = a4("225.1.1.1");
    spec.protocol = netlab::ip::proto::igmp;
    spec.ttl = 1;
    spec.payload_bits = kIgmpMsgBits;
    auto dgram = build_dgram(e.ids, SimTime{}, e.reg, spec, std::move(msg));
    REQUIRE(dgram.has_value());
    const auto d = netlab::ip::dgram_get(*dgram);
    REQUIRE(d.has_value());
    CHECK(d->original_size == 224);
    CHECK(d->ttl == 1);
    CHECK(d->protocol == netlab::ip::proto::igmp);
    CHECK(d->orig_len == 8);
    CHECK(d->frag_len == 8);
    CHECK(d->connection_class == 0);
    CHECK_FALSE(d->options_set);
    CHECK(dgram->size_bits() == 224);
    REQUIRE(dgram->payload() != nullptr);
    CHECK(is_igmp(*dgram->payload()));
}

TEST_CASE("acceptance 3: an ip_pim_sm header is 32 bits and ver defaults to 2") {
    Env e;
    auto pk = e.pim(PimType::Hello);
    REQUIRE(pk.valid());
    CHECK(is_pim(pk));
    CHECK(pk.own_size_bits() == 32);
    CHECK(kPimHeaderBits == 32);
    const auto h = pim_header_get(pk);
    REQUIRE(h.has_value());
    CHECK(h->ver == 2);
    CHECK(h->type == PimType::Hello);
    CHECK(h->reserved == 0);
    CHECK(h->checksum == 0);
}

TEST_CASE("pim message types match the model's enumeration and omit graft") {
    CHECK(static_cast<int>(PimType::Hello) == 0);
    CHECK(static_cast<int>(PimType::Register) == 1);
    CHECK(static_cast<int>(PimType::RegisterStop) == 2);
    CHECK(static_cast<int>(PimType::JoinPrune) == 3);
    CHECK(static_cast<int>(PimType::Bootstrap) == 4);
    CHECK(static_cast<int>(PimType::Assert) == 5);
    CHECK(static_cast<int>(PimType::CandidateRpAdv) == 8);
    CHECK(static_cast<int>(PimType::Invalid) == -1);
}

TEST_CASE("acceptance 4: a hello costs 96 bits; its datagram is 256 bits with TTL 1") {
    Env e;
    auto pk = e.pim(PimType::Hello);
    HelloBody hb;
    hb.option_value = 105.0;
    pim_body_set(pk, 7, hb);
    const std::uint64_t bits = kPimHeaderBits + kHelloBodyBits;
    CHECK(bits == 96);
    // The body is a zero-width field: it costs nothing until the sender adds bits explicitly.
    CHECK(pk.own_size_bits() == 32);
    pk.set_abstract_size(bits);

    DgramSpec spec;
    spec.dest = kAllPimRouters;
    spec.protocol = netlab::ip::proto::pim;
    spec.ttl = kPimControlTtl;
    spec.payload_bits = bits;
    auto dgram = build_dgram(e.ids, SimTime{}, e.reg, spec, std::move(pk));
    REQUIRE(dgram.has_value());
    const auto d = netlab::ip::dgram_get(*dgram);
    REQUIRE(d.has_value());
    CHECK(d->original_size == 256);
    CHECK(d->ttl == 1);
    CHECK(d->dest == kAllPimRouters);
    CHECK(dgram->size_bits() == 256);
}

TEST_CASE("acceptance 20: the hello option is {type 1, length 2, value 105}") {
    Env e;
    auto pk = e.pim(PimType::Hello);
    HelloBody hb;
    hb.option_value = 3.5 * 30.0;
    pim_body_set(pk, 3, hb);
    const auto body = pim_body_get(pk);
    REQUIRE(body != nullptr);
    const auto* h = std::get_if<HelloBody>(body.get());
    REQUIRE(h != nullptr);
    CHECK(h->option_type == 1);
    CHECK(h->option_len == 2);
    CHECK(h->option_value == 105.0);
}

TEST_CASE("acceptance 5 and 6: join/prune sizes") {
    JoinPruneBody b;
    b.upstream_neighbor_addr = a4("10.0.0.1");
    b.hold_time = 210.0;
    JoinPruneGroup g;
    g.grp_addr = a4("225.1.1.1");
    g.join.push_back(JoinPruneSource{a4("10.0.2.2"), true, true});
    b.groups.push_back(g);
    CHECK(join_prune_bits(b) == 96 + 96 + 64);
    CHECK(join_prune_bits(b) == 256);

    JoinPruneGroup g2;
    g2.grp_addr = a4("225.2.2.2");
    g2.join.push_back(JoinPruneSource{a4("10.0.3.3"), true, true});
    b.groups.push_back(g2);
    CHECK(join_prune_bits(b) == 96 + 2 * 96 + 2 * 64);
    CHECK(join_prune_bits(b) == 416);
}

TEST_CASE("acceptance 5: a one-group join/prune datagram is 416 bits") {
    Env e;
    auto pk = e.pim(PimType::JoinPrune);
    JoinPruneBody b;
    b.upstream_neighbor_addr = a4("10.0.0.1");
    b.hold_time = 210.0;
    JoinPruneGroup g;
    g.grp_addr = a4("225.1.1.1");
    g.join.push_back(JoinPruneSource{a4("10.0.2.2"), true, true});
    b.groups.push_back(g);
    const std::uint64_t bits = join_prune_bits(b);
    pim_body_set(pk, 1, b);
    pk.set_abstract_size(bits);

    DgramSpec spec;
    spec.dest = kAllPimRouters;
    spec.protocol = netlab::ip::proto::pim;
    spec.payload_bits = bits;
    auto dgram = build_dgram(e.ids, SimTime{}, e.reg, spec, std::move(pk));
    REQUIRE(dgram.has_value());
    CHECK(dgram->size_bits() == 416);
    CHECK(netlab::ip::dgram_get(*dgram)->original_size == 416);
}

TEST_CASE("acceptance 7: a register-stop costs 96 bits, TTL 32, unicast") {
    CHECK(kPimHeaderBits + kRegisterStopBodyBits == 96);
    CHECK(kRegisterTtl == 32);
    Env e;
    auto pk = e.pim(PimType::RegisterStop);
    RegisterStopBody rs;
    rs.grp_addr = a4("225.1.1.1");
    rs.src_addr = a4("10.0.9.9");
    pim_body_set(pk, 1, rs);
    const auto body = pim_body_get(pk);
    REQUIRE(body != nullptr);
    const auto* got = std::get_if<RegisterStopBody>(body.get());
    REQUIRE(got != nullptr);
    CHECK(got->grp_addr == a4("225.1.1.1"));
    CHECK(got->src_addr == a4("10.0.9.9"));
}

TEST_CASE("acceptance 8: a register costs 64 bits plus the encapsulated datagram") {
    Env e;
    // A data datagram of 1000 payload bits.
    auto data_payload = netlab::packet::Packet::abstract(e.ids, SimTime{}, 1000);
    DgramSpec data_spec;
    data_spec.dest = a4("225.1.1.1");
    data_spec.protocol = netlab::ip::proto::udp;
    data_spec.ttl = 32;
    data_spec.tos = 5;
    data_spec.payload_bits = 1000;
    auto data = build_dgram(e.ids, SimTime{}, e.reg, data_spec, std::move(data_payload));
    REQUIRE(data.has_value());
    const std::uint64_t data_bits = data->size_bits();
    CHECK(data_bits == 1160);

    auto pk = e.pim(PimType::Register);
    RegisterBody rb;
    pim_body_set(pk, 1, rb);
    REQUIRE(pim_data_pkt_set(pk, *data));
    // op_pk_total_size_get of the register packet before the sender adds its own bits.
    CHECK(pk.own_size_bits() == 32 + data_bits);
    const std::uint64_t bits = kPimHeaderBits + kRegisterBodyBits + data_bits;
    CHECK(bits == 64 + data_bits);
    pk.set_abstract_size(bits);
    CHECK(pk.size_bits() == 64 + data_bits);

    const auto body = pim_body_get(pk);
    REQUIRE(body != nullptr);
    const auto* got = std::get_if<RegisterBody>(body.get());
    REQUIRE(got != nullptr);
    CHECK_FALSE(got->border_bit);
    CHECK_FALSE(got->null_bit);

    const auto inner = pim_data_pkt_get(pk);
    REQUIRE(inner.has_value());
    CHECK(netlab::ip::dgram_get(*inner)->tos == 5);
}

TEST_CASE("the body store hands out per-module handles") {
    PimBodyStore::instance().clear();
    Env e;
    auto a = e.pim(PimType::Hello);
    auto b = e.pim(PimType::Hello);
    const std::uint64_t ha = pim_body_set(a, 4, HelloBody{});
    const std::uint64_t hb = pim_body_set(b, 9, HelloBody{});
    CHECK(ha != hb);
    CHECK((ha >> 32) == 4u);
    CHECK((hb >> 32) == 9u);
    CHECK(PimBodyStore::instance().size() == 2);
    // Replacing the body of a packet still being built releases the old one; the sender is the
    // only owner, so this is the one place a body may be dropped early.
    pim_body_set(a, 4, RegisterBody{});
    CHECK(PimBodyStore::instance().size() == 2);
    PimBodyStore::instance().clear();
    CHECK(PimBodyStore::instance().size() == 0);
}

// Correction 29.12. Every copy of one multicast control datagram carries the same handle, so a
// receiver must never take the body away from the other receivers of the same datagram. This is
// the unit-level half of the regression; the shared-segment half is in test_pim.cpp.
TEST_CASE("a packet copy shares the body, and reading one copy leaves the others intact") {
    PimBodyStore::instance().clear();
    Env e;
    auto a = e.pim(PimType::JoinPrune);
    JoinPruneBody b;
    b.hold_time = kInfiniteHoldtime;
    pim_body_set(a, 2, b);
    auto copy = a;
    auto copy2 = a;
    const auto body = pim_body_get(copy);
    REQUIRE(body != nullptr);
    CHECK(std::get_if<JoinPruneBody>(body.get())->hold_time == kInfiniteHoldtime);
    // The first receiver is done with its copy; the second must still see the message.
    const auto again = pim_body_get(copy2);
    REQUIRE(again != nullptr);
    CHECK(std::get_if<JoinPruneBody>(again.get())->hold_time == kInfiniteHoldtime);
    CHECK(pim_body_get(a) != nullptr);
}

// The store is bounded: a sender that nobody listens to cannot grow it without end.
TEST_CASE("the body store evicts a sender's oldest bodies instead of growing without end") {
    PimBodyStore::instance().clear();
    Env e;
    const std::size_t cap = PimBodyStore::kMaxLiveBodiesPerModule;
    std::uint64_t first = 0;
    for (std::size_t i = 0; i < cap + 50; ++i) {
        auto pk = e.pim(PimType::Hello);
        const std::uint64_t h = pim_body_set(pk, 11, HelloBody{});
        if (i == 0) first = h;
    }
    CHECK(PimBodyStore::instance().size() == cap);
    CHECK(PimBodyStore::instance().get(first) == nullptr);
    // A second sender has its own ring.
    auto other = e.pim(PimType::Hello);
    const std::uint64_t h2 = pim_body_set(other, 12, HelloBody{});
    CHECK(PimBodyStore::instance().size() == cap + 1);
    CHECK(PimBodyStore::instance().get(h2) != nullptr);
    PimBodyStore::instance().clear();
}
