#pragma once
// Interface-level support: PDU transmission over IP, the hello PDUs, the acceptance checks, the
// DIS election and every periodic timer of a circuit
// (spec-isis.md sections 5.8, 7, 8.1, 9.1, 9.3, 9.5, 10.2).
//
// Every timer follows one shape: if the handle is invalid or has no pending event, do the work
// now and schedule the next call, with the setter itself as the callback. Calling a setter
// therefore both fires immediately and starts the periodic chain, and a second caller (the other
// level of a level-1-2 point-to-point circuit) finds the handle pending and does nothing, which
// is exactly how one ISH and one IIH chain end up serving both levels (spec 6.2).
#include <cstdint>
#include <memory>
#include <vector>

#include "netlab/isis/defs.hpp"

namespace netlab::isis {

// ---- transmission -----------------------------------------------------------------------------
// Builds the packet and hands it to ip_encap. Sends nothing when the parent interface's coarse
// state is not Up (spec 9.1).
void interface_pdu_send(System& sys, Interface& intf, const Pdu& pdu);

// ---- the hello PDUs ---------------------------------------------------------------------------
void interface_ish_pdu_send(System& sys, Interface& intf);
// A LAN IIH on a broadcast circuit, a point-to-point IIH on a point-to-point one (spec 9.5).
void interface_iih_pdu_send(System& sys, IntfFsm& fsm);
// The IS-Neighbours list an outgoing IIH carries: every neighbour of this (interface, level)
// that is `Initializing` or `Up` and whose family support intersects `family` (spec 7.2).
std::vector<SystemNeighbor> iih_nbr_list_get(const IntfFsm& fsm, IpSupport family);

// ---- acceptance -------------------------------------------------------------------------------
// Does the IIH list us? (spec 7.2)
bool iih_is_two_way(const System& sys, const Interface& intf, const Pdu& pdu);
// `isis_interface_iih_pdu_check` (spec 7.3): accept/reject, and `force_to_l2` when the areas do
// not match but level-2 is still possible.
bool iih_pdu_check(const System& sys, const Interface& intf, const Pdu& pdu, bool& force_to_l2);

// ---- the DIS election (spec 8.1) --------------------------------------------------------------
DisStatus dis_elect(IntfFsm& fsm);

// ---- receive-side helpers ---------------------------------------------------------------------
// The point-to-point ISH handshake (spec 7.1). Returns false when the ISH was ignored.
bool ish_pdu_rcvd(IntfFsm& fsm, const Pdu& pdu);
// A LAN IIH (spec 7.2). Takes ownership of the PDU.
void lan_iih_pdu_rcvd(IntfFsm& fsm, std::unique_ptr<Pdu> pdu);
// Reads a neighbour's address-family support out of an IIH's MT TLV; a missing TLV reads as
// IPv4-only (spec 6.5, 7.2).
void neighbor_absorb_iih(Neighbor& nbr, const Pdu& pdu);

// ---- timers (spec 5.8) ------------------------------------------------------------------------
void lan_iih_timer_set(IntfFsm& fsm);
void ish_timer_set(Interface& intf, System& sys);
// Takes the interface FSM, not the neighbour: see the note in interface.cpp.
void p2p_iih_timer_set(IntfFsm& fsm);
void wait_timer_set(IntfFsm& fsm);
void csnp_timer_set(IntfFsm& fsm);
void psnp_timer_set(IntfFsm& fsm);
// Cancels SIX handles: this level's LAN IIH, wait, CSNP and PSNP, and the ISH and
// point-to-point IIH handles on the shared parent interface (spec 5.2).
void interface_timers_cancel(IntfFsm& fsm);

}  // namespace netlab::isis
