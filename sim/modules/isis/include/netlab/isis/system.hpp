#pragma once
// The system-level support functions: the LSP database, the IS-IS route table, the push into
// IP's common route table, and the interface/neighbour lifecycle
// (spec-isis.md sections 11.2, 14.4, 14.5, 6.7, 7).
//
// These are the free functions OPNET keeps in `isis_system_support.ex.c`,
// `isis_interface_support.ex.c` and `isis_neighbor_support.ex.c`. They must be called from
// inside a process invocation of the IS-IS module, because they schedule events, create
// processes and write statistics.
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "netlab/isis/defs.hpp"

namespace netlab::isis {

// ---- the LSP database (spec 11.2) -------------------------------------------------------------
AreaLspDb* lsp_dbase_get(System& sys, Level level);
const AreaLspDb* lsp_dbase_find(const System& sys, Level level);
// A prefix comparison over the shorter of the two ids, as `isis_system_lsp_lookup` does, and it
// marks the area database dirty even on a pure lookup (spec 11.2).
Pdu* lsp_lookup(System& sys, Level level, const Id& lsp_id);
const Pdu* lsp_lookup_const(const System& sys, Level level, const Id& lsp_id);
std::unique_ptr<Pdu> lsp_remove(System& sys, Level level, const Id& lsp_id);
// Inserts in id order, sizes the SRM/SSN arrays, returns any displaced LSP with the same id (the
// caller destroys it), marks the covered topologies dirty and fires the convergence trigger for
// a sequence number greater than 0.
std::unique_ptr<Pdu> lsp_install(System& sys, Level level, std::unique_ptr<Pdu> lsp);
std::vector<Pdu*> area_lsp_all(System& sys, Level level);
std::size_t lsp_count(const System& sys, Level level);

// ---- the IS-IS route table (spec 14.4) --------------------------------------------------------
// One destination of one SPF run. `now` is the marker that decides whether a prefix has already
// been touched in this run.
bool route_install(System& sys, RteType type, const netaddr::Ipv4Prefix& dest, std::uint64_t cost,
                   const std::vector<RteNextHop>& next_hops, SimTime now);
// `isis_system_old_routes_update` (spec 14.5, and spec correction 23.1, read from the reference
// model): after a calculation of one level, walk the whole route table once and
//
//  * skip an entry that this run did not recompute when its own level's table did not change
//    (which is what stops a level-2 calculation from deleting the level-1 routes);
//  * delete an entry that this run did not recompute when its level's table DID change, from
//    the IS-IS table and from IP;
//  * re-install an entry that this run did recompute: when it existed before, as a withdrawal
//    followed by an installation -- the model pushes every update that way, changed or not.
struct PushCounts {
    std::size_t added = 0;
    std::size_t changed = 0;
    std::size_t deleted = 0;
    std::size_t skipped = 0;
};
PushCounts old_routes_update(System& sys, Level level, bool changed, SimTime now);

// Deletes every IS-IS route from the IP table (a node failure, spec 4.4).
std::size_t routes_delete_from_ip(System& sys);
// The administrative distance a prefix is installed with: `Administrative Weight`, optionally
// overridden by the `Administrative Weight (Prefix)` table (spec 14.5).
std::int64_t admin_weight_for(const System& sys, const netaddr::Ipv4Prefix& dest);

// ---- interfaces and neighbours (spec 6.7, 7) --------------------------------------------------
IntfFsm* interface_fsm_create(System& sys, Interface& intf, IntfLevel level);
// Starts the neighbour in `Initializing` with no address, no LAN id and no IP support, inserts
// it at the HEAD of the list, creates its process and invokes it with the init code. Because
// `neighbor_create` pre-sets the state, the child's first `state_change` notifies nobody
// (spec 6.8).
Neighbor* neighbor_create(IntfFsm& fsm, const Id& system_id);
// Invokes the child with the kill code and frees the neighbour; the child's process destroys
// itself from its own `Down` enter executive.
void neighbor_destroy(IntfFsm& fsm, Neighbor* nbr);
// The interface removes the neighbour from its list and destroys it (the hold timer's callback).
void interface_seek_and_destroy_neighbor(IntfFsm& fsm, Neighbor* nbr);
// Cancels the old handle and arms a new one at `now + holding_time`, subject to the
// simulation-efficiency test. The only call site is the `Up` enter executive (spec 6.7).
void hold_timer_reset(Neighbor& nbr, std::uint32_t holding_time);
void hold_timer_expired(void* arg);

// `isis_ls_sim_efficiency_check` (spec 5.8): true when the global is off, or when it is on and
// `now + interval < Isis_Stop_Time`. The model's parameter is an `int`, so a fractional interval
// -- the DIS's hello interval of 10/3, or a hold time that is already integral -- is truncated
// before the comparison; we truncate too.
bool sim_efficiency_check(const System& sys, double interval);

// The interface a PDU arrived on, found by the receiving interface index (spec 21.4: our IP
// indication ICI carries the index, which is strictly better than OPNET's address lookup).
Interface* intf_from_index(System& sys, std::int32_t index);

// Destroys every interface FSM and neighbour of the system (teardown).
void system_shutdown(System& sys);

}  // namespace netlab::isis
