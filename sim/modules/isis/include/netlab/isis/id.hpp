#pragma once
// IS-IS identifiers (spec-isis.md section 3): system ids, area ids, LAN ids and LSP ids.
//
// OPNET keeps an identifier as an upper-case hex character string plus a modelled length in
// bytes (half the number of characters). We keep the bytes and render the hex on demand: the
// lexicographic order of the hex string is exactly the byte-wise order, because the hex digits
// 0-9A-F ascend in ASCII, so every comparison the model makes with `strncmp` is reproduced.
//
// The comparison semantics are the single easiest thing to get wrong in a port:
//   * `compare(a, b, len)` compares only the first `len` BYTES; `len == kDefaultIdLen` means
//     "as far as the shorter id goes", so two ids of different length where one is a prefix of
//     the other compare EQUAL. That is load-bearing (spec 3.1, 12.3, 14.1).
//   * `compare_with_length(a, b)` compares the LENGTHS first and only then the bytes. That, not
//     `compare`, is what orders the LSP database (spec 11.1).
#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/isis/const.hpp"

namespace netlab::isis {

// 16 bytes is the longest identifier the model can build: an area id of 32 hex characters.
inline constexpr std::size_t kIdCapacity = 16;

class Id {
public:
    Id() = default;
    Id(const std::uint8_t* bytes, std::size_t len) {
        len_ = static_cast<std::uint8_t>(len > kIdCapacity ? kIdCapacity : len);
        for (std::size_t i = 0; i < len_; ++i) b_[i] = bytes[i];
    }
    explicit Id(std::vector<std::uint8_t> bytes) : Id(bytes.data(), bytes.size()) {}

    // From an upper- or lower-case hex string, dots allowed and ignored. Returns nullopt when a
    // character is neither a dot nor a hex digit, or the digit count is odd or too long.
    static std::optional<Id> from_hex(std::string_view hex);

    std::size_t len() const { return len_; }     // the modelled length in bytes
    bool empty() const { return len_ == 0; }
    const std::uint8_t* data() const { return b_.data(); }
    std::uint8_t byte(std::size_t i) const { return b_[i]; }

    // The canonical upper-case hex rendering, which is what OPNET stores.
    std::string hex() const;
    // The dotted rendering used in log messages ("1111.1111.1111").
    std::string dotted() const;

    // Appends one byte: `lan_id(system_id, circuit_id)` and the two bytes of an LSP id.
    Id with_byte(std::uint8_t v) const;

    // spec 3.3: LAN id = system id + circuit id; LSP id = system id + pseudonode + LSP number.
    static Id lan_id(const Id& system_id, std::uint8_t circuit_id) { return system_id.with_byte(circuit_id); }
    static Id lsp_id(const Id& system_id, std::uint8_t pseudonode, std::uint8_t lsp_number) {
        return system_id.with_byte(pseudonode).with_byte(lsp_number);
    }
    // The neighbour id an IS-Neighbours entry carries: the system id with a zero circuit byte.
    static Id nbr_id(const Id& system_id) { return system_id.with_byte(0); }

    // The system-id part of an LSP id, i.e. the first `sys_id_len` bytes.
    Id prefix(std::size_t bytes) const { return Id{b_.data(), bytes < len_ ? bytes : len_}; }

    // spec 3.1 predicates. A pseudonode id has a non-zero last byte (a LAN id); a pseudonode LSP
    // id has a non-zero pseudonode byte, which is the one before the LSP number.
    bool is_psn_id() const { return len_ > 0 && b_[len_ - 1] != 0; }
    bool is_psn_lsp_id() const { return len_ > 1 && b_[len_ - 2] != 0; }

    // -1 / 0 / +1 over the first `len` bytes; `kDefaultIdLen` = over the shorter of the two.
    // An EMPTY id is incomparable and both functions then return `kIncomparable`, which is what
    // the model returns when either identifier pointer is null: it matters because a prefix
    // comparison would otherwise make an empty id equal to every other one.
    static int compare(const Id& a, const Id& b, int len);
    // Length first (a shorter id sorts first), then the bytes. Orders the LSP database.
    static int compare_with_length(const Id& a, const Id& b);
    static constexpr int kIncomparable = 255;

    // Exact equality (length and bytes), which is what a typed port wants almost everywhere, and
    // a STRICT WEAK ORDERING over the same equivalence. These deliberately do NOT go through
    // `compare_with_length`: that function models `isis_id_and_id_length_compare`, whose answer
    // for a nil identifier is the sentinel `kIncomparable` (255), and a 255 makes both `a < b`
    // and `b < a` false while `a == b` is false too -- incomparable but not equivalent, which
    // every ordered container and `std::lower_bound` forbid. With an empty id in play that
    // silently lost elements from a `std::set<Id>`. The order here is length first and then the
    // bytes, which is the same order `compare_with_length` gives for every pair of non-empty
    // ids, so nothing that sorts real identifiers changes.
    friend bool operator==(const Id& a, const Id& b) {
        return a.len_ == b.len_ && std::equal(a.b_.begin(), a.b_.begin() + a.len_, b.b_.begin());
    }
    friend bool operator<(const Id& a, const Id& b) {
        if (a.len_ != b.len_) return a.len_ < b.len_;
        return std::lexicographical_compare(a.b_.begin(), a.b_.begin() + a.len_, b.b_.begin(),
                                            b.b_.begin() + b.len_);
    }

private:
    std::array<std::uint8_t, kIdCapacity> b_{};
    std::uint8_t len_ = 0;
};

// Two systems "share an area" if any area id of one equals any area id of the other (spec 3.4).
bool area_lists_compare(const std::vector<Id>& a, const std::vector<Id>& b);

// ---- NET parsing (spec 3.2) -------------------------------------------------------------------
enum class NetError : std::uint8_t { None, InvalidSysIdLen, BadNet };

struct ParsedNet {
    Id area{};
    Id system{};
};

// `sys_id_len` is the configured `System ID Length` in bytes. The rules, in order:
//   2 <= 2*sys_id_len <= 32; dots are cosmetic; any other non-hex character is an error; the
//   string must be at least sys_id_len*2 + 4 hex characters; the last two characters (the
//   N-selector) must be exactly "00"; the system id is the sys_id_len bytes in front of it; the
//   area id is everything before that, 1..16 bytes.
std::expected<ParsedNet, NetError> net_parse(std::string_view net, std::size_t sys_id_len);
std::string_view to_string(NetError e);

}  // namespace netlab::isis
