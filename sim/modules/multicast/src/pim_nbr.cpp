#include "netlab/multicast/pim_nbr.hpp"

namespace netlab::multicast {

NbrEntry* PimNeighbours::find(netaddr::Ipv4Address addr) {
    for (NbrEntry& e : v_)
        if (e.nbr_ip_addr == addr) return &e;
    return nullptr;
}

const NbrEntry* PimNeighbours::find(netaddr::Ipv4Address addr) const {
    return const_cast<PimNeighbours*>(this)->find(addr);
}

NbrEntry* PimNeighbours::by_id(NbrId id) {
    if (id == kNoNbr) return nullptr;
    for (NbrEntry& e : v_)
        if (e.id == id) return &e;
    return nullptr;
}

const NbrEntry* PimNeighbours::by_id(NbrId id) const { return const_cast<PimNeighbours*>(this)->by_id(id); }

NbrEntry& PimNeighbours::add(netaddr::Ipv4Address addr, std::int32_t iface, double hold_time) {
    NbrEntry e;
    e.id = next_id_++;
    e.nbr_ip_addr = addr;
    e.intf_num = iface;
    e.hold_time = hold_time;
    e.last_update_time = now();
    v_.push_back(e);
    return v_.back();
}

bool PimNeighbours::remove_id(NbrId id) {
    for (auto it = v_.begin(); it != v_.end(); ++it) {
        if (it->id != id) continue;
        v_.erase(it);
        return true;
    }
    return false;
}

std::size_t PimNeighbours::remove_on_ifaces(std::int32_t first, std::int32_t last) {
    std::size_t removed = 0;
    for (auto it = v_.begin(); it != v_.end();) {
        if (it->intf_num >= first && it->intf_num <= last) {
            it = v_.erase(it);
            ++removed;
        } else {
            ++it;
        }
    }
    return removed;
}

DrEntry* DrArray::at(std::int32_t iface) {
    if (iface < 0 || static_cast<std::size_t>(iface) >= slots_.size()) return nullptr;
    DrEntry& e = slots_[static_cast<std::size_t>(iface)];
    return e.present ? &e : nullptr;
}

const DrEntry* DrArray::at(std::int32_t iface) const { return const_cast<DrArray*>(this)->at(iface); }

DrEntry* DrArray::create(std::int32_t iface, netaddr::Ipv4Address own_addr) {
    if (iface < 0) return nullptr;
    if (static_cast<std::size_t>(iface) >= slots_.size()) slots_.resize(static_cast<std::size_t>(iface) + 1);
    DrEntry& e = slots_[static_cast<std::size_t>(iface)];
    e = DrEntry{};
    e.present = true;
    e.dr_ip_addr = own_addr;
    e.i_am_dr_flag = true;
    e.nbr_id = kNoNbr;
    return &e;
}

bool perform_dr_election(PimNeighbours& nbrs, DrArray& drs, std::int32_t iface, netaddr::Ipv4Address own_addr,
                         bool dr_timed_out) {
    DrEntry* dr = drs.at(iface);
    if (dr == nullptr) return false;

    netaddr::Ipv4Address dr_address{};
    NbrId dr_nbr = kNoNbr;
    bool changed = false;
    if (dr_timed_out) {
        // A timeout ALWAYS changes the DR: this router takes the role first.
        dr_address = own_addr;
        dr_nbr = kNoNbr;
        changed = true;
    } else {
        dr_address = dr->dr_ip_addr;
        dr_nbr = dr->nbr_id;
    }

    // The record whose dr_flag is set on this interface right now, if any; it is cleared below
    // unless it also wins (deviation 26.4d).
    const NbrId previously_flagged = dr->i_am_dr_flag ? kNoNbr : dr->nbr_id;

    const SimTime cutoff = nbrs.now() + kDrExpiryTolerance;
    const std::size_t snapshot = nbrs.size();
    std::size_t pos = 0;
    for (std::size_t step = 0; step < snapshot; ++step) {
        if (pos >= nbrs.size()) break;
        const NbrEntry& probe = nbrs.all()[pos];
        if (probe.expires() && probe.expire_time() <= cutoff) {
            // Lazy expiry: no event was pending for a non-DR neighbour.
            (void)nbrs.remove_id(probe.id);
            continue;
        }
        const NbrId id = probe.id;
        const std::int32_t probe_intf = probe.intf_num;
        const netaddr::Ipv4Address probe_addr = probe.nbr_ip_addr;
        ++pos;
        if (probe_intf != iface) continue;
        // The reference's own relation, shared with the querier election: the signed reading of
        // the address difference, not a numeric comparison (spec 16.3).
        if (compare_fast(probe_addr, dr_address) > 0) {
            dr_address = probe_addr;
            dr_nbr = id;
            changed = true;
        }
    }

    if (!changed) return false;

    if (previously_flagged != kNoNbr && previously_flagged != dr_nbr) {
        if (NbrEntry* old = nbrs.by_id(previously_flagged); old != nullptr) old->dr_flag = false;
    }
    dr->nbr_id = dr_nbr;
    dr->dr_ip_addr = dr_address;
    if (dr_nbr == kNoNbr) {
        dr->i_am_dr_flag = true;
        return true;
    }
    dr->i_am_dr_flag = false;
    NbrEntry* winner = nbrs.by_id(dr_nbr);
    if (winner == nullptr) return true;
    winner->dr_flag = true;
    if (winner->expires() && nbrs.hooks().schedule_dr_timeout) nbrs.hooks().schedule_dr_timeout(iface, *winner);
    return true;
}

}  // namespace netlab::multicast
