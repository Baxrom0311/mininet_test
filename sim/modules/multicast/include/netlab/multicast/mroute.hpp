#pragma once
// The multicast route table of PIM-SM (spec 14): route entries ordered with (S,G) at the head
// and (*,G) at the tail, each with an ordered outgoing-interface list, the three lookups of
// 14.8 and the oif add/remove rules of 14.3.
//
// Everything is an ORDERED container and its order is observable (spec 14.9, 18.6): the lookups
// are one-sided scans that depend on it and the periodic Join/Prune puts the table's order on
// the wire. Entries are held by `unique_ptr` so an entry's address survives insertion and
// removal of other entries; timers never reference an entry by address, only by `RteId`, so no
// pointer value can reach a result.
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/process/types.hpp"
#include "netlab/multicast/types.hpp"

namespace netlab::multicast {

// Dense per-node identity of a route entry, assigned in creation order and never reused. It is
// what a timer carries, so a pending event can always be matched to an entry that may since
// have moved in the table.
using RteId = std::uint64_t;
inline constexpr RteId kNoRte = 0;

// ---- the oif (outgoing interface) entry (spec 14.3) ------------------------------------------
struct OifEntry {
    std::int32_t out_intf = kIfaceUndef;  // an interface index, or kLocalGroupIface
    // The two flags are the whole of the local-vs-downstream bookkeeping, and they are what
    // makes a leave safe: an oif is removed only when BOTH are clear.
    bool local_entry = false;       // group members on this interface's own LAN (from IGMP)
    bool downstream_entry = false;  // a downstream router joined through this interface
    netaddr::Ipv4Address out_intf_addr{};  // the downstream router that joined
    double hold_time = 210.0;              // seconds; kInfiniteHoldtime never expires
    SimTime last_update_time{};
    process::Evhandle timeout{};

    SimTime expire_time() const { return last_update_time + SimTime::from_seconds(hold_time); }
    bool expires() const { return !is_infinite(hold_time); }
};

// Per-source byte counter of a (*,G) entry (spec 19.4). The field is named `byte_count` in the
// model and holds BITS.
struct PktCount {
    netaddr::Ipv4Address src_addr{};
    std::uint64_t byte_count = 0;
    bool spt_entry_exists = false;
};

// ---- the route entry (spec 14.2) -------------------------------------------------------------
struct RteEntry {
    RteId id = kNoRte;
    netaddr::Ipv4Address src_addr{};  // S, or the RP's address for a (*,G) entry
    netaddr::Ipv4Address grp_addr{};
    bool wc_flag = false;
    bool rpt_flag = false;
    bool spt_flag = false;
    std::int32_t in_intf = kIfaceUndef;    // the RPF (incoming) interface index
    netaddr::Ipv4Address in_intf_addr{};   // the UPSTREAM NEIGHBOUR's address, despite the name
    std::vector<OifEntry> oifs;
    // Null until needed, and only ever created on a (*,G) entry: the data-rate sweep skips an
    // entry whose counter list does not exist (spec 19.8).
    bool pkt_counts_created = false;
    std::vector<PktCount> pkt_counts;
    bool send_register_msgs = true;   // false while a register-suppression timer runs
    bool send_reg_stop_msgs = true;   // false while a register-stop-suppression timer runs
    process::Evhandle data_timeout{};
    process::Evhandle send_reg_stop{};
    process::Evhandle send_reg{};

    OifEntry* find_oif(std::int32_t iface);
    const OifEntry* find_oif(std::int32_t iface) const;
    PktCount* find_count(netaddr::Ipv4Address src);
    // Creates the counter list if it does not exist yet, then the record for `src` if absent.
    PktCount& count_for(netaddr::Ipv4Address src);
    bool remove_count(netaddr::Ipv4Address src);
};

// Only four combinations of the three flags are legal; any other is a fatal error in the model
// (spec 14.2). `Invalid` is what the caller must report as one.
EntryType classify(const RteEntry& e);

// ---- the table -------------------------------------------------------------------------------
// Hooks the owner (the PIM-SM process) installs so the table can drive the per-oif expiry event
// and the routing-convergence statistic without knowing about the kernel.
struct MrouteHooks {
    // (Re)schedules an oif's expiry at `oif.expire_time()` -- `last_update_time` plus the
    // holdtime the record was CREATED with -- cancelling any pending one first. A refresh that
    // carries an infinite holdtime does not reschedule at all (correction 29.13).
    std::function<void(RteEntry&, OifEntry&)> schedule_oif_timeout;
    std::function<void(OifEntry&)> cancel_oif_timeout;
    // Cancels an entry's data-timeout and the two suppression timers (spec 20.1).
    std::function<void(RteEntry&)> cancel_entry_timers;
    // One routing-convergence event per table change, keyed by group (spec 20.3).
    std::function<void(netaddr::Ipv4Address)> convergence;
    std::function<SimTime()> clock;
};

class MrouteTable {
public:
    void set_hooks(MrouteHooks h) { hooks_ = std::move(h); }
    const MrouteHooks& hooks() const { return hooks_; }
    SimTime now() const { return hooks_.clock ? hooks_.clock() : SimTime{}; }

    // Inserts at the TAIL when `wc` is true and at the HEAD when it is false (spec 14.9), and
    // triggers a convergence event. `e.id` is assigned here.
    RteEntry& add(RteEntry e, bool wc);

    std::size_t size() const { return v_.size(); }
    bool empty() const { return v_.empty(); }
    RteEntry& at(std::size_t i) { return *v_[i]; }
    const RteEntry& at(std::size_t i) const { return *v_[i]; }
    // O(log n) through the id index: the forwarding path and every timer callback revalidate
    // their entry by id, because an intervening call may have removed it.
    RteEntry* by_id(RteId id);
    const RteEntry* by_id(RteId id) const;
    // A scan, used only by `remove_id`, where erasing the entry costs a scan anyway.
    std::optional<std::size_t> index_of(RteId id) const;

    // (a) exact(G, A, wc) -- "the entry with this group, this address and this WC bit", ignoring
    // the incoming interface. The search is one-sided because of the table's order: from the
    // TAIL for `wc == true`, stopping at the first non-WC entry; from the HEAD otherwise,
    // stopping at the first WC entry (spec 14.8a). For a (*,G) entry `addr` is the RP's address.
    RteEntry* exact(netaddr::Ipv4Address grp, netaddr::Ipv4Address addr, bool wc);
    const RteEntry* exact(netaddr::Ipv4Address grp, netaddr::Ipv4Address addr, bool wc) const;

    // (b) forward(G, S, iif) -- the entry to forward a datagram with, including the RPF check
    // (spec 14.8b). An `in_intf` of kIfaceUndef means "I am the RP, accept from anywhere"; an
    // `iif` of kIfaceUndef from the caller means "do not RPF-check"; and a failed RPF check on
    // an SPT entry aborts the whole search and drops the packet, whereas a failed check on a
    // non-SPT (S,G) entry lets the (*,G) entry be used instead.
    RteEntry* forward(netaddr::Ipv4Address grp, netaddr::Ipv4Address src, std::int32_t iif);

    // Removes the entry `exact(grp, addr, wc)` finds. Cancels its timers (including every oif's)
    // and triggers a convergence event.
    bool remove(netaddr::Ipv4Address grp, netaddr::Ipv4Address addr, bool wc);
    bool remove_id(RteId id);
    bool remove_at(std::size_t index);
    // Removes every entry (node failure, spec 20.1); one convergence event per entry.
    void clear();

private:
    void release(RteEntry& e);

    // A deque, because a non-WC entry is inserted at the HEAD (spec 14.9) and the table of a
    // busy RP holds thousands of (S,G) entries; the order is observable, so nothing else about
    // the container may change.
    std::deque<std::unique_ptr<RteEntry>> v_;
    // id -> entry, so `by_id` is a lookup instead of a scan. An entry's address is stable for as
    // long as it is in the table (`unique_ptr`), so the pointer is safe to cache here.
    std::map<RteId, RteEntry*> by_id_;
    MrouteHooks hooks_{};
    RteId next_id_ = 1;
};

// ---- oif add / remove (spec 14.3, 18.7) ------------------------------------------------------
enum class OifAdd : std::uint8_t { Created, Refreshed };
// Adds or refreshes the oif for `iface`. A refresh of a downstream oif resets its
// `last_update_time` and reschedules its expiry, which is how the periodic Join/Prune keeps a
// downstream oif alive. A local oif schedules nothing and never times out. Only the "interface
// not already present" path triggers a convergence event.
OifAdd oif_add(MrouteTable& table, RteEntry& e, std::int32_t iface, netaddr::Ipv4Address addr, double hold_time,
               bool local_member_joined);
// Clears one of the two flags and removes the oif when both are clear. Returns true when the
// oif record itself disappeared.
bool oif_remove(MrouteTable& table, RteEntry& e, std::int32_t iface, bool local_member_left);

// The oif lists of two entries agree as SETS of interface indices (spec 18.3; OPNET compares
// them positionally because of an indexing defect -- deviation 26.4c).
bool oif_sets_equal(const RteEntry& a, const RteEntry& b);

// A deep copy of `from`'s oif list into `to` (deviation 26.4b: OPNET shares the oif records).
// Timer handles are NOT copied: the copy's oifs own no pending event.
// Replaces `to`'s oif list with a deep copy of `from`'s (deviation 26.4b) and gives every
// copied downstream record its own expiry event, so an inherited oif expires at its own
// `last_update_time + hold_time` (correction 29.14). `to` must already be in `table`.
void oif_list_copy(MrouteTable& table, const RteEntry& from, RteEntry& to);

}  // namespace netlab::multicast
