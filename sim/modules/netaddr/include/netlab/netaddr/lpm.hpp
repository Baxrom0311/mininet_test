#pragma once
#include <algorithm>
#include <array>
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
// order or of memory addresses. Nodes live in fixed-size blocks and are referenced by index;
// a block is never moved or resized once allocated, so a node's address is stable for the
// node's lifetime; erased nodes are recycled through a free list.
//
// Lifetime of the pointers and references this class hands out (Match::value, find(),
// Entry::value): they stay valid until the entry they refer to is erased (or the table is
// cleared, assigned to or destroyed). Inserting other prefixes, replacing this entry's value
// through insert(), and erasing other entries never invalidate them. This lets a FIB consumer
// cache a lookup result across route churn. Copying a table gives it its own nodes: pointers
// into the original do not refer into the copy.
template <class Prefix, class Value>
class PrefixTable {
public:
    using Traits = PrefixTraits<Prefix>;
    using Address = typename Traits::Address;
    using prefix_type = Prefix;
    using mapped_type = Value;

    struct Match {
        Prefix prefix;
        const Value* value;  // stable until this entry is erased (see the class comment)
    };
    struct Entry {
        Prefix prefix;
        const Value& value;
    };

    PrefixTable() { alloc(Address{}, 0); }  // root = /0, holds the default route if any
    PrefixTable(const PrefixTable& o) : blocks_(o.blocks_), free_(o.free_), size_(o.size_), count_(o.count_) {
        // A copied block has capacity == size; give the last one room again so that later
        // appends never relocate the nodes already handed out.
        for (auto& b : blocks_) b.reserve(block_size);
    }
    PrefixTable& operator=(const PrefixTable& o) {
        if (this != &o) {
            PrefixTable tmp(o);
            *this = std::move(tmp);
        }
        return *this;
    }
    PrefixTable(PrefixTable&&) noexcept = default;
    PrefixTable& operator=(PrefixTable&&) noexcept = default;
    ~PrefixTable() = default;

    // Returns true when the prefix was new, false when its value was replaced.
    bool insert(const Prefix& p, Value v) {
        const Address paddr = p.network();
        const unsigned plen = p.length();
        std::uint32_t cur = 0;
        for (;;) {
            if (node(cur).len == plen) {
                const bool fresh = !node(cur).value.has_value();
                node(cur).value = std::move(v);
                if (fresh) ++size_;
                return fresh;
            }
            const unsigned b = Traits::bit(paddr, node(cur).len);
            const std::uint32_t ch = node(cur).child[b];
            if (ch == npos) {
                const std::uint32_t leaf = alloc(paddr, plen);
                node(leaf).value = std::move(v);
                node(cur).child[b] = leaf;
                ++size_;
                return true;
            }
            const unsigned clen = node(ch).len;
            const unsigned c = Traits::common_prefix(node(ch).addr, paddr, std::min(clen, plen));
            if (c == clen) {
                cur = ch;
                continue;
            }
            // The child diverges from p after c bits: interpose a node for the shared part.
            const std::uint32_t mid = alloc(Traits::make(paddr, c).network(), c);
            node(cur).child[b] = mid;
            node(mid).child[Traits::bit(node(ch).addr, c)] = ch;
            if (c == plen) {
                node(mid).value = std::move(v);
            } else {
                const std::uint32_t leaf = alloc(paddr, plen);
                node(leaf).value = std::move(v);
                node(mid).child[Traits::bit(paddr, c)] = leaf;
            }
            ++size_;
            return true;
        }
    }

    bool erase(const Prefix& p) {
        Path path;  // on the stack: no allocation on the erase path
        const std::uint32_t idx = locate(p, &path);
        if (idx == npos || !node(idx).value.has_value()) return false;
        node(idx).value.reset();
        --size_;
        compact(idx, path);
        return true;
    }

    // Invalidates every pointer and reference obtained from this table.
    void clear() {
        blocks_.clear();
        free_.clear();
        count_ = 0;
        size_ = 0;
        alloc(Address{}, 0);
    }

    const Value* find(const Prefix& p) const {
        const std::uint32_t idx = locate(p, nullptr);
        if (idx == npos || !node(idx).value.has_value()) return nullptr;
        return &*node(idx).value;
    }
    Value* find(const Prefix& p) {
        const std::uint32_t idx = locate(p, nullptr);
        if (idx == npos || !node(idx).value.has_value()) return nullptr;
        return &*node(idx).value;
    }
    bool contains(const Prefix& p) const { return find(p) != nullptr; }

    // Longest matching prefix for an address; nullopt when nothing (not even a default) matches.
    std::optional<Match> lookup(const Address& a) const {
        std::uint32_t cur = 0;
        std::uint32_t best = node(0).value.has_value() ? 0 : npos;
        for (;;) {
            const unsigned len = node(cur).len;
            if (len >= Traits::bits) break;
            const std::uint32_t ch = node(cur).child[Traits::bit(a, len)];
            if (ch == npos) break;
            const unsigned clen = node(ch).len;
            if (Traits::common_prefix(node(ch).addr, a, clen) != clen) break;
            cur = ch;
            if (node(cur).value.has_value()) best = cur;
        }
        if (best == npos) return std::nullopt;
        return Match{Traits::make(node(best).addr, node(best).len), &*node(best).value};
    }

    std::size_t size() const { return size_; }
    bool empty() const { return size_ == 0; }
    // Nodes currently allocated (entries + branching nodes); for diagnostics and benchmarks.
    std::size_t node_count() const { return count_ - free_.size(); }

    // Pre-order iteration: entries sorted ascending by (network, length).
    class const_iterator {
    public:
        using value_type = Entry;
        using difference_type = std::ptrdiff_t;
        using iterator_category = std::input_iterator_tag;

        const_iterator() = default;
        Entry operator*() const {
            const Node& n = t_->node(cur_);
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
                const Node& n = t_->node(idx);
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

    // Node storage: blocks of block_size nodes, each reserved once and only ever appended to,
    // so an existing node never moves. Index i lives at blocks_[i >> block_shift][i & mask].
    static constexpr unsigned block_shift = 10;
    static constexpr std::uint32_t block_size = 1u << block_shift;
    static constexpr std::uint32_t block_mask = block_size - 1;
    Node& node(std::uint32_t i) { return blocks_[i >> block_shift][i & block_mask]; }
    const Node& node(std::uint32_t i) const { return blocks_[i >> block_shift][i & block_mask]; }

    // Ancestors of a node, root first. Lengths strictly increase along a path, so a node has at
    // most Traits::bits ancestors; sized for that so erase() never allocates.
    struct Path {
        std::array<std::uint32_t, Traits::bits + 1> idx{};
        unsigned depth = 0;
    };

    std::uint32_t alloc(const Address& a, unsigned len) {
        Node n;
        n.addr = a;
        n.len = static_cast<std::uint8_t>(len);
        if (!free_.empty()) {
            const std::uint32_t idx = free_.back();
            free_.pop_back();
            node(idx) = std::move(n);
            return idx;
        }
        if ((count_ & block_mask) == 0) {
            blocks_.emplace_back();
            blocks_.back().reserve(block_size);
        }
        blocks_.back().push_back(std::move(n));
        return count_++;
    }
    void release(std::uint32_t idx) {
        node(idx) = Node{};
        free_.push_back(idx);
    }

    // Node whose prefix equals p (value or not), or npos. Fills the ancestor path if asked.
    std::uint32_t locate(const Prefix& p, Path* path) const {
        const Address paddr = p.network();
        const unsigned plen = p.length();
        std::uint32_t cur = 0;
        while (node(cur).len < plen) {
            const std::uint32_t ch = node(cur).child[Traits::bit(paddr, node(cur).len)];
            if (ch == npos) return npos;
            const unsigned clen = node(ch).len;
            if (clen > plen) return npos;
            if (Traits::common_prefix(node(ch).addr, paddr, clen) != clen) return npos;
            if (path) path->idx[path->depth++] = cur;
            cur = ch;
        }
        return node(cur).len == plen ? cur : npos;
    }

    // Remove value-less nodes with fewer than two children, walking towards the root.
    void compact(std::uint32_t idx, Path& path) {
        while (idx != 0 && !node(idx).value.has_value()) {
            const std::uint32_t c0 = node(idx).child[0];
            const std::uint32_t c1 = node(idx).child[1];
            if (c0 != npos && c1 != npos) break;
            const std::uint32_t parent = path.idx[--path.depth];
            const unsigned b = node(parent).child[1] == idx ? 1u : 0u;
            const std::uint32_t only = c0 != npos ? c0 : c1;
            node(parent).child[b] = only;
            release(idx);
            if (only != npos) break;  // parent keeps its child count
            idx = parent;
        }
    }

    std::vector<std::vector<Node>> blocks_;
    std::vector<std::uint32_t> free_;
    std::size_t size_ = 0;
    std::uint32_t count_ = 0;  // nodes ever appended (free ones included)
};

template <class Value>
using Ipv4PrefixTable = PrefixTable<Ipv4Prefix, Value>;
template <class Value>
using Ipv6PrefixTable = PrefixTable<Ipv6Prefix, Value>;

}  // namespace netlab::netaddr
