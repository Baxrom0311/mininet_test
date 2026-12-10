#include "netlab/bgp/rib.hpp"

#include <algorithm>

namespace netlab::bgp {

RteEntryPtr rte_entry_create(MpPrefix prefix, std::shared_ptr<PathAttrs> attrs, int peer_id, int admin) {
    auto e = std::make_shared<RteEntry>();
    e->dest_prefix = prefix;
    e->path_attrs = std::move(attrs);
    e->degree_of_preference = BGPC_DEFAULT_DEGREE_OF_PREF;
    e->weight = BGPC_DEFAULT_LOCAL_RTE_WEIGHT;
    e->local_adv_receive_peer_id = peer_id;
    e->admin = admin;
    e->advertising_rtr_as_number = BGPC_DEFAULT_AS_NUMBER;
    return e;
}

RteEntryPtr rte_entry_copy(const RteEntry& e) {
    auto c = std::make_shared<RteEntry>(e);
    c->path_attrs = e.path_attrs ? std::make_shared<PathAttrs>(*e.path_attrs) : nullptr;
    return c;
}

RteEntryPtr RteTable::find(const MpPrefix& prefix, std::size_t* pos) const {
    const auto it = std::lower_bound(routes_.begin(), routes_.end(), prefix,
                                     [](const RteEntryPtr& e, const MpPrefix& p) { return e->dest_prefix < p; });
    const auto index = static_cast<std::size_t>(it - routes_.begin());
    if (pos != nullptr) *pos = index;
    if (it == routes_.end() || !((*it)->dest_prefix == prefix)) return nullptr;
    return *it;
}

void RteTable::trigger_convergence() {
    if (type_ != RteTableType::LocRib) return;
    ++convergence_events_;
    if (convergence_) convergence_();
}

std::vector<RteEntryPtr> RteTable::take_routes() {
    std::vector<RteEntryPtr> gone = std::move(routes_);
    routes_.clear();
    // One event per entry, exactly as deleting them one at a time would fire; for anything but a
    // Loc-RIB this is a no-op, so an Adj-RIB-In or Adj-RIB-Out drain counts nothing.
    for (std::size_t i = 0; i < gone.size(); ++i) trigger_convergence();
    return gone;
}

void RteTable::assign_sorted(std::vector<RteEntryPtr> sorted) {
    const bool is_sorted =
        std::is_sorted(sorted.begin(), sorted.end(), [](const RteEntryPtr& a, const RteEntryPtr& b) {
            return a->dest_prefix < b->dest_prefix;
        });
    if (!routes_.empty() || !is_sorted) {
        // Not a batch install: fall back to inserting each entry at its sorted position.
        for (RteEntryPtr& e : sorted) (void)rte_entry_insert(std::move(e));
        return;
    }
    routes_ = std::move(sorted);
    for (std::size_t i = 0; i < routes_.size(); ++i) trigger_convergence();
}

std::size_t RteTable::rte_entry_insert(RteEntryPtr e) {
    std::size_t pos = 0;
    (void)find(e->dest_prefix, &pos);
    routes_.insert(routes_.begin() + static_cast<std::ptrdiff_t>(pos), std::move(e));
    trigger_convergence();
    return pos;
}

void RteTable::ith_place_insert(std::size_t pos, RteEntryPtr e) {
    if (pos > routes_.size()) pos = routes_.size();
    routes_.insert(routes_.begin() + static_cast<std::ptrdiff_t>(pos), std::move(e));
    trigger_convergence();
}

RteEntryPtr RteTable::ith_entry_delete(std::size_t pos) {
    if (pos >= routes_.size()) return nullptr;
    RteEntryPtr gone = routes_[pos];
    routes_.erase(routes_.begin() + static_cast<std::ptrdiff_t>(pos));
    trigger_convergence();
    return gone;
}

void RteTable::ith_entry_replace(std::size_t pos, RteEntryPtr e) {
    if (pos >= routes_.size()) {
        ith_place_insert(pos, std::move(e));
        return;
    }
    // Delete then RAW insert: the delete is the only trigger site, so one event, not two.
    routes_.erase(routes_.begin() + static_cast<std::ptrdiff_t>(pos));
    trigger_convergence();
    routes_.insert(routes_.begin() + static_cast<std::ptrdiff_t>(pos), std::move(e));
}

std::size_t RteTable::unreachable_routes_withdraw(std::span<const MpPrefix> withdrawn) {
    std::size_t gone = 0;
    for (const MpPrefix& p : withdrawn) {
        std::size_t pos = 0;
        if (find(p, &pos) != nullptr) {
            (void)ith_entry_delete(pos);
            ++gone;
        }
    }
    return gone;
}

}  // namespace netlab::bgp
