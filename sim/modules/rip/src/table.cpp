#include "netlab/rip/table.hpp"

#include <algorithm>
#include <cstdint>

namespace netlab::rip {

using netaddr::Ipv4Address;
using netaddr::Ipv4Prefix;

// ---- classful helpers (spec 8.8) ---------------------------------------------------------------

Ipv4Address classful_default_mask(Ipv4Address a) {
    return Ipv4Prefix{a, a.classful_prefix_length()}.mask();
}

Ipv4Address rip_net_address(Ipv4Address a) {
    return Ipv4Prefix{a, a.classful_prefix_length()}.network();
}

Ipv4Address rip_smask_select(const ip::Iface* iface, Ipv4Address dest) {
    if (iface == nullptr) return classful_default_mask(dest);
    if (rip_net_address(dest) == rip_net_address(iface->primary.addr)) return iface->primary.prefix.mask();
    for (const ip::AddressRange& r : iface->secondary) {
        if (rip_net_address(dest) == rip_net_address(r.addr)) return r.prefix.mask();
    }
    return classful_default_mask(dest);
}

// ---- metric arithmetic (spec 8.2) --------------------------------------------------------------

int rip_metric_add(int advertised, int cost) {
    // 64-bit so that neither an on-wire metric near INT_MAX nor a hand-written `Cost` can
    // overflow the addition before the clamp (spec 8.2, 18.12n).
    const std::int64_t sum = static_cast<std::int64_t>(advertised) + static_cast<std::int64_t>(cost);
    if (sum >= RIPC_METRIC_INFINITY) return RIPC_METRIC_INFINITY;
    if (sum < 0) return 0;
    return static_cast<int>(sum);
}

int rip_metric_learned(int advertised, int cost) { return std::max(rip_metric_add(advertised, cost), 1); }

// ---- classification and preference (spec 8.4, 8.5) ---------------------------------------------

bool rte_entry_is_directly_connected(const RteEntry& e) {
    return e.metric == 0 && e.next_addr != ipc_addr_invalid();
}

bool rte_entry_is_redistributed(const RteEntry& e) {
    return e.next_addr == ipc_addr_invalid() && e.metric < RIPC_METRIC_INFINITY;
}

bool new_rte_entry_is_better(const RteEntry* existing, const RteEntry* nw) {
    if (nw == nullptr) return false;
    if (existing == nullptr) return true;
    if (rte_entry_is_directly_connected(*existing)) return false;
    if (rte_entry_is_directly_connected(*nw)) return true;
    if (rte_entry_is_redistributed(*nw)) return true;
    if (rte_entry_is_redistributed(*existing)) return false;
    return nw->metric < existing->metric;
}

// ---- output decisions (spec 10.2, 10.3) --------------------------------------------------------

AdvertiseAction advertise_decision(AdvertiseMode mode, const RteEntry& e, std::int32_t out_iface) {
    // The test is the model's: an entry whose destination differs from its next hop and whose
    // receiving interface is the one being advertised on. A connected route satisfies it too
    // (its next hop is the interface's own address), which is why the subnet of the outgoing
    // interface is poisoned in its own update (spec 10.2, acceptance test 29).
    const bool back_the_way_it_came = e.dest_net_addr != e.next_addr && e.intf_rcvd == out_iface;
    switch (mode) {
        case AdvertiseMode::Actual: return AdvertiseAction::Emit;
        case AdvertiseMode::SplitHorizon:
            return back_the_way_it_came ? AdvertiseAction::Suppress : AdvertiseAction::Emit;
        case AdvertiseMode::SplitHorizonWithPoisonReverse:
            return back_the_way_it_came ? AdvertiseAction::Poison : AdvertiseAction::Emit;
    }
    return AdvertiseAction::Emit;
}

RteUpdate build_slot(const SlotInput& in) {
    RteUpdate u;
    if (in.entry == nullptr) return u;
    const RteEntry& e = *in.entry;
    const bool v2 = in.update_version == static_cast<int>(VersionMode::RIPv2);
    u.metric = in.metric;
    u.update_version = in.update_version;
    u.route_tag = e.route_tag;
    // The stored next hop travels only in a RIPv2 update and only when it falls inside the
    // outgoing address range; otherwise the receiver must use the sender (spec 10.3).
    u.next_hop = v2 && in.out_range.prefix.contains(e.next_addr) ? e.next_addr : ipc_addr_invalid();
    u.dest_net_smask = v2 ? e.dest_net_smask : Ipv4Address{};
    // Auto-summary: a subnet keeps its real prefix only inside its own major network. Turning
    // `Auto Summary` off is honoured only on a pure-RIPv2 interface (spec 10.3).
    if (in.send_version == VersionMode::RIPv2 && !in.auto_summary) {
        u.dest_net_addr = e.dest_net_addr;
        return u;
    }
    if (rip_net_address(in.out_range.addr) != rip_net_address(e.dest_net_addr)) {
        u.dest_net_addr = rip_net_address(e.dest_net_addr);
        if (v2) u.dest_net_smask = classful_default_mask(e.dest_net_addr);
    } else {
        u.dest_net_addr = e.dest_net_addr;
    }
    return u;
}

// ---- the table ---------------------------------------------------------------------------------

RteEntry* RipRouteTable::lookup(Ipv4Address dest, Ipv4Address mask, bool best_match) {
    if (best_match) {
        auto m = tree_.lookup(dest);
        if (!m) return nullptr;
        return tree_.find(m->prefix);
    }
    const auto len = Ipv4Prefix::mask_length(mask);
    if (!len) return nullptr;
    return tree_.find(Ipv4Prefix{dest, *len});
}

const RteEntry* RipRouteTable::lookup(Ipv4Address dest, Ipv4Address mask, bool best_match) const {
    return const_cast<RipRouteTable*>(this)->lookup(dest, mask, best_match);
}

RteEntry* RipRouteTable::find(const Ipv4Prefix& p) { return tree_.find(p); }

RteEntry* RipRouteTable::insert(RteEntry e) {
    const Ipv4Prefix key = e.prefix();
    (void)tree_.insert(key, std::move(e));
    return tree_.find(key);
}

bool RipRouteTable::erase(const Ipv4Prefix& p) { return tree_.erase(p); }

std::vector<RteEntry*> RipRouteTable::entries() {
    // One traversal, in the same (network, length) order as the const overload. The tree's
    // iterator yields `const Value&`; the table itself is non-const here, so casting the
    // constness away is the mutable view the advertisement loop needs without re-searching the
    // tree once per entry.
    std::vector<RteEntry*> out;
    out.reserve(tree_.size());
    for (const auto& entry : tree_) out.push_back(const_cast<RteEntry*>(&entry.value));
    return out;
}

std::vector<const RteEntry*> RipRouteTable::entries() const {
    std::vector<const RteEntry*> out;
    out.reserve(tree_.size());
    for (const auto& entry : tree_) out.push_back(&entry.value);
    return out;
}

}  // namespace netlab::rip
