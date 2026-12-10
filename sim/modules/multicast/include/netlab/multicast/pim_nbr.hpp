#pragma once
// PIM-SM neighbours and the DR election (spec 14.4, 14.5, 16.3, 16.4).
//
// Two facts shape the data model. There is NO per-neighbour timeout event: only the DR has one,
// and every other neighbour is garbage collected lazily by the expiry sweep at the top of a DR
// election, so a neighbour that goes silent stays in the list until something triggers an
// election on its interface. And the neighbour lookup is by ADDRESS ONLY, so a neighbour that
// moves to another interface keeps its original interface number for ever.
#include <cstdint>
#include <functional>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/process/types.hpp"
#include "netlab/multicast/types.hpp"

namespace netlab::multicast {

// Dense per-node identity of a neighbour record, so the DR entry can name one without holding a
// pointer into a container that the expiry sweep mutates.
using NbrId = std::uint64_t;
inline constexpr NbrId kNoNbr = 0;

struct NbrEntry {
    NbrId id = kNoNbr;
    netaddr::Ipv4Address nbr_ip_addr{};  // the source address of its Hello
    std::int32_t intf_num = kIfaceUndef;
    bool dr_flag = false;  // this neighbour is the DR on that interface
    double hold_time = 105.0;  // seconds, as advertised; 3.5 x the default 30 s hello period
    SimTime last_update_time{};

    SimTime expire_time() const { return last_update_time + SimTime::from_seconds(hold_time); }
    bool expires() const { return !is_infinite(hold_time); }
};

struct DrEntry {
    // A slot exists only for a PIM-SM-enabled interface; every lookup of the array checks for an
    // absent slot and ends the simulation if it finds one (spec 16.0).
    bool present = false;
    netaddr::Ipv4Address dr_ip_addr{};
    bool i_am_dr_flag = false;
    NbrId nbr_id = kNoNbr;  // the DR's neighbour record, kNoNbr when this router is the DR
    process::Evhandle timeout{};
};

struct PimNbrHooks {
    std::function<SimTime()> clock;
    // Reschedules the DR's hold-time expiry at `nbr.expire_time()` with code 1000 + iface,
    // cancelling any pending one first. Never called for an infinite holdtime.
    std::function<void(std::int32_t, const NbrEntry&)> schedule_dr_timeout;
    std::function<void(std::int32_t)> cancel_dr_timeout;
};

class PimNeighbours {
public:
    void set_hooks(PimNbrHooks h) { hooks_ = std::move(h); }
    const PimNbrHooks& hooks() const { return hooks_; }
    SimTime now() const { return hooks_.clock ? hooks_.clock() : SimTime{}; }

    // Searched by ADDRESS ONLY, never by (address, interface) (spec 16.2).
    NbrEntry* find(netaddr::Ipv4Address addr);
    const NbrEntry* find(netaddr::Ipv4Address addr) const;
    NbrEntry* by_id(NbrId id);
    const NbrEntry* by_id(NbrId id) const;
    // Appends at the tail.
    NbrEntry& add(netaddr::Ipv4Address addr, std::int32_t iface, double hold_time);
    bool remove_id(NbrId id);
    // Every neighbour whose interface is in [first, last] (a link failure, spec 20.1).
    std::size_t remove_on_ifaces(std::int32_t first, std::int32_t last);
    void clear() { v_.clear(); }

    const std::vector<NbrEntry>& all() const { return v_; }
    std::size_t size() const { return v_.size(); }

private:
    std::vector<NbrEntry> v_;
    PimNbrHooks hooks_{};
    NbrId next_id_ = 1;
};

class DrArray {
public:
    void resize(std::size_t n) { slots_.assign(n, DrEntry{}); }
    std::size_t size() const { return slots_.size(); }
    // The slot of `iface`, or nullptr when the index is out of range or the slot is absent.
    DrEntry* at(std::int32_t iface);
    const DrEntry* at(std::int32_t iface) const;
    // Creates the slot of a PIM-SM-enabled interface with "I am the DR" and this router's own
    // address on it (spec 16.0).
    DrEntry* create(std::int32_t iface, netaddr::Ipv4Address own_addr);
    std::vector<DrEntry>& slots() { return slots_; }
    const std::vector<DrEntry>& slots() const { return slots_; }

private:
    std::vector<DrEntry> slots_;
};

// The DR election of spec 16.3. The tie-break is "highest IP address wins", full stop: the
// per-interface PIM `Priority` attribute is never read (deviation 26.2f).
//
// `dr_timed_out` makes this router the DR first, so a timeout ALWAYS changes the DR and the
// surviving neighbours then take the role back if any of them has a higher address. The sweep at
// the top is where ALL non-DR neighbour expiry happens, and it uses a 1 ns tolerance, so a
// neighbour whose expiry is exactly `now` IS expired.
//
// Unlike OPNET we clear `dr_flag` on the record actually being displaced rather than on
// whichever record the DR entry happened to point at when the loop started (deviation 26.4d).
// Returns true when the DR changed.
bool perform_dr_election(PimNeighbours& nbrs, DrArray& drs, std::int32_t iface, netaddr::Ipv4Address own_addr,
                         bool dr_timed_out);

// The 1 ns slack the expiry comparison uses.
inline constexpr SimTime kDrExpiryTolerance = SimTime::from_ns(1);

}  // namespace netlab::multicast
