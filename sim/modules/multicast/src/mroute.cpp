#include "netlab/multicast/mroute.hpp"

#include <algorithm>
#include <utility>

namespace netlab::multicast {

OifEntry* RteEntry::find_oif(std::int32_t iface) {
    for (OifEntry& o : oifs)
        if (o.out_intf == iface) return &o;
    return nullptr;
}

const OifEntry* RteEntry::find_oif(std::int32_t iface) const {
    for (const OifEntry& o : oifs)
        if (o.out_intf == iface) return &o;
    return nullptr;
}

PktCount* RteEntry::find_count(netaddr::Ipv4Address src) {
    if (!pkt_counts_created) return nullptr;
    for (PktCount& c : pkt_counts)
        if (c.src_addr == src) return &c;
    return nullptr;
}

PktCount& RteEntry::count_for(netaddr::Ipv4Address src) {
    pkt_counts_created = true;
    if (PktCount* c = find_count(src); c != nullptr) return *c;
    pkt_counts.push_back(PktCount{src, 0, false});
    return pkt_counts.back();
}

bool RteEntry::remove_count(netaddr::Ipv4Address src) {
    if (!pkt_counts_created) return false;
    for (auto it = pkt_counts.begin(); it != pkt_counts.end(); ++it) {
        if (it->src_addr != src) continue;
        pkt_counts.erase(it);
        return true;
    }
    return false;
}

EntryType classify(const RteEntry& e) {
    if (e.wc_flag && e.rpt_flag && !e.spt_flag) return EntryType::SharedTree;
    if (!e.wc_flag && e.rpt_flag && !e.spt_flag) return EntryType::SgRpt;
    if (!e.wc_flag && !e.rpt_flag && e.spt_flag) return EntryType::SgSpt;
    if (!e.wc_flag && !e.rpt_flag && !e.spt_flag) return EntryType::Sg;
    return EntryType::Invalid;
}

// ---- the table -------------------------------------------------------------------------------
RteEntry& MrouteTable::add(RteEntry e, bool wc) {
    e.id = next_id_++;
    auto held = std::make_unique<RteEntry>(std::move(e));
    RteEntry* raw = held.get();
    if (wc) {
        v_.push_back(std::move(held));
    } else {
        v_.push_front(std::move(held));
    }
    by_id_[raw->id] = raw;
    if (hooks_.convergence) hooks_.convergence(raw->grp_addr);
    return *raw;
}

RteEntry* MrouteTable::by_id(RteId id) {
    const auto it = by_id_.find(id);
    return it == by_id_.end() ? nullptr : it->second;
}

const RteEntry* MrouteTable::by_id(RteId id) const {
    const auto it = by_id_.find(id);
    return it == by_id_.end() ? nullptr : it->second;
}

std::optional<std::size_t> MrouteTable::index_of(RteId id) const {
    for (std::size_t i = 0; i < v_.size(); ++i)
        if (v_[i]->id == id) return i;
    return std::nullopt;
}

RteEntry* MrouteTable::exact(netaddr::Ipv4Address grp, netaddr::Ipv4Address addr, bool wc) {
    if (wc) {
        // From the tail, stopping at the first non-WC entry.
        for (std::size_t i = v_.size(); i-- > 0;) {
            RteEntry& e = *v_[i];
            if (!e.wc_flag) break;
            if (e.grp_addr == grp && e.src_addr == addr) return &e;
        }
        return nullptr;
    }
    // From the head, stopping at the first WC entry.
    for (auto& p : v_) {
        RteEntry& e = *p;
        if (e.wc_flag) break;
        if (e.grp_addr == grp && e.src_addr == addr) return &e;
    }
    return nullptr;
}

const RteEntry* MrouteTable::exact(netaddr::Ipv4Address grp, netaddr::Ipv4Address addr, bool wc) const {
    return const_cast<MrouteTable*>(this)->exact(grp, addr, wc);
}

RteEntry* MrouteTable::forward(netaddr::Ipv4Address grp, netaddr::Ipv4Address src, std::int32_t iif) {
    for (auto& p : v_) {
        RteEntry& e = *p;
        if (e.grp_addr != grp) continue;
        if (!e.wc_flag) {
            if (e.src_addr != src) continue;
            if (e.in_intf == kIfaceUndef || iif == kIfaceUndef) return &e;
            if (e.in_intf == iif) return &e;
            // A failed RPF check on an SPT entry drops the packet outright.
            if (e.spt_flag) return nullptr;
            // Otherwise keep looking: the (*,G) entry may still match.
            continue;
        }
        if (e.in_intf == kIfaceUndef || iif == kIfaceUndef) return &e;
        if (e.in_intf == iif) return &e;
    }
    return nullptr;
}

void MrouteTable::release(RteEntry& e) {
    if (hooks_.cancel_oif_timeout) {
        for (OifEntry& o : e.oifs) hooks_.cancel_oif_timeout(o);
    }
    if (hooks_.cancel_entry_timers) hooks_.cancel_entry_timers(e);
}

bool MrouteTable::remove(netaddr::Ipv4Address grp, netaddr::Ipv4Address addr, bool wc) {
    RteEntry* e = exact(grp, addr, wc);
    if (e == nullptr) return false;
    return remove_id(e->id);
}

bool MrouteTable::remove_id(RteId id) {
    const auto index = index_of(id);
    if (!index) return false;
    return remove_at(*index);
}

bool MrouteTable::remove_at(std::size_t index) {
    if (index >= v_.size()) return false;
    RteEntry& e = *v_[index];
    const netaddr::Ipv4Address grp = e.grp_addr;
    const RteId id = e.id;
    release(e);
    by_id_.erase(id);
    v_.erase(v_.begin() + static_cast<std::ptrdiff_t>(index));
    if (hooks_.convergence) hooks_.convergence(grp);
    return true;
}

void MrouteTable::clear() {
    while (!v_.empty()) (void)remove_at(v_.size() - 1);
}

// ---- oif add / remove ------------------------------------------------------------------------
OifAdd oif_add(MrouteTable& table, RteEntry& e, std::int32_t iface, netaddr::Ipv4Address addr, double hold_time,
               bool local_member_joined) {
    const SimTime now = table.now();
    if (OifEntry* o = e.find_oif(iface); o != nullptr) {
        if (local_member_joined) {
            o->local_entry = true;
        } else {
            // A refresh keeps the holdtime and the upstream address the record was CREATED with
            // (correction 29.13): the reference model writes both only on the creation path, and
            // computes the new deadline from the stored holdtime while testing the newly passed
            // one for infinity. The two creation sites pass very different holdtimes -- infinite
            // for a local member, the message's holdtime for a Join -- so the difference is
            // reachable on a segment that carries both a receiver and a downstream router.
            o->downstream_entry = true;
            o->last_update_time = now;
            if (!is_infinite(hold_time) && table.hooks().schedule_oif_timeout)
                table.hooks().schedule_oif_timeout(e, *o);
        }
        return OifAdd::Refreshed;
    }
    OifEntry fresh;
    fresh.out_intf = iface;
    fresh.hold_time = hold_time;
    fresh.last_update_time = now;
    // Assigned on creation whatever the caller is, as the reference model does; it is only
    // meaningful for a downstream record, which is the one that carries a real address.
    fresh.out_intf_addr = addr;
    if (local_member_joined) {
        fresh.local_entry = true;
    } else {
        fresh.downstream_entry = true;
    }
    e.oifs.push_back(fresh);
    OifEntry& added = e.oifs.back();
    if (!local_member_joined && added.expires() && table.hooks().schedule_oif_timeout)
        table.hooks().schedule_oif_timeout(e, added);
    if (table.hooks().convergence) table.hooks().convergence(e.grp_addr);
    return OifAdd::Created;
}

bool oif_remove(MrouteTable& table, RteEntry& e, std::int32_t iface, bool local_member_left) {
    for (auto it = e.oifs.begin(); it != e.oifs.end(); ++it) {
        if (it->out_intf != iface) continue;
        if (local_member_left) {
            it->local_entry = false;
        } else {
            it->downstream_entry = false;
        }
        if (it->local_entry || it->downstream_entry) return false;
        if (table.hooks().cancel_oif_timeout) table.hooks().cancel_oif_timeout(*it);
        e.oifs.erase(it);
        return true;
    }
    return false;
}

bool oif_sets_equal(const RteEntry& a, const RteEntry& b) {
    if (a.oifs.size() != b.oifs.size()) return false;
    for (const OifEntry& o : b.oifs) {
        if (a.find_oif(o.out_intf) == nullptr) return false;
    }
    return true;
}

void oif_list_copy(MrouteTable& table, const RteEntry& from, RteEntry& to) {
    to.oifs.clear();
    to.oifs.reserve(from.oifs.size());
    for (const OifEntry& o : from.oifs) {
        OifEntry copy = o;
        copy.timeout = process::Evhandle{};  // the copy must get an event of its OWN
        to.oifs.push_back(copy);
    }
    // The deep copy is our fix for the reference model's shared oif records (deviation 26.4b),
    // and an inherited record keeps its own creation time and holdtime, so it needs its own
    // expiry event or it becomes immortal and keeps the entry it belongs to alive for ever
    // (correction 29.14). `to` must already be in the table: the event keys on `RteId`.
    if (!table.hooks().schedule_oif_timeout) return;
    for (OifEntry& copy : to.oifs) {
        if (!copy.downstream_entry || !copy.expires()) continue;
        table.hooks().schedule_oif_timeout(to, copy);
    }
}

}  // namespace netlab::multicast
