#pragma once
// The RIP route table and the arithmetic around it: spec sections 2.3, 8, 10.3 and 11.4.
//
// Everything in this header is a pure function of its arguments or a container, so every rule of
// the protocol's decision-making can be tested without a simulation.
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "netlab/ip/iface.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/netaddr/lpm.hpp"
#include "netlab/process/types.hpp"
#include "netlab/rip/constants.hpp"
#include "netlab/rip/formats.hpp"

namespace netlab::rip {

// ---- spec 2.3: one route entry -----------------------------------------------------------------
struct RteEntry {
    // Index into IP's interface table of the interface the update came in on; also the outgoing
    // interface of the route. -1 for a redistributed route (spec 12.2), which is why split
    // horizon can never suppress one.
    std::int32_t intf_rcvd = -1;
    std::string intf_name;
    netaddr::Ipv4Address dest_net_addr{};
    netaddr::Ipv4Address next_addr = ipc_addr_invalid();
    netaddr::Ipv4Address dest_net_smask{};
    int metric = 0;
    bool route_change_flag = false;
    bool garbage_collection_started = false;
    bool permanent = false;
    int route_tag = RIPC_INVAL_TAG;
    // The one timer handle: either the route-invalid timer or the flush timer, never both
    // (spec 2.3). `timer_state` is the id of the interrupt-state record the pending event
    // carries, so a cancelled event's record can be released without op_ev_state.
    process::Evhandle timer{};
    std::int64_t timer_state = -1;

    netaddr::Ipv4Prefix prefix() const {
        return netaddr::Ipv4Prefix{dest_net_addr,
                                   netaddr::Ipv4Prefix::mask_length(dest_net_smask).value_or(32u)};
    }
};

// ---- spec 8.8: classful helpers ----------------------------------------------------------------
// `rip_net_address`: the address masked with its own classful default mask.
netaddr::Ipv4Address rip_net_address(netaddr::Ipv4Address a);
netaddr::Ipv4Address classful_default_mask(netaddr::Ipv4Address a);
// The mask a RIPv1 update for `dest` received on (or sent from) `iface` is stored with. A null
// interface gives the classful default mask of `dest`.
netaddr::Ipv4Address rip_smask_select(const ip::Iface* iface, netaddr::Ipv4Address dest);

// ---- spec 8.2: metric arithmetic ---------------------------------------------------------------
// min(advertised + cost, 16), computed without signed overflow and floored at 0. 16 is both
// infinity and the clamp. The reference adds two plain `int`s and clamps afterwards, which is
// undefined behaviour for an advertised metric near INT_MAX; the saturating form agrees with it
// for every metric the protocol can carry (spec 18.12m).
int rip_metric_add(int advertised, int cost);
// The metric of a route LEARNED from a neighbour. It is `rip_metric_add` floored at 1: a route
// reached through a neighbour is at least one hop away, so it can never be a metric-0
// (directly-connected) entry, whatever the interface `Cost` and the advertised metric are
// (spec 8.2, 18.12n). The floor only ever bites on an interface whose `Cost` is 0.
int rip_metric_learned(int advertised, int cost);

// ---- spec 8.5 / 8.4: classification and preference ---------------------------------------------
bool rte_entry_is_directly_connected(const RteEntry& e);
// true when the entry is one RIP itself put in IP's forwarding table. A redistributed entry is
// marked by `intf_rcvd < 0` (spec 12.2) and is never installed by RIP (spec 8.5), so neither its
// poisoning nor its flush may touch the FIB.
inline bool rte_entry_is_rip_owned_in_fib(const RteEntry& e) { return e.intf_rcvd >= 0; }
bool rte_entry_is_redistributed(const RteEntry& e);
// true when `nw` should replace `existing` (either may be null).
bool new_rte_entry_is_better(const RteEntry* existing, const RteEntry* nw);

// ---- spec 10.2: what one advertisement mode does with an entry ---------------------------------
enum class AdvertiseAction : std::uint8_t { Emit, Suppress, Poison };
AdvertiseAction advertise_decision(AdvertiseMode mode, const RteEntry& e, std::int32_t out_iface);

// ---- spec 10.3: what goes in one entry slot ----------------------------------------------------
struct SlotInput {
    const RteEntry* entry = nullptr;
    ip::AddressRange out_range{};      // the address range the message is sourced from
    VersionMode send_version = VersionMode::RIPv1;
    int update_version = static_cast<int>(VersionMode::RIPv1);
    bool auto_summary = true;
    int metric = 0;                    // the metric the advertisement mode decided on
};
RteUpdate build_slot(const SlotInput& in);

// ---- the table ---------------------------------------------------------------------------------
// An `oms_ptree` of depth 32 keyed by (address, mask length): exactly one entry per prefix
// (spec 2.3). Iteration is ascending by (network, length) — the order the advertisement loop
// walks and therefore observable in every message (spec 19.7).
class RipRouteTable {
public:
    RipRouteTable() = default;
    explicit RipRouteTable(std::uint32_t admin) : admin_(admin) {}

    std::uint32_t admin() const { return admin_; }
    void set_admin(std::uint32_t a) { admin_ = a; }

    // spec 8.1: `best_match` true is a longest-prefix lookup of `dest` with the mask ignored,
    // false an exact (address, mask length) lookup. Every call site passes
    // `best_match = (VERSION == RIPv1)`.
    RteEntry* lookup(netaddr::Ipv4Address dest, netaddr::Ipv4Address mask, bool best_match);
    const RteEntry* lookup(netaddr::Ipv4Address dest, netaddr::Ipv4Address mask, bool best_match) const;

    RteEntry* find(const netaddr::Ipv4Prefix& p);
    RteEntry* insert(RteEntry e);
    bool erase(const netaddr::Ipv4Prefix& p);
    void clear() { tree_.clear(); }
    std::size_t size() const { return tree_.size(); }

    // Pointers to every entry, in (network, length) order. Stable until an entry is erased.
    std::vector<RteEntry*> entries();
    std::vector<const RteEntry*> entries() const;

private:
    netaddr::Ipv4PrefixTable<RteEntry> tree_{};
    std::uint32_t admin_ = 120;
};

}  // namespace netlab::rip
