#pragma once
#include <compare>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>

#include "netlab/netaddr/error.hpp"
#include "netlab/netaddr/hash.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/netaddr/ipv6.hpp"

namespace netlab::netaddr {

// CIDR prefix over an address type A (Ipv4Address or Ipv6Address). Always normalised: host bits
// are zero and length <= A::bits, so equality is structural.
template <class A>
class Prefix {
public:
    using Address = A;
    static constexpr unsigned max_length = A::bits;

    constexpr Prefix() = default;  // the default route: ::/0 or 0.0.0.0/0
    // Normalising constructor: masks host bits, clamps len to max_length.
    constexpr Prefix(const A& addr, unsigned len)
        : net_(addr.masked(len > max_length ? max_length : len)),
          len_(static_cast<std::uint8_t>(len > max_length ? max_length : len)) {}
    // Host route a/32 or a/128.
    static constexpr Prefix host(const A& addr) { return Prefix{addr, max_length}; }
    // Strict factory: nullopt if len is too large or host bits are set.
    static constexpr std::optional<Prefix> make(const A& addr, unsigned len) {
        if (len > max_length || addr.masked(len) != addr) return std::nullopt;
        return Prefix{addr, len};
    }
    static constexpr Prefix default_route() { return Prefix{}; }

    // "addr/len" with a strict address and a decimal length without leading zeros; host bits set
    // is an error (use the constructor to normalise). IPv4 also accepts "addr/m.m.m.m" with a
    // contiguous dotted mask.
    static Parsed<Prefix> parse(std::string_view s);
    std::string to_string() const;

    constexpr const A& network() const { return net_; }
    constexpr unsigned length() const { return len_; }
    constexpr A mask() const { return A::from_mask_length(len_); }
    constexpr A hostmask() const { return ~mask(); }
    // Highest address of the block (the directed broadcast for IPv4).
    constexpr A last_address() const { return net_ | hostmask(); }
    constexpr bool is_host() const { return len_ == max_length; }
    constexpr bool is_default() const { return len_ == 0; }

    constexpr bool contains(const A& a) const { return a.matches(net_, len_); }
    constexpr bool contains(const Prefix& o) const { return o.len_ >= len_ && o.net_.matches(net_, len_); }
    constexpr bool more_specific_than(const Prefix& o) const { return len_ > o.len_; }

    // The prefix one bit shorter (nullopt for the default route).
    constexpr std::optional<Prefix> parent() const {
        if (len_ == 0) return std::nullopt;
        return Prefix{net_, len_ - 1u};
    }
    // The two halves (nullopt for a host prefix).
    constexpr std::optional<Prefix> child(bool high_half) const {
        if (len_ >= max_length) return std::nullopt;
        if (!high_half) return Prefix{net_, len_ + 1u};
        A bitmask = A::from_mask_length(len_ + 1u) & ~A::from_mask_length(len_);
        return Prefix{net_ | bitmask, len_ + 1u};
    }
    // Supernet of two sibling prefixes (same length > 0, differing only in the last bit).
    static constexpr std::optional<Prefix> aggregate(const Prefix& a, const Prefix& b) {
        if (a.len_ != b.len_ || a.len_ == 0 || a == b) return std::nullopt;
        Prefix p{a.net_, a.len_ - 1u};
        return p.contains(b) ? std::optional<Prefix>{p} : std::nullopt;
    }
    // Smallest prefix covering both.
    static constexpr Prefix common(const Prefix& a, const Prefix& b) {
        unsigned c = A::common_prefix_length(a.net_, b.net_);
        unsigned len = c;
        if (a.len_ < len) len = a.len_;
        if (b.len_ < len) len = b.len_;
        return Prefix{a.net_, len};
    }

    // Total order: by network address, then by length (so a parent sorts just before its children
    // that share its network address).
    friend constexpr auto operator<=>(const Prefix&, const Prefix&) = default;
    friend constexpr std::uint64_t hash_value(const Prefix& p) {
        return StableHasher{hash_value(p.net_)}.add_byte(p.len_).finish();
    }

private:
    A net_{};
    std::uint8_t len_ = 0;
};

// Comparator for "longest prefix wins" orderings (e.g. a std::set of candidate routes).
template <class A>
struct MoreSpecificFirst {
    constexpr bool operator()(const Prefix<A>& a, const Prefix<A>& b) const {
        if (a.length() != b.length()) return a.length() > b.length();
        return a.network() < b.network();
    }
};

using Ipv4Prefix = Prefix<Ipv4Address>;
using Ipv6Prefix = Prefix<Ipv6Address>;

extern template class Prefix<Ipv4Address>;
extern template class Prefix<Ipv6Address>;

}  // namespace netlab::netaddr

template <class A>
struct std::formatter<netlab::netaddr::Prefix<A>> : std::formatter<std::string_view> {
    template <class Ctx>
    auto format(const netlab::netaddr::Prefix<A>& p, Ctx& ctx) const {
        return std::formatter<std::string_view>::format(p.to_string(), ctx);
    }
};
