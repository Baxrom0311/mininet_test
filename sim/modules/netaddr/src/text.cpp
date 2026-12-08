// Text parsers and formatters for the value types. All parsers are strict: they accept exactly the
// grammar documented in the headers and report the offset of the first offending character.
#include <charconv>
#include <cstring>
#include <string>

#include "netlab/netaddr/ids.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/netaddr/ipv6.hpp"
#include "netlab/netaddr/mac.hpp"
#include "netlab/netaddr/prefix.hpp"

namespace netlab::netaddr {
namespace {

constexpr int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
constexpr bool is_digit(char c) { return c >= '0' && c <= '9'; }

// Parses a decimal number at s[pos..] without sign or leading zeros, stopping at the first
// non-digit. On success advances pos. `max` bounds the value.
Parsed<std::uint32_t> parse_decimal(std::string_view s, std::size_t& pos, std::uint32_t max) {
    std::size_t start = pos;
    if (start >= s.size()) return parse_fail(ParseErrc::too_short, start);
    if (!is_digit(s[start])) return parse_fail(ParseErrc::invalid_character, start);
    if (s[start] == '0' && start + 1 < s.size() && is_digit(s[start + 1]))
        return parse_fail(ParseErrc::invalid_character, start + 1);  // leading zero
    std::uint64_t v = 0;
    std::size_t i = start;
    while (i < s.size() && is_digit(s[i])) {
        v = v * 10 + static_cast<std::uint64_t>(s[i] - '0');
        if (v > max) return parse_fail(ParseErrc::out_of_range, start);
        ++i;
    }
    pos = i;
    return static_cast<std::uint32_t>(v);
}

// Whole-string decimal in [0, max].
Parsed<std::uint32_t> parse_decimal_all(std::string_view s, std::uint32_t max) {
    if (s.empty()) return parse_fail(ParseErrc::empty, 0);
    std::size_t pos = 0;
    auto v = parse_decimal(s, pos, max);
    if (!v) return v;
    if (pos != s.size()) return parse_fail(ParseErrc::invalid_character, pos);
    return v;
}

// Dotted quad at s[pos..]; stops after the fourth octet.
Parsed<std::uint32_t> parse_dotted_quad(std::string_view s, std::size_t& pos) {
    std::uint32_t v = 0;
    for (int i = 0; i < 4; ++i) {
        if (i > 0) {
            if (pos >= s.size()) return parse_fail(ParseErrc::too_short, pos);
            if (s[pos] != '.') return parse_fail(ParseErrc::invalid_character, pos);
            ++pos;
        }
        auto o = parse_decimal(s, pos, 255);
        if (!o) return std::unexpected(o.error());
        v = (v << 8) | *o;
    }
    return v;
}

std::string dotted_quad(std::uint32_t v) {
    char buf[16];
    auto* p = buf;
    for (int i = 3; i >= 0; --i) {
        auto r = std::to_chars(p, buf + sizeof buf, (v >> (8 * i)) & 0xffu);
        p = r.ptr;
        if (i > 0) *p++ = '.';
    }
    return std::string(buf, static_cast<std::size_t>(p - buf));
}

void append_hex_byte(std::string& out, std::uint8_t b, bool upper) {
    const char* digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    out.push_back(digits[b >> 4]);
    out.push_back(digits[b & 0xf]);
}

}  // namespace

// ---------------------------------------------------------------- MacAddress

Parsed<MacAddress> MacAddress::parse(std::string_view s) {
    if (s.empty()) return parse_fail(ParseErrc::empty, 0);
    MacAddress::Bytes out{};
    auto read_hex_byte = [&](std::size_t pos) -> Parsed<std::uint8_t> {
        if (pos + 2 > s.size()) return parse_fail(ParseErrc::too_short, s.size());
        int hi = hex_value(s[pos]), lo = hex_value(s[pos + 1]);
        if (hi < 0) return parse_fail(ParseErrc::invalid_character, pos);
        if (lo < 0) return parse_fail(ParseErrc::invalid_character, pos + 1);
        return static_cast<std::uint8_t>(hi * 16 + lo);
    };
    // The form is chosen by the first non-hex character: ':' or '-' (six 2-digit groups), '.' (three
    // 4-digit groups), none (twelve bare digits). Anything else is an invalid character there.
    std::size_t first_sep = 0;
    while (first_sep < s.size() && hex_value(s[first_sep]) >= 0) ++first_sep;
    char sep = first_sep < s.size() ? s[first_sep] : '\0';
    if (sep != '\0' && sep != ':' && sep != '-' && sep != '.') return parse_fail(ParseErrc::invalid_character, first_sep);
    const std::size_t group_bytes = sep == '.' ? 2 : (sep == '\0' ? 6 : 1);
    const std::size_t groups = 6 / group_bytes;
    std::size_t pos = 0;
    for (std::size_t g = 0; g < groups; ++g) {
        if (g > 0) {
            if (pos >= s.size()) return parse_fail(ParseErrc::too_short, pos);
            if (s[pos] != sep) return parse_fail(ParseErrc::bad_separator, pos);
            ++pos;
        }
        for (std::size_t k = 0; k < group_bytes; ++k) {
            auto b = read_hex_byte(pos);
            if (!b) return std::unexpected(b.error());
            out[g * group_bytes + k] = *b;
            pos += 2;
        }
    }
    if (pos != s.size()) return parse_fail(ParseErrc::too_long, pos);
    return MacAddress{out};
}

std::string MacAddress::to_string(char sep, bool upper) const {
    std::string out;
    out.reserve(17);
    for (std::size_t i = 0; i < 6; ++i) {
        if (i > 0) {
            if (sep == '.') {
                if (i % 2 == 0) out.push_back('.');
            } else if (sep != '\0') {
                out.push_back(sep);
            }
        }
        append_hex_byte(out, b_[i], upper);
    }
    return out;
}

// ---------------------------------------------------------------- Ipv4Address

Parsed<Ipv4Address> Ipv4Address::parse(std::string_view s) {
    if (s.empty()) return parse_fail(ParseErrc::empty, 0);
    std::size_t pos = 0;
    auto v = parse_dotted_quad(s, pos);
    if (!v) return std::unexpected(v.error());
    if (pos != s.size()) return parse_fail(ParseErrc::invalid_character, pos);
    return Ipv4Address{*v};
}

std::string Ipv4Address::to_string() const { return dotted_quad(v_); }

// ---------------------------------------------------------------- Ipv6Address

Parsed<Ipv6Address> Ipv6Address::parse(std::string_view s) {
    if (s.empty()) return parse_fail(ParseErrc::empty, 0);
    // Groups before "::" go to head, after it to tail. An embedded IPv4 counts as two groups.
    std::uint16_t head[8]{}, tail[8]{};
    int nhead = 0, ntail = 0;
    bool seen_gap = false;
    std::size_t pos = 0;

    auto push = [&](std::uint16_t g, std::size_t at) -> Parsed<void> {
        if (nhead + ntail >= 8) return parse_fail(ParseErrc::too_long, at);
        if (seen_gap) tail[ntail++] = g;
        else head[nhead++] = g;
        return {};
    };

    if (s.starts_with("::")) {
        seen_gap = true;
        pos = 2;
    } else if (s[0] == ':') {
        return parse_fail(ParseErrc::bad_separator, 0);
    }
    while (pos < s.size()) {
        std::size_t start = pos;
        // Is this group an embedded dotted quad? Decide by looking for a '.' before the next ':'.
        std::size_t scan = pos;
        bool dotted = false;
        while (scan < s.size() && s[scan] != ':') {
            if (s[scan] == '.') {
                dotted = true;
                break;
            }
            ++scan;
        }
        if (dotted) {
            auto v4 = parse_dotted_quad(s, pos);
            if (!v4) return std::unexpected(v4.error());
            if (pos != s.size()) return parse_fail(ParseErrc::invalid_character, pos);
            if (auto r = push(static_cast<std::uint16_t>(*v4 >> 16), start); !r) return std::unexpected(r.error());
            if (auto r = push(static_cast<std::uint16_t>(*v4), start); !r) return std::unexpected(r.error());
            break;
        }
        // Hex group, 1..4 digits.
        unsigned g = 0;
        int ndig = 0;
        while (pos < s.size() && hex_value(s[pos]) >= 0) {
            if (++ndig > 4) return parse_fail(ParseErrc::out_of_range, start);
            g = g * 16 + static_cast<unsigned>(hex_value(s[pos]));
            ++pos;
        }
        if (ndig == 0) {
            if (pos < s.size() && s[pos] == '%') return parse_fail(ParseErrc::unsupported_form, pos);
            return parse_fail(pos < s.size() && s[pos] == ':' ? ParseErrc::bad_separator : ParseErrc::invalid_character, pos);
        }
        if (auto r = push(static_cast<std::uint16_t>(g), start); !r) return std::unexpected(r.error());
        if (pos == s.size()) break;
        if (s[pos] == '%') return parse_fail(ParseErrc::unsupported_form, pos);
        if (s[pos] != ':') return parse_fail(ParseErrc::invalid_character, pos);
        ++pos;
        if (pos < s.size() && s[pos] == ':') {
            if (seen_gap) return parse_fail(ParseErrc::bad_separator, pos);  // second "::"
            seen_gap = true;
            ++pos;
            if (pos == s.size()) break;
        } else if (pos == s.size()) {
            return parse_fail(ParseErrc::bad_separator, pos - 1);  // trailing single ':'
        }
    }
    int n = nhead + ntail;
    if (!seen_gap && n != 8) return parse_fail(n < 8 ? ParseErrc::too_short : ParseErrc::too_long, s.size());
    if (seen_gap && n > 7) return parse_fail(ParseErrc::too_long, s.size());  // "::" must stand for >= 1 group
    Hextets h{};
    for (int i = 0; i < nhead; ++i) h[static_cast<std::size_t>(i)] = head[i];
    for (int i = 0; i < ntail; ++i) h[static_cast<std::size_t>(8 - ntail + i)] = tail[i];
    return from_hextets(h);
}

std::string Ipv6Address::to_string() const {
    auto h = hextets();
    std::string out;
    out.reserve(40);
    // Mixed notation for IPv4-mapped addresses (RFC 5952 5).
    if (is_ipv4_mapped()) {
        out = "::ffff:";
        out += dotted_quad(static_cast<std::uint32_t>(low64()));
        return out;
    }
    // Longest run of zero groups, length >= 2, first on ties.
    int best_start = -1, best_len = 0;
    for (int i = 0; i < 8;) {
        if (h[static_cast<std::size_t>(i)] != 0) {
            ++i;
            continue;
        }
        int j = i;
        while (j < 8 && h[static_cast<std::size_t>(j)] == 0) ++j;
        if (j - i > best_len) {
            best_start = i;
            best_len = j - i;
        }
        i = j;
    }
    if (best_len < 2) best_start = -1;
    char buf[8];
    for (int i = 0; i < 8; ++i) {
        if (i == best_start) {
            out += "::";
            i += best_len - 1;
            continue;
        }
        if (i > 0 && !(best_start >= 0 && i == best_start + best_len)) out.push_back(':');
        auto r = std::to_chars(buf, buf + sizeof buf, h[static_cast<std::size_t>(i)], 16);
        out.append(buf, static_cast<std::size_t>(r.ptr - buf));
    }
    return out;
}

std::string Ipv6Address::to_full_string() const {
    std::string out;
    out.reserve(39);
    for (std::size_t i = 0; i < 16; ++i) {
        if (i > 0 && i % 2 == 0) out.push_back(':');
        append_hex_byte(out, b_[i], false);
    }
    return out;
}

// ---------------------------------------------------------------- Prefix<A>

template <class A>
Parsed<Prefix<A>> Prefix<A>::parse(std::string_view s) {
    if (s.empty()) return parse_fail(ParseErrc::empty, 0);
    auto slash = s.find('/');
    if (slash == std::string_view::npos) return parse_fail(ParseErrc::bad_prefix_length, s.size());
    auto addr = A::parse(s.substr(0, slash));
    if (!addr) return std::unexpected(addr.error());
    std::string_view len_text = s.substr(slash + 1);
    unsigned len = 0;
    if constexpr (std::is_same_v<A, Ipv4Address>) {
        if (len_text.find('.') != std::string_view::npos) {
            auto m = Ipv4Address::parse(len_text);
            if (!m) return parse_fail(m.error().code, slash + 1 + m.error().offset);
            auto ml = m->mask_length();
            if (!ml) return parse_fail(ParseErrc::non_contiguous_mask, slash + 1);
            len = *ml;
        } else {
            auto l = parse_decimal_all(len_text, max_length);
            if (!l) return parse_fail(ParseErrc::bad_prefix_length, slash + 1 + l.error().offset);
            len = *l;
        }
    } else {
        auto l = parse_decimal_all(len_text, max_length);
        if (!l) return parse_fail(ParseErrc::bad_prefix_length, slash + 1 + l.error().offset);
        len = *l;
    }
    if (addr->masked(len) != *addr) return parse_fail(ParseErrc::host_bits_set, 0);
    return Prefix{*addr, len};
}

template <class A>
std::string Prefix<A>::to_string() const {
    std::string out = net_.to_string();
    out.push_back('/');
    char buf[4];
    auto r = std::to_chars(buf, buf + sizeof buf, len_);
    out.append(buf, static_cast<std::size_t>(r.ptr - buf));
    return out;
}

template class Prefix<Ipv4Address>;
template class Prefix<Ipv6Address>;

// ---------------------------------------------------------------- small ids

Parsed<Port> Port::parse(std::string_view s) {
    auto v = parse_decimal_all(s, 65535);
    if (!v) return std::unexpected(v.error());
    return Port{static_cast<std::uint16_t>(*v)};
}
std::string Port::to_string() const { return std::to_string(v_); }

Parsed<VlanId> VlanId::parse(std::string_view s) {
    auto v = parse_decimal_all(s, 4095);
    if (!v) return std::unexpected(v.error());
    return VlanId{static_cast<std::uint16_t>(*v)};
}
std::string VlanId::to_string() const { return std::to_string(v_); }

Parsed<Asn> Asn::parse(std::string_view s) {
    if (s.empty()) return parse_fail(ParseErrc::empty, 0);
    auto dot = s.find('.');
    if (dot == std::string_view::npos) {
        auto v = parse_decimal_all(s, 0xffffffffu);
        if (!v) return std::unexpected(v.error());
        return Asn{*v};
    }
    auto hi = parse_decimal_all(s.substr(0, dot), 65535);
    if (!hi) return std::unexpected(hi.error());
    auto lo = parse_decimal_all(s.substr(dot + 1), 65535);
    if (!lo) return parse_fail(lo.error().code, dot + 1 + lo.error().offset);
    return Asn{(*hi << 16) | *lo};
}
std::string Asn::to_string() const { return std::to_string(v_); }
std::string Asn::to_asdot_string() const { return std::to_string(high()) + "." + std::to_string(low()); }

Parsed<RouterId> RouterId::parse(std::string_view s) {
    auto a = Ipv4Address::parse(s);
    if (!a) return std::unexpected(a.error());
    return RouterId{*a};
}
std::string RouterId::to_string() const { return dotted_quad(v_); }

}  // namespace netlab::netaddr
