#pragma once
// Link-state support: LSP generation, flooding with the SRM/SSN flags, the CSNP/PSNP
// synchronisation and the retransmission walk
// (spec-isis.md sections 8.2, 12 and 13).
#include <cstdint>
#include <memory>
#include <vector>

#include "netlab/isis/defs.hpp"

namespace netlab::isis {

// ---- flag helpers (spec 12.1) -----------------------------------------------------------------
// `..._all_in_level` is restricted to the interfaces that have an FSM at that level.
void lsp_flag_set_all_in_level(const System& sys, Pdu& lsp, LspFlag flag, Level level);
void lsp_flag_clear_all_in_level(const System& sys, Pdu& lsp, LspFlag flag, Level level);

// ---- flooding (spec 12.2) ---------------------------------------------------------------------
// Sends a copy of `lsp` out of every interface of its level whose SRM flag is set and which has
// at least one `Up` neighbour, clearing SRM again on a broadcast circuit only.
std::size_t ls_flood(System& sys, Pdu& lsp);

// ---- receiving (spec 12.3, 12.4) --------------------------------------------------------------
// Takes ownership of the received LSP: it is either installed in the database or destroyed.
void ls_lsp_pdu_rcvd(System& sys, IntfFsm& fsm, std::unique_ptr<Pdu> lsp);
// A CSNP or PSNP: the ordered merge against the local database.
void ls_snp_pdu_rcvd(System& sys, IntfFsm& fsm, const Pdu& snp);

// ---- sending CSNPs and PSNPs (spec 12.5) ------------------------------------------------------
// For a PSNP, only the LSPs whose SSN flag is set for this interface, clearing the flag as it
// goes; for a CSNP, every LSP of the level.
std::vector<LspEntry> ls_lsp_entries_list_create(System& sys, IntfFsm& fsm, PduType type);
void ls_snp_pdu_send(System& sys, IntfFsm& fsm, PduType type);
void ls_csnp_pdu_send(System& sys, IntfFsm& fsm);
void ls_psnp_pdu_send(System& sys, IntfFsm& fsm);

// ---- retransmission (spec 12.6) ---------------------------------------------------------------
std::size_t ls_lsp_retransmit(System& sys, IntfFsm& fsm);

// ---- generation (spec 13, 8.2) ----------------------------------------------------------------
// Builds, installs and floods this level's LSP. Returns false when a guard refused.
bool ls_lsp_generate(System& sys, Level level);
// The pseudonode LSP of a circuit on which we are the DIS (spec 8.2).
bool ls_psn_lsp_generate(System& sys, IntfFsm& fsm);

// ---- scheduling helpers -----------------------------------------------------------------------
// A route calculation at `now + delay` for the address families both `families` and the node
// support, reusing a pending event where one exists (spec 12.3, 5.6).
void schedule_route_calc(System& sys, IpSupport families, double delay);
// A process interrupt to the root process at `at` with `code`, which is how both the LS-change
// codes (4..9) and the route-calculation codes (1/40/41) reach it (spec 4).
void post_to_root(System& sys, SimTime at, int code);

}  // namespace netlab::isis
