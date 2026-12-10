#include <algorithm>

#include "netlab/eigrp/tables.hpp"

namespace netlab::eigrp {

const Neighbour* Interface::neighbour_by_address(Ipv4Address a) const {
    for (const Neighbour& n : neighbours) {
        if (n.address == a) return &n;
    }
    return nullptr;
}

Neighbour* Interface::neighbour_by_address(Ipv4Address a) {
    for (Neighbour& n : neighbours) {
        if (n.address == a) return &n;
    }
    return nullptr;
}

std::optional<std::size_t> Interface::neighbour_index(Ipv4Address a) const {
    for (std::size_t i = 0; i < neighbours.size(); ++i) {
        if (neighbours[i].address == a) return i;
    }
    return std::nullopt;
}

std::int32_t InterfaceTable::by_address(Ipv4Address a) const {
    for (std::size_t i = 0; i < ifaces_.size(); ++i) {
        if (ifaces_[i].intf_addr == a) return static_cast<std::int32_t>(i);
    }
    return -1;
}

std::size_t InterfaceTable::neighbour_count() const {
    std::size_t n = 0;
    for (const Interface& f : ifaces_) n += f.neighbours.size();
    return n;
}

bool TopologyTable::before(const Destination& a, const Destination& b) {
    // spec 5.3.1: ascending network address, then ascending prefix length, then the summary
    // rank (auto summary, manual summary, explicit).
    if (a.prefix.network() != b.prefix.network()) return a.prefix.network() < b.prefix.network();
    if (a.prefix.length() != b.prefix.length()) return a.prefix.length() < b.prefix.length();
    return summary_rank(a.summary_status) < summary_rank(b.summary_status);
}

void TopologyTable::index_shift(std::size_t from, std::ptrdiff_t delta) {
    for (auto& e : by_id_) {
        if (e.second >= from) e.second = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(e.second) + delta);
    }
}

void TopologyTable::index_rebuild() {
    by_id_.clear();
    by_id_.reserve(dests_.size());
    for (std::size_t i = 0; i < dests_.size(); ++i) by_id_.emplace_back(dests_[i].id, i);
    std::sort(by_id_.begin(), by_id_.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
}

std::size_t TopologyTable::insert_sorted(Destination d) {
    // Stable: an equal key lands after the entries that already hold it, as the reference's
    // sorted insert does (its three same-category comparisons return 0).
    d.id = ++next_id_;
    const DestId id = d.id;
    auto it = std::upper_bound(dests_.begin(), dests_.end(), d,
                               [](const Destination& x, const Destination& y) { return before(x, y); });
    const auto index = static_cast<std::size_t>(it - dests_.begin());
    dests_.insert(it, std::move(d));
    index_shift(index, 1);
    by_id_.emplace_back(id, index);  // the new id is the largest, so the list stays ascending
    return index;
}

std::size_t TopologyTable::insert_front(Destination d) {
    d.id = ++next_id_;
    const DestId id = d.id;
    dests_.insert(dests_.begin(), std::move(d));
    index_shift(0, 1);
    by_id_.emplace_back(id, 0);
    sorted_ = false;  // 19.13: the head insert is the only thing that can break the order
    return 0;
}

void TopologyTable::erase(std::size_t i) {
    const DestId id = dests_[i].id;
    dests_.erase(dests_.begin() + static_cast<std::ptrdiff_t>(i));
    const auto it = std::lower_bound(by_id_.begin(), by_id_.end(), id,
                                     [](const auto& e, DestId v) { return e.first < v; });
    if (it != by_id_.end() && it->first == id) by_id_.erase(it);
    index_shift(i, -1);
}

std::optional<std::size_t> TopologyTable::index_of(DestId id) const {
    ++lookups_;
    if (id == kInvalidDestId) return std::nullopt;
    const auto it = std::lower_bound(by_id_.begin(), by_id_.end(), id,
                                     [](const auto& e, DestId v) { return e.first < v; });
    if (it == by_id_.end() || it->first != id) return std::nullopt;
    return it->second;
}

void TopologyTable::sort() {
    if (sorted_) return;  // nothing has been inserted out of position
    std::stable_sort(dests_.begin(), dests_.end(),
                     [](const Destination& a, const Destination& b) { return before(a, b); });
    sorted_ = true;
    index_rebuild();
}

std::optional<std::size_t> TopologyTable::find(const Ipv4Prefix& p, DestType type) const {
    // The reference uses a binary search over the same ordering; a linear scan over the sorted
    // vector answers identically and is what keeps this readable. For `Any` the first entry
    // with the key wins, which for a summary/explicit pair is the summary (it sorts first).
    for (std::size_t i = 0; i < dests_.size(); ++i) {
        const Destination& d = dests_[i];
        if (d.prefix.network() != p.network() || d.prefix.length() != p.length()) continue;
        switch (type) {
            case DestType::Any: return i;
            case DestType::Explicit:
                if (dest_is_explicit(d.summary_status)) return i;
                break;
            case DestType::Summary:
                if (dest_is_summary(d.summary_status)) return i;
                break;
        }
    }
    return std::nullopt;
}

std::optional<std::size_t> TopologyTable::find_for_update(const Ipv4Prefix& p) const {
    if (auto e = find(p, DestType::Explicit)) return e;
    return find(p, DestType::Summary);
}

std::size_t TopologyTable::route_count() const {
    std::size_t n = 0;
    for (const Destination& d : dests_) n += static_cast<std::size_t>(d.route_count());
    return n;
}

}  // namespace netlab::eigrp
