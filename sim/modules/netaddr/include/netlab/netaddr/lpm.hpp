#pragma once
#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <utility>
#include <vector>

#include "netlab/netaddr/ipv4.hpp"
#include "netlab/netaddr/ipv6.hpp"

namespace netlab::netaddr {

// Bit access a PrefixTable needs from a prefix type. Specialised for Ipv4Prefix and Ipv6Prefix.
template <class Prefix>
struct PrefixTraits;

template <>
struct PrefixTraits<Ipv4Prefix> {
    using Address = Ipv4Address;
    static constexpr unsigned bits = 32;
    static constexpr unsigned bit(const Address& a, unsigned i) { return (a.value() >> (31 - i)) & 1u; }
    // Leading bits shared by a and b, capped at limit.
    static constexpr unsigned common_prefix(const Address& a, const Address& b, unsigned limit) {
        const std::uint32_t x = a.value() ^ b.value();
        const unsigned n = x == 0 ? 32u : static_cast<unsigned>(std::countl_zero(x));
        return n < limit ? n : limit;
    }
    static constexpr Ipv4Prefix make(const Address& a, unsigned len) { return Ipv4Prefix{a, len}; }
};

template <>
struct PrefixTraits<Ipv6Prefix> {
    using Address = Ipv6Address;
    static constexpr unsigned bits = 128;
    static constexpr unsigned bit(const Address& a, unsigned i) {
        return (a.bytes()[i / 8] >> (7 - (i % 8))) & 1u;
    }
    static constexpr unsigned common_prefix(const Address& a, const Address& b, unsigned limit) {
        const unsigned n = Ipv6Prefix::common_prefix_length(a, b);
        return n < limit ? n : limit;
    }
    static constexpr Ipv6Prefix make(const Address& a, unsigned len) { return Ipv6Prefix{a, len}; }
};

// Longest-prefix-match table: a path-compressed binary trie (Patricia tree) keyed by prefix.
//
// Why this structure: it is the same shape the OPNET IP common route table uses (one Patricia
// tree per address family, 32 and 128 bits), lookups cost O(prefix length) node visits with
// no dependence on table size, insert/erase are local, memory is one node per prefix plus at
// most one branching node per prefix, and a pre-order walk yields entries sorted by (network,
// length), so iteration order is a pure function of the table's contents, never of insertion
// order or of memory addresses. Nodes live in a vector and are referenced by index; erased
// nodes are recycled through a free list.
template <class Prefix, class Value>
class PrefixTable {
public:
    using Traits = PrefixTraits<Prefix>;
    using Address = typename Traits::Address;
    using prefix_type = Prefix;
    using mapped_type = Value;

    struct Match {
        Prefix prefix;
        const Value* value;
    };
    struct Entry {
        Prefix prefix;
        const Value& value;
    };

    PrefixTable() { nodes_.push_back(Node{}); }  // root = /0, holds the default route if any

    // Returns true when the prefix was new, false when its value was replaced.
    bool insert(const Prefix& p, Value v) {
        const Address paddr = p.network();
        const unsigned plen = p.length();
        std::uint32_t cur = 0;
        for (;;) {
            if (nodes_[cur].len == plen) {
                const bool fresh = !nodes_[cur].value.has_value();
                nodes_[cur].value = std::move(v);
                if (fresh) ++size_;
                return fresh;
            }
            const unsigned b = Traits::bit(paddr, nodes_[cur].len);
            const std::uint32_t ch = nodes_[cur].child[b];
            if (ch == npos) {
                const std::uint32_t leaf = alloc(paddr, plen);
                nodes_[leaf].value = std::move(v);
                nodes_[cur].child[b] = leaf;
                ++size_;
                return true;
            }
            const unsigned clen = nodes_[ch].len;
            const unsigned c = Traits::common_prefix(nodes_[ch].addr, paddr, std::min(clen, plen));
            if (c == clen) {
                cur = ch;
                continue;
            }
            // The child diverges from p after c bits: interpose a node for the shared part.
            const std::uint32_t mid = alloc(Traits::make(paddr, c).network(), c);
            nodes_[cur].child[b] = mid;
            nodes_[mid].child[Traits::bit(nodes_[ch].addr, c)] = ch;
            if (c == plen) {
                nodes_[mid].value = std::move(v);
            } else {
                const std::uint32_t leaf = alloc(paddr, plen);
                nodes_[leaf].value = std::move(v);
                nodes_[mid].child[Traits::bit(paddr, c)] = leaf;
            }
            ++size_;
            return true;
        }
    }

    bool erase(const Prefix& p) {
        std::vector<std::uint32_t> path;
        const std::uint32_t idx = locate(p, &path);
        if (idx == npos || !nodes_[idx].value.has_value()) return false;
        nodes_[idx].value.reset();
        --size_;
        compact(idx, path);
        return true;
    }

    void clear() {
        nodes_.clear();
        free_.clear();
        nodes_.push_back(Node{});
        size_ = 0;
    }

    const Value* find(const Prefix& p) const {
        const std::uint32_t idx = locate(p, nullptr);
        if (idx == npos || !nodes_[idx].value.has_value()) return nullptr;
        return &*nodes_[idx].value;
    }
    Value* find(const Prefix& p) {
        const std::uint32_t idx = locate(p, nullptr);
        if (idx == npos || !nodes_[idx].value.has_value()) return nullptr;
        return &*nodes_[idx].value;
    }
    bool contains(const Prefix& p) const { return find(p) != nullptr; }

    // Longest matching prefix for an address; nullopt when nothing (not even a default) matches.
    std::optional<Match> lookup(const Address& a) const {
        std::uint32_t cur = 0;
        std::uint32_t best = nodes_[0].value.has_value() ? 0 : npos;
        for (;;) {
            const unsigned len = nodes_[cur].len;
            if (len >= Traits::bits) break;
            const std::uint32_t ch = nodes_[cur].child[Traits::bit(a, len)];
            if (ch == npos) break;
            const unsigned clen = nodes_[ch].len;
            if (Traits::common_prefix(nodes_[ch].addr, a, clen) != clen) break;
            cur = ch;
            if (nodes_[cur].value.has_value()) best = cur;
        }
        if (best == npos) return std::nullopt;
        return Match{Traits::make(nodes_[best].addr, nodes_[best].len), &*nodes_[best].value};
    }

    std::size_t size() const { return size_; }
    bool empty() const { return size_ == 0; }
    // Nodes currently allocated (entries + branching nodes); for diagnostics and benchmarks.
    std::size_t node_count() const { return nodes_.size() - free_.size(); }

    // Pre-order iteration: entries sorted ascending by (network, length).
    class const_iterator {
    public:
        using value_type = Entry;
        using difference_type = std::ptrdiff_t;
        using iterator_category = std::input_iterator_tag;

        const_iterator() = default;
        Entry operator*() const {
            const Node& n = t_->nodes_[cur_];
            return Entry{Traits::make(n.addr, n.len), *n.value};
        }
        const_iterator& operator++() {
            advance();
            return *this;
        }
        void operator++(int) { advance(); }
        bool operator==(const const_iterator& o) const { return cur_ == o.cur_ && t_ == o.t_; }

    private:
        friend class PrefixTable;
        const_iterator(const PrefixTable* t, bool begin) : t_(t) {
            if (begin) {
                stack_.push_back(0);
                advance();
            }
        }
        void advance() {
            cur_ = npos;
            while (!stack_.empty()) {
                const std::uint32_t idx = stack_.back();
                stack_.pop_back();
                const Node& n = t_->nodes_[idx];
                if (n.child[1] != npos) stack_.push_back(n.child[1]);
                if (n.child[0] != npos) stack_.push_back(n.child[0]);
                if (n.value.has_value()) {
                    cur_ = idx;
                    return;
                }
            }
        }
        const PrefixTable* t_ = nullptr;
        std::uint32_t cur_ = npos;
        std::vector<std::uint32_t> stack_;
    };
    const_iterator begin() const { return const_iterator{this, true}; }
    const_iterator end() const { return const_iterator{this, false}; }

private:
    static constexpr std::uint32_t npos = 0xFFFFFFFFu;

    struct Node {
        Address addr{};
        std::uint32_t child[2]{npos, npos};
        std::uint8_t len = 0;
        std::optional<Value> value;
    };

    std::uint32_t alloc(const Address& a, unsigned len) {
        Node n;
        n.addr = a;
        n.len = static_cast<std::uint8_t>(len);
        if (!free_.empty()) {
            const std::uint32_t idx = free_.back();
            free_.pop_back();
            nodes_[idx] = std::move(n);
            return idx;
        }
        nodes_.push_back(std::move(n));
        return static_cast<std::uint32_t>(nodes_.size() - 1);
    }
    void release(std::uint32_t idx) {
        nodes_[idx] = Node{};
        free_.push_back(idx);
    }

    // Node whose prefix equals p (value or not), or npos. Fills the ancestor path if asked.
    std::uint32_t locate(const Prefix& p, std::vector<std::uint32_t>* path) const {
        const Address paddr = p.network();
        const unsigned plen = p.length();
        std::uint32_t cur = 0;
        while (nodes_[cur].len < plen) {
            const std::uint32_t ch = nodes_[cur].child[Traits::bit(paddr, nodes_[cur].len)];
            if (ch == npos) return npos;
            const unsigned clen = nodes_[ch].len;
            if (clen > plen) return npos;
            if (Traits::common_prefix(nodes_[ch].addr, paddr, clen) != clen) return npos;
            if (path) path->push_back(cur);
            cur = ch;
        }
        return nodes_[cur].len == plen ? cur : npos;
    }

    // Remove value-less nodes with fewer than two children, walking towards the root.
    void compact(std::uint32_t idx, std::vector<std::uint32_t>& path) {
        while (idx != 0 && !nodes_[idx].value.has_value()) {
            const std::uint32_t c0 = nodes_[idx].child[0];
            const std::uint32_t c1 = nodes_[idx].child[1];
            if (c0 != npos && c1 != npos) break;
            const std::uint32_t parent = path.back();
            path.pop_back();
            const unsigned b = nodes_[parent].child[1] == idx ? 1u : 0u;
            const std::uint32_t only = c0 != npos ? c0 : c1;
            nodes_[parent].child[b] = only;
            release(idx);
            if (only != npos) break;  // parent keeps its child count
            idx = parent;
        }
    }

    std::vector<Node> nodes_;
    std::vector<std::uint32_t> free_;
    std::size_t size_ = 0;
};

template <class Value>
using Ipv4PrefixTable = PrefixTable<Ipv4Prefix, Value>;
template <class Value>
using Ipv6PrefixTable = PrefixTable<Ipv6Prefix, Value>;

}  // namespace netlab::netaddr
