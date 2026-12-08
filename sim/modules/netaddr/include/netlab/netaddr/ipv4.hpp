#pragma once
#include <array>
#include <bit>
#include <compare>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>

#include "netlab/netaddr/error.hpp"
#include "netlab/netaddr/hash.hpp"

namespace netlab::netaddr {

class Ipv4Address {
public:
    static constexpr unsigned bits = 32;

    constexpr Ipv4Address() = default;
    constexpr explicit Ipv4Address(std::uint32_t host_order) : v_(host_order) {}
    constexpr Ipv4Address(std::uint8_t a, std::uint8_t b, std::uint8_t c, std::uint8_t d)
        : v_((static_cast<std::uint32_t>(a) << 24) | (static_cast<std::uint32_t>(b) << 16) |
             (static_cast<std::uint32_t>(c) << 8) | d) {}

    constexpr std::uint32_t to_uint32() const { return v_; }
    constexpr std::array<std::uint8_t, 4> octets() const {
        return {static_cast<std::uint8_t>(v_ >> 24), static_cast<std::uint8_t>(v_ >> 16),
                static_cast<std::uint8_t>(v_ >> 8), static_cast<std::uint8_t>(v_)};
    }

    // Strict dotted decimal: exactly four decimal octets 0..255, no leading zeros ("01" rejected),
    // no whitespace, no shorthand forms ("10.1" or "0x0a" are rejected).
    static Parsed<Ipv4Address> parse(std::string_view s);
    std::string to_string() const;

    static constexpr Ipv4Address unspecified() { return Ipv4Address{}; }
    static constexpr Ipv4Address limited_broadcast() { return Ipv4Address{0xffffffffu}; }
    static constexpr Ipv4Address all_ones() { return limited_broadcast(); }
    static constexpr Ipv4Address loopback() { return Ipv4Address{127, 0, 0, 1}; }

    constexpr bool is_unspecified() const { return v_ == 0; }
    constexpr bool is_limited_broadcast() const { return v_ == 0xffffffffu; }
    constexpr bool is_loopback() const { return (v_ >> 24) == 127; }
    constexpr bool is_multicast() const { return (v_ >> 28) == 0xe; }  // 224.0.0.0/4
    constexpr bool is_link_local() const { return (v_ >> 16) == 0xa9fe; }  // 169.254.0.0/16
    constexpr bool is_private() const {  // RFC 1918
        return (v_ >> 24) == 10 || (v_ >> 20) == 0xac1 || (v_ >> 16) == 0xc0a8;
    }
    constexpr bool is_reserved() const { return (v_ >> 28) == 0xf && !is_limited_broadcast(); }  // 240.0.0.0/4
    // Link-local multicast 224.0.0.0/24 (never forwarded).
    constexpr bool is_local_network_control_multicast() const { return (v_ >> 8) == 0xe00000; }

    // Classful view (still used by legacy models for default masks and router-id heuristics).
    enum class Class : std::uint8_t { A, B, C, D, E };
    constexpr Class address_class() const {
        if ((v_ >> 31) == 0) return Class::A;
        if ((v_ >> 30) == 0b10) return Class::B;
        if ((v_ >> 29) == 0b110) return Class::C;
        if ((v_ >> 28) == 0b1110) return Class::D;
        return Class::E;
    }
    // 8/16/24 for A/B/C; nullopt for D/E (no natural mask).
    constexpr std::optional<unsigned> classful_mask_length() const {
        switch (address_class()) {
            case Class::A: return 8u;
            case Class::B: return 16u;
            case Class::C: return 24u;
            default: return std::nullopt;
        }
    }

    // --- bit level helpers used by Prefix<> and LpmTable<> ---
    // Mask with the top `len` bits set (len 0..32).
    static constexpr std::uint32_t mask_bits(unsigned len) {
        return len == 0 ? 0u : (len >= 32 ? 0xffffffffu : ~(0xffffffffu >> len));
    }
    static constexpr Ipv4Address from_mask_length(unsigned len) { return Ipv4Address{mask_bits(len)}; }
    // Bit i counting from the most significant (i = 0) side.
    constexpr bool bit(unsigned i) const { return ((v_ >> (31 - i)) & 1u) != 0; }
    constexpr Ipv4Address masked(unsigned len) const { return Ipv4Address{v_ & mask_bits(len)}; }
    constexpr bool matches(const Ipv4Address& network, unsigned len) const {
        return ((v_ ^ network.v_) & mask_bits(len)) == 0;
    }
    static constexpr unsigned common_prefix_length(const Ipv4Address& a, const Ipv4Address& b) {
        return static_cast<unsigned>(std::countl_zero(a.v_ ^ b.v_));
    }
    // Contiguous-mask check: returns the length if `*this` is a valid mask (1...10...0), else nullopt.
    constexpr std::optional<unsigned> mask_length() const {
        unsigned ones = static_cast<unsigned>(std::countl_one(v_));
        return mask_bits(ones) == v_ ? std::optional<unsigned>{ones} : std::nullopt;
    }

    constexpr Ipv4Address operator&(const Ipv4Address& o) const { return Ipv4Address{v_ & o.v_}; }
    constexpr Ipv4Address operator|(const Ipv4Address& o) const { return Ipv4Address{v_ | o.v_}; }
    constexpr Ipv4Address operator~() const { return Ipv4Address{~v_}; }
    // Next / previous address (wraps at the ends).
    constexpr Ipv4Address next() const { return Ipv4Address{v_ + 1u}; }
    constexpr Ipv4Address prev() const { return Ipv4Address{v_ - 1u}; }

    friend constexpr auto operator<=>(const Ipv4Address&, const Ipv4Address&) = default;
    friend constexpr std::uint64_t hash_value(const Ipv4Address& a) {
        return StableHasher{0x495034ULL}.add_u32(a.v_).finish();  // tag 'IP4'
    }

private:
    std::uint32_t v_ = 0;
};

}  // namespace netlab::netaddr

template <>
struct std::formatter<netlab::netaddr::Ipv4Address> : std::formatter<std::string_view> {
    template <class Ctx>
    auto format(const netlab::netaddr::Ipv4Address& a, Ctx& ctx) const {
        return std::formatter<std::string_view>::format(a.to_string(), ctx);
    }
};
