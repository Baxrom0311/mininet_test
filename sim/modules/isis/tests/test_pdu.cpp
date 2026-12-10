// PDU formats, TLV lengths, the header check and the serialisation round trip
// (spec-isis.md sections 9 and 2.5; acceptance tests T-11 and T-17).
#include <catch2/catch_test_macros.hpp>

#include "netlab/isis/pdu.hpp"

using namespace netlab::isis;
namespace netaddr = netlab::netaddr;

namespace {

Id id(std::string_view hex) { return *Id::from_hex(hex); }
netaddr::Ipv4Address a4(std::string_view s) { return *netaddr::Ipv4Address::parse(s); }
netaddr::Ipv4Prefix p4(std::string_view s) { return *netaddr::Ipv4Prefix::parse(s); }

constexpr std::size_t kL = 6;  // the default system-id length
const Id kSys = id("111111111111");
const Id kArea = id("490001");

SystemNeighbor nbr(const Id& system_id, std::uint32_t metric, bool with_te) {
    SystemNeighbor n;
    n.nbr_id = Id::nbr_id(system_id);
    n.metric = metric;
    if (with_te) n.te = TeSubTlv{};
    return n;
}

}  // namespace

TEST_CASE("per-type header lengths, including the PSNP defect (spec 9.2)") {
    CHECK(header_length(PduType::L1LanIih, kL) == 27);
    CHECK(header_length(PduType::L2LanIih, kL) == 27);
    CHECK(header_length(PduType::P2PIih, kL) == 20);
    CHECK(header_length(PduType::P2PIsh, kL) == 8);  // 10 + L - 8
    CHECK(header_length(PduType::L1Lsp, kL) == 27);
    CHECK(header_length(PduType::L1Csnp, kL) == 33);
    // The model sizes a PSNP with the LSP constant (21 + L), not with its own 11 + L.
    CHECK(header_length(PduType::L1Psnp, kL) == 27);
    CHECK(kPduPsnpHeaderLen + kL == 17);
}

TEST_CASE("TLV value lengths (spec 9.4)") {
    CHECK(value_length(TlvType::AreaAddresses, std::vector<Id>{kArea}) == 4);
    CHECK(value_length(TlvType::AreaAddresses, std::vector<Id>{kArea, id("490002")}) == 8);
    // MT: 2 for one family, 4 for both, 0 for none.
    CHECK(value_length(TlvType::IihMt, MtInfo{IpSupport::Ipv4, IpSupport::None}) == 2);
    CHECK(value_length(TlvType::IihMt, MtInfo{IpSupport::Ipv6, IpSupport::None}) == 2);
    CHECK(value_length(TlvType::LspMt, MtInfo{IpSupport::Both, IpSupport::None}) == 4);
    CHECK(value_length(TlvType::LspMt, MtInfo{IpSupport::None, IpSupport::None}) == 0);
    // IS neighbours: 1 (the virtual-link flag byte) + entries + 2 (the MT id).
    CHECK(value_length(TlvType::IsNeighbors, std::vector<SystemNeighbor>{}) == 3);
    CHECK(value_length(TlvType::IsNeighbors, std::vector<SystemNeighbor>{nbr(kSys, 10, false)}) == 15);
    CHECK(value_length(TlvType::IsNeighbors,
                       std::vector<SystemNeighbor>{nbr(kSys, 10, false), nbr(id("222222222222"), 10, false)}) == 27);
    // A TE sub-TLV makes an entry cost 50 bytes more (spec 13.3).
    CHECK(value_length(TlvType::IsNeighbors, std::vector<SystemNeighbor>{nbr(kSys, 10, true)}) == 65);
    CHECK(value_length(TlvType::IsIpv6Neighbors, std::vector<SystemNeighbor>{nbr(kSys, 10, false)}) == 15);
    // Reachability: 4 + prefix_length/8, the division truncating, plus 2 for the MT id.
    CHECK(value_length(TlvType::IpIntReachability, std::vector<IpReach>{IpReach{p4("10.1.0.0/24"), 10, -1, false}}) == 9);
    CHECK(value_length(TlvType::IpIntReachability, std::vector<IpReach>{IpReach{p4("10.0.0.0/30"), 10, -1, false}}) == 9);
    CHECK(value_length(TlvType::IpIntReachability,
                       std::vector<IpReach>{IpReach{p4("10.0.0.0/30"), 10, -1, false},
                                            IpReach{p4("10.1.0.0/24"), 10, -1, false}}) == 16);
    CHECK(value_length(TlvType::IpIntfAddresses, std::vector<netaddr::Ipv4Address>{a4("10.0.0.1")}) == 4);
    CHECK(value_length(TlvType::IpIntfAddresses,
                       std::vector<netaddr::Ipv4Address>{a4("10.0.0.1"), a4("10.1.0.1")}) == 8);
    // LSP entries: 8 + the LSP id's length each.
    CHECK(value_length(TlvType::LspEntries, std::vector<LspEntry>{LspEntry{Id::lsp_id(kSys, 0, 0), 0, 7}}) == 16);
    CHECK(value_length(TlvType::TeRid, a4("10.0.0.1")) == 4);
    CHECK(value_length(TlvType::IihIpv6IntfAddresses, netaddr::Ipv6Address{}) == 18);
}

TEST_CASE("T-17: the modelled packet size of every PDU type") {
    SECTION("P2P ISH: the format's header and nothing else") {
        const Pdu ish = pdu_create(PduType::P2PIsh, kL, 3);
        CHECK(ish.pdu_len == 8);
        CHECK(ish.pdu_len * 8 == 64);
        CHECK(ish.header.max_area_addrs == 0);  // an ISH is created with 0 (spec 9.3)
    }
    SECTION("P2P IIH on an IPv4-only interface: 36 bytes") {
        Pdu p = pdu_create(PduType::P2PIih, kL, 3);
        p.append(TlvType::IihMt, MtInfo{IpSupport::Ipv4, IpSupport::None});
        p.append(TlvType::AreaAddresses, std::vector<Id>{kArea});
        p.append(TlvType::IpIntfAddresses, std::vector<netaddr::Ipv4Address>{a4("10.0.0.1")});
        CHECK(p.pdu_len == 36);
        CHECK(p.pdu_len * 8 == 288);
    }
    SECTION("L1 LAN IIH without neighbours: 53 bytes") {
        Pdu p = pdu_create(PduType::L1LanIih, kL, 3);
        p.append(TlvType::IihMt, MtInfo{IpSupport::Ipv4, IpSupport::None});
        p.append(TlvType::AreaAddresses, std::vector<Id>{kArea});
        p.append(TlvType::IsNeighbors, std::vector<SystemNeighbor>{});
        p.append(TlvType::IsIpv6Neighbors, std::vector<SystemNeighbor>{});
        p.append(TlvType::IpIntfAddresses, std::vector<netaddr::Ipv4Address>{a4("10.0.0.1")});
        CHECK(p.pdu_len == 53);
        CHECK(p.pdu_len * 8 == 424);
    }
    SECTION("L1 LAN IIH with two IPv4 neighbours: 77 bytes") {
        Pdu p = pdu_create(PduType::L1LanIih, kL, 3);
        p.append(TlvType::IihMt, MtInfo{IpSupport::Ipv4, IpSupport::None});
        p.append(TlvType::AreaAddresses, std::vector<Id>{kArea});
        p.append(TlvType::IsNeighbors,
                 std::vector<SystemNeighbor>{nbr(id("222222222222"), kInvalidMetric, false),
                                             nbr(id("333333333333"), kInvalidMetric, false)});
        p.append(TlvType::IsIpv6Neighbors, std::vector<SystemNeighbor>{});
        p.append(TlvType::IpIntfAddresses, std::vector<netaddr::Ipv4Address>{a4("10.0.0.1")});
        CHECK(p.pdu_len == 77);
        CHECK(p.pdu_len * 8 == 616);
    }
    SECTION("L1 CSNP listing two LSPs: 67 bytes") {
        Pdu p = pdu_create(PduType::L1Csnp, kL, 3);
        p.append(TlvType::LspEntries, std::vector<LspEntry>{LspEntry{Id::lsp_id(kSys, 0, 0), 0, 0},
                                                            LspEntry{Id::lsp_id(id("222222222222"), 0, 0), 0, 0}});
        CHECK(p.pdu_len == 67);
        CHECK(p.pdu_len * 8 == 536);
    }
    SECTION("L1 PSNP listing one LSP: 45 bytes, because of the header constant defect") {
        Pdu p = pdu_create(PduType::L1Psnp, kL, 3);
        p.append(TlvType::LspEntries, std::vector<LspEntry>{LspEntry{Id::lsp_id(kSys, 0, 0), 0, 0}});
        CHECK(p.pdu_len == 45);
        CHECK(p.pdu_len * 8 == 360);
    }
    SECTION("L1 LSP of a router with one point-to-point neighbour: 138 bytes") {
        Pdu p = pdu_create(PduType::L1Lsp, kL, 3);
        p.append(TlvType::LspMt, MtInfo{IpSupport::Ipv4, IpSupport::None});
        p.append(TlvType::AreaAddresses, std::vector<Id>{kArea});
        p.append(TlvType::IsNeighbors, std::vector<SystemNeighbor>{nbr(id("222222222222"), 10, true)});
        p.append(TlvType::IpIntReachability,
                 std::vector<IpReach>{IpReach{p4("10.0.0.0/30"), 10, 0, false},
                                      IpReach{p4("10.1.0.0/24"), 10, 1, false}});
        p.append(TlvType::IpIntfAddresses,
                 std::vector<netaddr::Ipv4Address>{a4("10.0.0.1"), a4("10.1.0.1")});
        p.append(TlvType::TeRid, a4("10.1.0.1"));
        CHECK(p.pdu_len == 138);
        CHECK(p.pdu_len * 8 == 1104);
        // The trap this row exists for: the single neighbour entry costs 67 bytes, not 15.
        REQUIRE(p.find(TlvType::IsNeighbors) != nullptr);
        CHECK(p.find(TlvType::IsNeighbors)->len == 65);
    }
}

TEST_CASE("T-11: the PDU header check (spec 9.2)") {
    PduHeader h;
    h.pdu_type = PduType::L1Lsp;
    h.id_length = 6;
    h.max_area_addrs = 3;
    CHECK(header_check(h, 6, 3));
    SECTION("a system-id length mismatch is rejected") {
        h.id_length = 4;
        CHECK(!header_check(h, 6, 3));
    }
    SECTION("zero means 6 for the id length and 3 for max-area-addresses") {
        h.id_length = 0;
        CHECK(header_check(h, 6, 3));
        h.id_length = 6;
        h.max_area_addrs = 0;
        CHECK(header_check(h, 6, 3));
    }
    SECTION("level-2 PDUs and ISHs skip the max-area-addresses check") {
        h.max_area_addrs = 7;
        CHECK(!header_check(h, 6, 3));  // a level-1 LSP is dropped
        h.pdu_type = PduType::L2Lsp;
        CHECK(header_check(h, 6, 3));
        h.pdu_type = PduType::L2LanIih;
        CHECK(header_check(h, 6, 3));
        h.pdu_type = PduType::L2Csnp;
        CHECK(header_check(h, 6, 3));
        h.pdu_type = PduType::L2Psnp;
        CHECK(header_check(h, 6, 3));
        h.pdu_type = PduType::P2PIsh;
        CHECK(header_check(h, 6, 3));
        h.pdu_type = PduType::L1LanIih;
        CHECK(!header_check(h, 6, 3));
    }
}

TEST_CASE("a PDU round-trips through the serialisation unchanged") {
    Pdu p = pdu_create(PduType::L1Lsp, kL, 3);
    p.lsp_id = Id::lsp_id(kSys, 0, 0);
    p.sequence_num = 42;
    p.lsp_bit_fields = lsp_bits_of_system(Level::L1L2);
    p.ip_support = IpSupport::Ipv4;
    p.append(TlvType::LspMt, MtInfo{IpSupport::Ipv4, IpSupport::None});
    p.append(TlvType::AreaAddresses, std::vector<Id>{kArea, id("490002")});
    p.append(TlvType::IsNeighbors, std::vector<SystemNeighbor>{nbr(id("222222222222"), 10, true)});
    p.append(TlvType::IpIntReachability, std::vector<IpReach>{IpReach{p4("10.1.0.0/24"), 10, 1, false}});
    p.append(TlvType::IpIntfAddresses, std::vector<netaddr::Ipv4Address>{a4("10.0.0.1")});
    p.append(TlvType::TeRid, a4("10.0.0.1"));
    p.flags_resize(4);
    p.flag_set(LspFlag::Srm, 2);

    const auto bytes = encode(p);
    const auto back = decode(bytes);
    REQUIRE(back.has_value());
    CHECK(back->header == p.header);
    CHECK(back->pdu_len == p.pdu_len);
    CHECK(back->lsp_id == p.lsp_id);
    CHECK(back->sequence_num == 42);
    CHECK(back->lsp_bit_fields == p.lsp_bit_fields);
    CHECK(back->ip_support == IpSupport::Ipv4);
    REQUIRE(back->tlvs.size() == p.tlvs.size());
    for (std::size_t i = 0; i < p.tlvs.size(); ++i) {
        CHECK(back->tlvs[i].type == p.tlvs[i].type);
        CHECK(back->tlvs[i].len == p.tlvs[i].len);
        CHECK(back->tlvs[i].value == p.tlvs[i].value);
    }
    // SRM/SSN are local state, not wire content.
    CHECK(back->srm.empty());
    CHECK(back->ssn.empty());
    // The header alone also round-trips, and is exactly 8 bytes.
    const auto head = encode_header(p.header);
    CHECK(head.size() == kPduHeaderLenBits / 8);
    REQUIRE(decode_header(head).has_value());
    CHECK(*decode_header(head) == p.header);
    CHECK(!decode(std::vector<std::uint8_t>{1, 2, 3}).has_value());
}

TEST_CASE("an IIH round-trips and keeps its own header fields") {
    Pdu p = pdu_create(PduType::L2LanIih, kL, 3);
    p.source_id = kSys;
    p.circuit_type = Level::L1L2;
    p.holding_time = 30;
    p.priority = 64;
    p.lan_id = Id::lan_id(kSys, 1);
    p.append(TlvType::IihMt, MtInfo{IpSupport::Ipv4, IpSupport::None});
    const auto back = decode(encode(p));
    REQUIRE(back.has_value());
    CHECK(back->source_id == kSys);
    CHECK(back->circuit_type == Level::L1L2);
    CHECK(back->holding_time == 30);
    CHECK(back->priority == 64);
    CHECK(back->lan_id == p.lan_id);
    CHECK(back->level() == Level::L2);
    CHECK(is_lan_iih(back->type()));
}

TEST_CASE("the LSP bit field describes the system, not the LSP (spec 2.4)") {
    CHECK(lsp_bits_of_system(Level::L1) == 0b001);
    CHECK(lsp_bits_of_system(Level::L2) == 0b1010);
    CHECK(lsp_bits_of_system(Level::L1L2) == 0b1011);
    // A pseudonode LSP leaves the default-metric bit clear (spec 8.2).
    CHECK(psn_lsp_bits_of_system(Level::L1) == 0b001);
    CHECK(psn_lsp_bits_of_system(Level::L2) == 0b010);
    CHECK(psn_lsp_bits_of_system(Level::L1L2) == 0b011);
    CHECK((lsp_bits_of_system(Level::L1) & lsp_bit::kDatabaseOverload) == 0);
}

TEST_CASE("the TLV enum indices are the model's, not the standard codes (spec 9.4)") {
    CHECK(static_cast<int>(TlvType::AreaAddresses) == 0);
    CHECK(static_cast<int>(TlvType::IsNeighbors) == 1);
    CHECK(static_cast<int>(TlvType::LspEntries) == 5);
    CHECK(static_cast<int>(TlvType::IihIpv6IntfAddresses) == 12);
    CHECK(standard_code(TlvType::AreaAddresses) == 1);
    CHECK(standard_code(TlvType::IpIntReachability) == 128);
    CHECK(standard_code(TlvType::LspEntries) == 9);
}

TEST_CASE("the PDU type values are the model's contiguous ordering (spec 2.2)") {
    CHECK(static_cast<int>(PduType::L1LanIih) == 0);
    CHECK(static_cast<int>(PduType::P2PIsh) == 2);
    CHECK(static_cast<int>(PduType::L2Psnp) == 9);
    CHECK(level_of(PduType::L1Lsp) == Level::L1);
    CHECK(level_of(PduType::L2Csnp) == Level::L2);
    CHECK(level_of(PduType::P2PIsh) == Level::None);
    CHECK(level_of(PduType::P2PIih) == Level::None);
}

TEST_CASE("SRM and SSN are per-interface bit arrays on the database copy (spec 12.1)") {
    Pdu p = pdu_create(PduType::L1Lsp, kL, 3);
    p.flags_resize(40);  // more than 32 interfaces must work
    CHECK(!p.flag(LspFlag::Srm, 39));
    p.flag_set_all(LspFlag::Srm);
    CHECK(p.flag(LspFlag::Srm, 0));
    CHECK(p.flag(LspFlag::Srm, 39));
    CHECK(!p.flag(LspFlag::Ssn, 39));
    p.flag_clear(LspFlag::Srm, 7);
    CHECK(!p.flag(LspFlag::Srm, 7));
    p.flag_clear_all(LspFlag::Srm);
    CHECK(!p.flag(LspFlag::Srm, 0));
    // Out-of-range indices are ignored rather than undefined.
    p.flag_set(LspFlag::Srm, 100);
    CHECK(!p.flag(LspFlag::Srm, 100));
}

TEST_CASE("T-39b: the decoder clamps a Holding Time wider than the standard's field") {
    // 16 bits is the width of the field in ISO 10589 and of the value the reference model's PDU
    // structure ever carries, so nothing legitimate is lost; an unbounded value would overflow
    // the hold timer's SimTime arithmetic (spec 24.19).
    Pdu p = pdu_create(PduType::L1LanIih, kDefaultSystemIdLen, kDefaultMaxAreaAddrs);
    p.source_id = *Id::from_hex("111111111111");
    p.holding_time = 0xFFFFFFFFu;
    const std::vector<std::uint8_t> wire = encode(p);
    const std::optional<Pdu> back = decode(wire);
    REQUIRE(back.has_value());
    CHECK(back->holding_time == kMaxHoldingTime);
    // A value inside the field is carried through untouched.
    p.holding_time = 65535;
    const std::optional<Pdu> ok = decode(encode(p));
    REQUIRE(ok.has_value());
    CHECK(ok->holding_time == 65535);
    p.holding_time = 30;
    const std::optional<Pdu> small = decode(encode(p));
    REQUIRE(small.has_value());
    CHECK(small->holding_time == 30);
}
