#pragma once
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

#include "netlab/netaddr/prefix.hpp"

namespace netlab::netaddr {

// Longest-prefix-match table keyed by Prefix<A> (A = Ipv4Address or Ipv6Address).
//
// Structure: a path-compressed binary trie (Patricia / radix tree). Every node holds a prefix
// (network bits + length) and an optional value; a node without a value is a branching point
// created to join two prefixes that diverge there. Depth is bounded by the number of distinct
// branching bits on the path (<= A::bits, in practice ~2x log2 N for routing tables), so lookup is
// O(A::bits) worst case with no dependence on the table size, and memory is O(N) nodes. Nodes live
// in one vector (indices, not pointers) for locality and so the table is trivially movable.
//
// Why this and not a level-compressed (LC) or multibit stride trie: the same code serves 32- and
// 128-bit keys, insert/erase are cheap and local (FIBs churn), memory is predictable, and the
// in-order walk gives a deterministic iteration order (network bits lexicographic, shorter prefix
// first) without any extra index. A stride-8 multibit trie would be ~2x faster per lookup on IPv4
// but needs prefix expansion on update and is awkward for IPv6; see docs/netaddr.md for numbers.
template <class A, class V>
class LpmTable {
public:
    using Address = A;
    using Key = Prefix<A>;
    using Value = V;

    // Pointers handed out by lookup/lookup_all/find point into the node storage and are invalidated
    // by the next insert, erase or clear (like std::vector iterators). Copy the value if it must
    // outlive the next mutation.
    struct Match {
        Key prefix;
        const V* value;  // never null in a returned Match
    };
    struct Entry {
        Key prefix;
        V value;
    };

    LpmTable() = default;

    std::size_t size() const { return size_; }
    bool empty() const { return size_ == 0; }
    // Number of trie nodes including branching points (diagnostics / memory accounting).
    std::size_t node_count() const { return nodes_.size() - free_.size(); }

    void clear() {
        nodes_.clear();
        free_.clear();
        root_ = none;
        size_ = 0;
    }

    // Inserts or replaces. Returns true if a new prefix was added (false = value replaced).
    bool insert(const Key& p, V value) {
        if (root_ == none) {
            root_ = new_node(p, std::move(value));
            ++size_;
            return true;
        }
        std::uint32_t cur = root_;
        std::uint32_t parent = none;
        unsigned parent_dir = 0;
        for (;;) {
            Node& n = nodes_[cur];
            unsigned c = A::common_prefix_length(n.key, p.network());
            unsigned limit = n.len < p.length() ? n.len : p.length();
            if (c > limit) c = limit;
            if (c == n.len) {
                // n's prefix covers p.
                if (p.length() == n.len) {
                    bool added = !n.value.has_value();
                    n.value = std::move(value);
                    if (added) ++size_;
                    return added;
                }
                unsigned dir = p.network().bit(n.len) ? 1u : 0u;
                if (n.child[dir] == none) {
                    std::uint32_t leaf = new_node(p, std::move(value));  // may reallocate: re-index
                    nodes_[cur].child[dir] = leaf;
                    ++size_;
                    return true;
                }
                parent = cur;
                parent_dir = dir;
                cur = n.child[dir];
                continue;
            }
            // Diverge at bit c < n.len: split.
            A n_key = n.key;
            unsigned n_bit = n_key.bit(c) ? 1u : 0u;
            std::uint32_t replacement;
            if (c == p.length()) {
                // p is a strict ancestor of n: p becomes the node above n.
                replacement = new_node(p, std::move(value));
                nodes_[replacement].child[n_bit] = cur;
            } else {
                std::uint32_t leaf = new_node(p, std::move(value));
                std::uint32_t branch = new_branch(Key{p.network(), c});
                nodes_[branch].child[n_bit] = cur;
                nodes_[branch].child[1u - n_bit] = leaf;
                replacement = branch;
            }
            link(parent, parent_dir, replacement);
            ++size_;
            return true;
        }
    }

    // Removes an exact prefix. Returns true if it existed.
    bool erase(const Key& p) {
        // Descend, remembering the path.
        path_.clear();
        std::uint32_t cur = root_;
        while (cur != none) {
            Node& n = nodes_[cur];
            if (n.len > p.length() || !p.network().matches(n.key, n.len)) return false;
            if (n.len == p.length()) break;
            path_.push_back(cur);
            cur = n.child[p.network().bit(n.len) ? 1 : 0];
        }
        if (cur == none || !nodes_[cur].value.has_value()) return false;
        nodes_[cur].value.reset();
        --size_;
        // Prune: a valueless node with < 2 children is redundant; repeat upwards.
        for (;;) {
            Node& n = nodes_[cur];
            if (n.value.has_value()) break;
            unsigned nchildren = (n.child[0] != none ? 1u : 0u) + (n.child[1] != none ? 1u : 0u);
            if (nchildren == 2) break;
            std::uint32_t only = n.child[0] != none ? n.child[0] : n.child[1];
            std::uint32_t parent = path_.empty() ? none : path_.back();
            unsigned dir = 0;
            if (parent != none) dir = nodes_[parent].child[1] == cur ? 1u : 0u;
            link(parent, dir, only);
            free_node(cur);
            if (parent == none) break;
            path_.pop_back();
            cur = parent;
        }
        return true;
    }

    // Exact match.
    const V* find(const Key& p) const {
        std::uint32_t cur = root_;
        while (cur != none) {
            const Node& n = nodes_[cur];
            if (n.len > p.length() || !p.network().matches(n.key, n.len)) return nullptr;
            if (n.len == p.length()) return n.value.has_value() ? &*n.value : nullptr;
            cur = n.child[p.network().bit(n.len) ? 1 : 0];
        }
        return nullptr;
    }
    V* find(const Key& p) { return const_cast<V*>(static_cast<const LpmTable*>(this)->find(p)); }
    bool contains(const Key& p) const { return find(p) != nullptr; }

    // Longest matching prefix for an address.
    std::optional<Match> lookup(const A& addr) const {
        std::uint32_t cur = root_;
        std::uint32_t best = none;
        while (cur != none) {
            const Node& n = nodes_[cur];
            if (!addr.matches(n.key, n.len)) break;
            if (n.value.has_value()) best = cur;
            if (n.len >= A::bits) break;
            cur = n.child[addr.bit(n.len) ? 1 : 0];
        }
        if (best == none) return std::nullopt;
        const Node& b = nodes_[best];
        return Match{Key{b.key, b.len}, &*b.value};
    }
    // Every matching prefix, shortest first (e.g. for route recursion / policy).
    std::vector<Match> lookup_all(const A& addr) const {
        std::vector<Match> out;
        std::uint32_t cur = root_;
        while (cur != none) {
            const Node& n = nodes_[cur];
            if (!addr.matches(n.key, n.len)) break;
            if (n.value.has_value()) out.push_back(Match{Key{n.key, n.len}, &*n.value});
            if (n.len >= A::bits) break;
            cur = n.child[addr.bit(n.len) ? 1 : 0];
        }
        return out;
    }

    // Deterministic in-order walk: f(const Key&, const V&). Order = network bits lexicographic with
    // a shorter prefix before the longer ones it covers (identical to sorting by Key's operator<=>).
    template <class F>
    void for_each(F&& f) const {
        std::vector<std::uint32_t> stack;
        if (root_ != none) stack.push_back(root_);
        while (!stack.empty()) {
            std::uint32_t cur = stack.back();
            stack.pop_back();
            const Node& n = nodes_[cur];
            if (n.value.has_value()) f(Key{n.key, n.len}, *n.value);
            if (n.child[1] != none) stack.push_back(n.child[1]);
            if (n.child[0] != none) stack.push_back(n.child[0]);
        }
    }
    std::vector<Entry> entries() const {
        std::vector<Entry> out;
        out.reserve(size_);
        for_each([&](const Key& k, const V& v) { out.push_back(Entry{k, v}); });
        return out;
    }

private:
    static constexpr std::uint32_t none = std::numeric_limits<std::uint32_t>::max();

    struct Node {
        A key{};
        std::uint8_t len = 0;
        std::uint32_t child[2] = {none, none};
        std::optional<V> value;
    };

    std::uint32_t alloc() {
        if (!free_.empty()) {
            std::uint32_t i = free_.back();
            free_.pop_back();
            nodes_[i] = Node{};
            return i;
        }
        nodes_.emplace_back();
        return static_cast<std::uint32_t>(nodes_.size() - 1);
    }
    std::uint32_t new_node(const Key& p, V&& v) {
        std::uint32_t i = alloc();
        nodes_[i].key = p.network();
        nodes_[i].len = static_cast<std::uint8_t>(p.length());
        nodes_[i].value = std::move(v);
        return i;
    }
    std::uint32_t new_branch(const Key& p) {
        std::uint32_t i = alloc();
        nodes_[i].key = p.network();
        nodes_[i].len = static_cast<std::uint8_t>(p.length());
        return i;
    }
    void free_node(std::uint32_t i) {
        nodes_[i].value.reset();
        free_.push_back(i);
    }
    void link(std::uint32_t parent, unsigned dir, std::uint32_t child) {
        if (parent == none) root_ = child;
        else nodes_[parent].child[dir] = child;
    }

    std::vector<Node> nodes_;
    std::vector<std::uint32_t> free_;
    std::vector<std::uint32_t> path_;  // scratch for erase
    std::uint32_t root_ = none;
    std::size_t size_ = 0;
};

}  // namespace netlab::netaddr
