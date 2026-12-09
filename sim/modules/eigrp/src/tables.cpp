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

std::size_t TopologyTable::insert_sorted(Destination d) {
    // Stable: an equal key lands after the entries that already hold it, as the reference's
    // sorted insert does (its three same-category comparisons return 0).
    d.id = ++next_id_;
    auto it = std::upper_bound(dests_.begin(), dests_.end(), d,
                               [](const Destination& x, const Destination& y) { return before(x, y); });
    const auto index = static_cast<std::size_t>(it - dests_.begin());
    dests_.insert(it, std::move(d));
    return index;
}

std::size_t TopologyTable::insert_front(Destination d) {
    d.id = ++next_id_;
    dests_.insert(dests_.begin(), std::move(d));
    return 0;
}

std::optional<std::size_t> TopologyTable::index_of(DestId id) const {
    if (id == kInvalidDestId) return std::nullopt;
    for (std::size_t i = 0; i < dests_.size(); ++i) {
        if (dests_[i].id == id) return i;
    }
    return std::nullopt;
}

void TopologyTable::sort() {
    std::stable_sort(dests_.begin(), dests_.end(),
                     [](const Destination& a, const Destination& b) { return before(a, b); });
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
