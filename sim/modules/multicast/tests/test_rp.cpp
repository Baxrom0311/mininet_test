// The group-to-RP mapping: the configuration readers, the selection rules, the PIM hash and the
// memo cache (spec 17.2-17.6, 22.3-22.5).
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "netlab/multicast/rp.hpp"

using namespace netlab::multicast;
using netlab::netaddr::Ipv4Address;
using netlab::netaddr::Ipv4Prefix;

namespace {

Ipv4Address a4(std::string_view s) { return *Ipv4Address::parse(s); }

RpInfo entry(std::string_view group, unsigned len, std::string_view rp, RpSource src, bool overwrite = false,
             std::int32_t priority = 0) {
    RpInfo e;
    e.group = Ipv4Prefix{a4(group), len};
    e.rp_addr = a4(rp);
    e.source = src;
    e.overwrite = overwrite;
    e.priority = priority;
    return e;
}

}  // namespace

TEST_CASE("Destination Address/Mask parsing: a missing length means /32, All means 224.0.0.0/4") {
    auto p = parse_group_prefix("225.1.1.1");
    REQUIRE(p.has_value());
    CHECK(p->length() == 32);
    CHECK(p->network() == a4("225.1.1.1"));
    p = parse_group_prefix("225.1.0.0/16");
    REQUIRE(p.has_value());
    CHECK(p->length() == 16);
    p = parse_group_prefix("All");
    REQUIRE(p.has_value());
    CHECK(*p == kAllGroups);
    CHECK(p->network() == a4("224.0.0.0"));
    CHECK(p->length() == 4);
    CHECK_FALSE(parse_group_prefix("nonsense").has_value());
    CHECK_FALSE(parse_group_prefix("225.1.1.1/33").has_value());
    CHECK_FALSE(parse_group_prefix("225.1.1.1/").has_value());
}

TEST_CASE("a static RP row with no group list covers 224.0.0.0/4") {
    StaticRpRow row;
    row.address = "10.0.2.2";
    const RpReadResult r = read_static_rp({row});
    REQUIRE(r.entries.size() == 1);
    CHECK(r.entries[0].group == kAllGroups);
    CHECK(r.entries[0].rp_addr == a4("10.0.2.2"));
    CHECK(r.entries[0].source == RpSource::Static);
    CHECK_FALSE(r.entries[0].overwrite);
    CHECK(r.errors.empty());
}

TEST_CASE("a static RP row emits one entry per group row and records Override") {
    StaticRpRow row;
    row.address = "10.0.2.2";
    row.override_flag = true;
    row.filter.groups = {"225.1.0.0/16", "226.0.0.0/8"};
    const RpReadResult r = read_static_rp({row});
    REQUIRE(r.entries.size() == 2);
    CHECK(r.entries[0].group.length() == 16);
    CHECK(r.entries[1].group.length() == 8);
    CHECK(r.entries[0].overwrite);
    CHECK(r.errors.empty());
}

TEST_CASE("an invalid static RP address skips the row with a reason") {
    StaticRpRow row;
    row.address = "Not Configured";
    const RpReadResult r = read_static_rp({row});
    CHECK(r.entries.empty());
    REQUIRE(r.errors.size() == 1);
    CHECK(r.errors[0] == RpConfigError::InvalidStaticRpAddress);
}

TEST_CASE("an invalid group prefix skips that group row only") {
    StaticRpRow row;
    row.address = "10.0.2.2";
    row.filter.groups = {"225.1.0.0/16", "oops"};
    const RpReadResult r = read_static_rp({row});
    REQUIRE(r.entries.size() == 1);
    REQUIRE(r.errors.size() == 1);
    CHECK(r.errors[0] == RpConfigError::InvalidStaticGroupPrefix);
}

TEST_CASE("a group-filter ACL is recorded, never applied, and never selected") {
    StaticRpRow row;
    row.address = "10.0.2.2";
    row.filter.acl = "mcast-acl";
    const RpReadResult r = read_static_rp({row});
    REQUIRE(r.entries.size() == 1);
    CHECK_FALSE(r.entries[0].has_prefix);
    CHECK(r.entries[0].acl_name == "mcast-acl");
    REQUIRE(r.errors.size() == 1);
    CHECK(r.errors[0] == RpConfigError::StaticGroupAclUnsupported);
    RpTable t;
    t.add_all(r.entries);
    CHECK(t.rp_for(a4("225.1.1.1")).is_unspecified());
}

TEST_CASE("a candidate RP row is skipped when disabled and may name an own interface") {
    CandidateRpRow off;
    off.address_or_interface = "10.0.2.2";
    CandidateRpRow by_addr;
    by_addr.status = true;
    by_addr.address_or_interface = "10.0.2.2";
    CandidateRpRow by_name;
    by_name.status = true;
    by_name.address_or_interface = "IF1";
    by_name.priority = 7;
    const IfaceAddressLookup lookup = [](std::string_view name) -> std::optional<Ipv4Address> {
        if (name == "IF1") return a4("10.0.1.1");
        return std::nullopt;
    };
    const RpReadResult r = read_candidate_rp({off, by_addr, by_name}, true, lookup);
    REQUIRE(r.entries.size() == 2);
    CHECK(r.entries[0].rp_addr == a4("10.0.2.2"));
    CHECK(r.entries[0].source == RpSource::Bootstrap);
    CHECK(r.entries[0].priority == 0);
    CHECK(r.entries[1].rp_addr == a4("10.0.1.1"));
    CHECK(r.entries[1].priority == 7);
    CHECK(r.errors.empty());

    // Auto-RP rows never read Priority.
    CandidateRpRow auto_row = by_name;
    const RpReadResult a = read_candidate_rp({auto_row}, false, lookup);
    REQUIRE(a.entries.size() == 1);
    CHECK(a.entries[0].source == RpSource::AutoRp);
    CHECK(a.entries[0].priority == 0);
}

TEST_CASE("an unresolvable candidate RP address is skipped with a reason") {
    CandidateRpRow row;
    row.status = true;
    row.address_or_interface = "IF9";
    const RpReadResult r =
        read_candidate_rp({row}, false, [](std::string_view) -> std::optional<Ipv4Address> { return std::nullopt; });
    CHECK(r.entries.empty());
    REQUIRE(r.errors.size() == 1);
    CHECK(r.errors[0] == RpConfigError::InvalidCandidateRpAddress);
}

TEST_CASE("selection: a longer prefix wins") {
    RpTable t;
    t.add(entry("224.0.0.0", 4, "10.0.2.2", RpSource::Static));
    t.add(entry("225.1.0.0", 16, "10.0.3.3", RpSource::Static));
    CHECK(t.rp_for(a4("225.1.1.1")) == a4("10.0.3.3"));
    CHECK(t.rp_for(a4("226.1.1.1")) == a4("10.0.2.2"));
}

TEST_CASE("selection: two static entries break the tie on the higher RP address") {
    RpTable t;
    t.add(entry("224.0.0.0", 4, "10.0.2.2", RpSource::Static));
    t.add(entry("224.0.0.0", 4, "10.0.9.9", RpSource::Static));
    CHECK(t.rp_for(a4("225.1.1.1")) == a4("10.0.9.9"));
    RpTable u;
    u.add(entry("224.0.0.0", 4, "10.0.9.9", RpSource::Static));
    u.add(entry("224.0.0.0", 4, "10.0.2.2", RpSource::Static));
    CHECK(u.rp_for(a4("225.1.1.1")) == a4("10.0.9.9"));
}

TEST_CASE("selection: a dynamic entry beats a static one without Override, and loses to one with") {
    RpTable t;
    t.add(entry("224.0.0.0", 4, "10.0.2.2", RpSource::Static, false));
    t.add(entry("224.0.0.0", 4, "10.0.3.3", RpSource::AutoRp));
    CHECK(t.rp_for(a4("225.1.1.1")) == a4("10.0.3.3"));

    RpTable u;
    u.add(entry("224.0.0.0", 4, "10.0.2.2", RpSource::Static, true));
    u.add(entry("224.0.0.0", 4, "10.0.3.3", RpSource::AutoRp));
    CHECK(u.rp_for(a4("225.1.1.1")) == a4("10.0.2.2"));

    // The same, with the entries read in the other order.
    RpTable v;
    v.add(entry("224.0.0.0", 4, "10.0.3.3", RpSource::AutoRp));
    v.add(entry("224.0.0.0", 4, "10.0.2.2", RpSource::Static, true));
    CHECK(v.rp_for(a4("225.1.1.1")) == a4("10.0.2.2"));
    RpTable w;
    w.add(entry("224.0.0.0", 4, "10.0.3.3", RpSource::AutoRp));
    w.add(entry("224.0.0.0", 4, "10.0.2.2", RpSource::Static, false));
    CHECK(w.rp_for(a4("225.1.1.1")) == a4("10.0.3.3"));
}

TEST_CASE("selection: auto-RP always beats bootstrap, and two auto entries use the address") {
    RpTable t;
    t.add(entry("224.0.0.0", 4, "10.0.2.2", RpSource::Bootstrap, false, 99));
    t.add(entry("224.0.0.0", 4, "10.0.1.1", RpSource::AutoRp));
    CHECK(t.rp_for(a4("225.1.1.1")) == a4("10.0.1.1"));
    RpTable u;
    u.add(entry("224.0.0.0", 4, "10.0.1.1", RpSource::AutoRp));
    u.add(entry("224.0.0.0", 4, "10.0.8.8", RpSource::AutoRp));
    CHECK(u.rp_for(a4("225.1.1.1")) == a4("10.0.8.8"));
}

TEST_CASE("selection: two bootstrap entries prefer the higher priority (deviation 26.3a)") {
    RpTable t;
    t.add(entry("224.0.0.0", 4, "10.0.2.2", RpSource::Bootstrap, false, 1));
    t.add(entry("224.0.0.0", 4, "10.0.3.3", RpSource::Bootstrap, false, 5));
    CHECK(t.rp_for(a4("225.1.1.1")) == a4("10.0.3.3"));

    // With the RFC switch, the lowest priority wins instead.
    RpTable u;
    RpSwitches sw;
    sw.rfc_bsr_priority = true;
    u.set_switches(sw);
    u.add(entry("224.0.0.0", 4, "10.0.2.2", RpSource::Bootstrap, false, 1));
    u.add(entry("224.0.0.0", 4, "10.0.3.3", RpSource::Bootstrap, false, 5));
    CHECK(u.rp_for(a4("225.1.1.1")) == a4("10.0.2.2"));
}

TEST_CASE("selection: equal bootstrap priorities break the tie on the hash, then the address") {
    RpTable t;
    t.add(entry("224.0.0.0", 4, "10.0.2.2", RpSource::Bootstrap, false, 1));
    t.add(entry("224.0.0.0", 4, "10.0.3.3", RpSource::Bootstrap, false, 1));
    const Ipv4Address g = a4("225.1.1.1");
    const std::uint32_t h2 = pim_hash(g, 0, a4("10.0.2.2"));
    const std::uint32_t h3 = pim_hash(g, 0, a4("10.0.3.3"));
    REQUIRE(h2 != h3);
    CHECK(t.rp_for(g) == (h3 > h2 ? a4("10.0.3.3") : a4("10.0.2.2")));
}

TEST_CASE("the PIM hash is the RFC 2362 formula and depends on the mask length") {
    const Ipv4Address g = a4("225.1.1.1");
    const Ipv4Address rp = a4("10.0.2.2");
    // Hand-computed from h(G,M,R) = (1103515245*((1103515245*(G&M)+12345) xor R)+12345) mod 2^31.
    auto expect = [](std::uint32_t masked_group, std::uint32_t rp_value) {
        const std::uint64_t a = 1103515245ull;
        const std::uint64_t c = 12345ull;
        const std::uint64_t mod = 1ull << 31;
        const std::uint64_t inner = (a * masked_group + c) % mod;
        return static_cast<std::uint32_t>((a * (inner ^ rp_value) + c) % mod);
    };
    // Mask length 0: the group is masked away entirely, which is OPNET's effective behaviour.
    CHECK(pim_hash(g, 0, rp) == expect(0, rp.value()));
    CHECK(pim_hash(a4("226.9.9.9"), 0, rp) == pim_hash(g, 0, rp));
    // A real mask length makes the group matter.
    CHECK(pim_hash(g, 32, rp) == expect(g.value(), rp.value()));
    CHECK(pim_hash(g, 32, rp) != pim_hash(a4("226.9.9.9"), 32, rp));
    CHECK(pim_hash(g, 16, rp) == expect(g.value() & 0xFFFF0000u, rp.value()));
    CHECK(pim_hash(g, 4, rp) == expect(g.value() & 0xF0000000u, rp.value()));
}

// Known answers, as literals, so the formula cannot drift. Each one was computed independently
// from the reference's arithmetic: every step in 32-bit unsigned, one trailing reduction mod
// 2^31.
TEST_CASE("the PIM hash matches its known answers") {
    struct Vector {
        std::string_view group;
        unsigned mask_length;
        std::string_view rp;
        std::uint32_t hash;
    };
    static constexpr Vector kVectors[] = {
        {"225.1.1.1", 32, "10.0.0.1", 1816684628u},
        {"239.192.0.5", 4, "192.168.1.1", 1877751057u},
        {"224.0.1.40", 8, "172.16.0.9", 1186157737u},
    };
    for (const Vector& v : kVectors) {
        INFO("h(" << v.group << ", /" << v.mask_length << ", " << v.rp << ")");
        CHECK(pim_hash(a4(v.group), v.mask_length, a4(v.rp)) == v.hash);
    }
}

// Two reviewers read the reduction of the inner product as observable -- one wanted it dropped,
// the other wanted it changed to a 32-bit mask -- and it is not: the inner value reaches the
// result only through `A * mixed + C (mod 2^31)`, and any modulus that is a multiple of 2^31
// moves `mixed` by a multiple of 2^31, which `A *` turns into a multiple of 2^31 that the final
// reduction removes. This samples the whole input space, including the half where bit 31 of the
// unreduced inner product is set, which is the only place the three could differ.
TEST_CASE("the PIM hash does not depend on how the inner product is reduced") {
    constexpr std::uint64_t kA = 1103515245ull;
    constexpr std::uint64_t kC = 12345ull;
    constexpr std::uint64_t kMod = 1ull << 31;
    const auto mask_of = [](unsigned bits) -> std::uint32_t {
        return bits == 0 ? 0u : (bits >= 32 ? 0xFFFFFFFFu : ~((1u << (32 - bits)) - 1u));
    };
    const auto reduce_31 = [&](std::uint32_t masked, std::uint32_t rp) {
        const std::uint64_t inner = (kA * masked + kC) % kMod;
        return static_cast<std::uint32_t>((kA * (inner ^ rp) + kC) % kMod);
    };
    const auto reduce_none = [&](std::uint32_t masked, std::uint32_t rp) {
        const std::uint64_t inner = kA * masked + kC;
        return static_cast<std::uint32_t>((kA * (inner ^ rp) + kC) % kMod);
    };

    // A fixed, deterministic sweep: no std::random_device, no wall clock.
    std::uint64_t state = 0x9e3779b97f4a7c15ull;
    const auto next = [&state] {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return static_cast<std::uint32_t>(state >> 16);
    };
    constexpr unsigned kLengths[] = {0, 1, 4, 8, 13, 16, 24, 30, 31, 32};
    std::size_t bit31_set = 0;
    for (int i = 0; i < 20000; ++i) {
        const std::uint32_t g = next();
        const std::uint32_t rp = next();
        const unsigned bits = kLengths[static_cast<std::size_t>(i) % std::size(kLengths)];
        const std::uint32_t masked = g & mask_of(bits);
        if (((kA * masked + kC) >> 31) & 1u) ++bit31_set;
        const std::uint32_t h = pim_hash(Ipv4Address{g}, bits, Ipv4Address{rp});
        REQUIRE(h == reduce_31(masked, rp));
        REQUIRE(h == reduce_none(masked, rp));
        REQUIRE(h < kMod);
    }
    // The case the two findings turned on has to be well represented, or the sweep proves little.
    CHECK(bit31_set > 5000);
}

TEST_CASE("the effective hash mask length is 0 unless the RFC switch is on (spec 17.3)") {
    RpTable t;
    t.set_hash_mask_length(30);
    CHECK(t.hash_mask_length() == 0);
    RpSwitches sw;
    sw.rfc_bsr_priority = true;
    t.set_switches(sw);
    CHECK(t.hash_mask_length() == 30);
}

TEST_CASE("the memo cache answers from one scan per group, including the 'no RP' answer") {
    RpTable t;
    t.add(entry("225.1.0.0", 16, "10.0.2.2", RpSource::Static));
    CHECK(t.scans() == 0);
    CHECK(t.rp_for(a4("225.1.1.1")) == a4("10.0.2.2"));
    CHECK(t.scans() == 1);
    CHECK(t.rp_for(a4("225.1.1.1")) == a4("10.0.2.2"));
    CHECK(t.scans() == 1);
    CHECK(t.memoised(a4("225.1.1.1")));
    // A group with no RP: exactly one scan, and the "invalid" answer is cached too.
    CHECK(t.rp_for(a4("226.1.1.1")).is_unspecified());
    CHECK(t.scans() == 2);
    CHECK(t.rp_for(a4("226.1.1.1")).is_unspecified());
    CHECK(t.scans() == 2);
    CHECK(t.memoised(a4("226.1.1.1")));
    CHECK_FALSE(t.known(a4("226.1.1.1")));
}

TEST_CASE("selected_entry reports which row the selection chose") {
    RpTable t;
    t.add(entry("224.0.0.0", 4, "10.0.2.2", RpSource::Static));
    t.add(entry("225.1.0.0", 16, "10.0.3.3", RpSource::AutoRp));
    const RpInfo* e = t.selected_entry(a4("225.1.1.1"));
    REQUIRE(e != nullptr);
    CHECK(e->rp_addr == a4("10.0.3.3"));
    CHECK(e->source == RpSource::AutoRp);
    CHECK(t.selected_entry(a4("10.0.0.1")) == nullptr);
}

TEST_CASE("the source classification helpers rank ConfObject like Static") {
    CHECK(rp_source_is_static(RpSource::Static));
    CHECK(rp_source_is_static(RpSource::ConfObject));
    CHECK_FALSE(rp_source_is_static(RpSource::AutoRp));
    CHECK(rp_source_is_dynamic(RpSource::AutoRp));
    CHECK(rp_source_is_dynamic(RpSource::Bootstrap));
    CHECK_FALSE(rp_source_is_dynamic(RpSource::Static));

    RpTable t;
    t.add(entry("224.0.0.0", 4, "10.0.2.2", RpSource::ConfObject, false));
    t.add(entry("224.0.0.0", 4, "10.0.3.3", RpSource::AutoRp));
    CHECK(t.rp_for(a4("225.1.1.1")) == a4("10.0.3.3"));
}
