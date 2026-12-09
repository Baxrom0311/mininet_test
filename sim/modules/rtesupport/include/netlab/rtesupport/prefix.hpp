#pragma once
// The family-generic prefix key of the common route table (spec 6.1, 6.3): the table has one
// Patricia tree per address family (IPv4 with 32-bit keys, IPv6 with 128-bit keys) and every
// operation is family-generic, the IPv4-only forms being thin wrappers.
//
// The key keeps the address UNMASKED, because a default-network candidate's key is
// `<network>/0` -- the network address with a zero-length mask (spec 10.4) -- and rule 4 of the
// gateway-of-last-resort comparison tells two such candidates apart by that address.
#include <compare>
#include <cstdint>
#include <string>

#include "netlab/netaddr/ipv4.hpp"
#include "netlab/netaddr/ipv6.hpp"

namespace netlab::rtesupport {

enum class Family : std::uint8_t { Ipv4 = 0, Ipv6 = 1 };
inline constexpr std::size_t kNumFamilies = 2;
inline constexpr unsigned family_bits(Family f) { return f == Family::Ipv4 ? 32u : 128u; }

struct Address;

struct Prefix {
    Family family = Family::Ipv4;
    netaddr::Ipv4Address a4{};
    netaddr::Ipv6Address a6{};
    unsigned len = 0;

    static Prefix v4(netaddr::Ipv4Prefix p) {
        Prefix r;
        r.family = Family::Ipv4;
        r.a4 = p.network();
        r.len = p.length();
        return r;
    }
    // The unmasked form: used for a default-network candidate's `<network>/0` key.
    static Prefix v4_raw(netaddr::Ipv4Address a, unsigned len) {
        Prefix r;
        r.family = Family::Ipv4;
        r.a4 = a;
        r.len = len;
        return r;
    }
    static Prefix v6(netaddr::Ipv6Prefix p) {
        Prefix r;
        r.family = Family::Ipv6;
        r.a6 = p.network();
        r.len = p.length();
        return r;
    }

    bool valid() const { return len <= family_bits(family); }
    bool is_default() const { return len == 0; }
    bool is_host() const { return len == family_bits(family); }
    netaddr::Ipv4Prefix as_v4() const { return netaddr::Ipv4Prefix{a4, len}; }
    netaddr::Ipv6Prefix as_v6() const { return netaddr::Ipv6Prefix{a6, len}; }
    // The tree key: the address masked to `len`.
    Prefix masked() const {
        Prefix r = *this;
        if (family == Family::Ipv4) {
            r.a4 = as_v4().network();
        } else {
            r.a6 = as_v6().network();
        }
        return r;
    }
    bool contains(netaddr::Ipv4Address a) const { return family == Family::Ipv4 && as_v4().contains(a); }
    bool contains(const netaddr::Ipv6Address& a) const { return family == Family::Ipv6 && as_v6().contains(a); }
    // The family-generic form: false for an address of the other family or an invalid one.
    bool contains_address(const Address& a) const;

    std::string to_string() const {
        if (family == Family::Ipv4) return a4.to_string() + "/" + std::to_string(len);
        return a6.to_string() + "/" + std::to_string(len);
    }

    // Total order: family, then address, then length. Deterministic and independent of
    // insertion order, which is what the export walk and the candidate comparison need.
    friend std::strong_ordering operator<=>(const Prefix& a, const Prefix& b) {
        if (auto c = a.family <=> b.family; c != std::strong_ordering::equal) return c;
        if (a.family == Family::Ipv4) {
            if (auto c = a.a4 <=> b.a4; c != std::strong_ordering::equal) return c;
        } else {
            if (auto c = a.a6 <=> b.a6; c != std::strong_ordering::equal) return c;
        }
        return a.len <=> b.len;
    }
    friend bool operator==(const Prefix& a, const Prefix& b) {
        return (a <=> b) == std::strong_ordering::equal;
    }
};

// A family-generic address, for next hops and lookups.
struct Address {
    Family family = Family::Ipv4;
    netaddr::Ipv4Address a4{};
    netaddr::Ipv6Address a6{};

    static Address v4(netaddr::Ipv4Address a) {
        Address r;
        r.family = Family::Ipv4;
        r.a4 = a;
        return r;
    }
    static Address v6(const netaddr::Ipv6Address& a) {
        Address r;
        r.family = Family::Ipv6;
        r.a6 = a;
        return r;
    }
    // "Invalid address": a route over a tunnel or Null0 carries no next hop (spec 6.3). The
    // IPv4 invalid-address literal is the unspecified address, as in the real model.
    bool valid() const { return family == Family::Ipv4 ? !a4.is_unspecified() : !a6.is_unspecified(); }
    std::string to_string() const { return family == Family::Ipv4 ? a4.to_string() : a6.to_string(); }
    friend std::strong_ordering operator<=>(const Address& a, const Address& b) {
        if (auto c = a.family <=> b.family; c != std::strong_ordering::equal) return c;
        if (a.family == Family::Ipv4) return a.a4 <=> b.a4;
        return a.a6 <=> b.a6;
    }
    friend bool operator==(const Address& a, const Address& b) { return (a <=> b) == std::strong_ordering::equal; }
};

inline bool Prefix::contains_address(const Address& a) const {
    if (a.family != family || !a.valid()) return false;
    return family == Family::Ipv4 ? contains(a.a4) : contains(a.a6);
}

// The natural (classful) network of an IPv4 address, and whether the address is classful, i.e.
// is the network address of its own class (spec 10.4).
netaddr::Ipv4Prefix classful_network(netaddr::Ipv4Address a);
bool is_classful_network(netaddr::Ipv4Address a);

}  // namespace netlab::rtesupport
