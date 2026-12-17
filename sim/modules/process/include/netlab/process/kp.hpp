#pragma once
// Kernel Procedure (KP) compatibility layer: the OPNET-style op_* procedure families with the
// same names and observable semantics, implemented from scratch on top of ProcessorModule /
// Network. Every procedure operates on the *current process context*: the process whose
// executive is running on this thread (set by the module handler for the duration of an
// invocation). Outside an invocation they return KpError::NoContext.
//
// Procedures that cannot be implemented yet are declared and return KpError::Unimplemented;
// sim/docs/process-kp-coverage.md (generated from coverage.cpp) lists the status of every name.
//
// Times: SimTime overloads are canonical; `double` overloads take seconds (OPNET style).
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/packet/ici.hpp"
#include "netlab/packet/packet.hpp"
#include "netlab/process/module.hpp"
#include "netlab/process/types.hpp"
#include "netlab/rng/generator.hpp"
#include "netlab/rng/pdf_spec.hpp"

namespace netlab::process::kp {

// ---- constants (OPNET vocabulary mapped onto our enums) -------------------------------------
inline constexpr int OPC_STAT_INDEX_NONE = kStatIndexNone;
inline constexpr StatScope OPC_STAT_LOCAL = StatScope::Local;
inline constexpr StatScope OPC_STAT_GLOBAL = StatScope::Global;
inline constexpr std::int32_t OPC_QPOS_HEAD = static_cast<std::int32_t>(QPos::Head);
inline constexpr std::int32_t OPC_QPOS_TAIL = static_cast<std::int32_t>(QPos::Tail);
inline constexpr std::int32_t OPC_QPOS_PRIO = static_cast<std::int32_t>(QPos::Prio);
inline constexpr QIns OPC_QINS_OK = QIns::Ok;
inline constexpr QIns OPC_QINS_FAIL = QIns::Fail;
// Only PKSIZE, BITSIZE and DELAY are evidenced in the studied installation (46/11/12 call
// sites); the names below them are plausible but UNVERIFIED -- neither the kernel's own name
// list nor the model library mentions them, so they may be spelled differently.
inline constexpr QStat OPC_QSTAT_PKSIZE = QStat::PkSize;
inline constexpr QStat OPC_QSTAT_BITSIZE = QStat::BitSize;
inline constexpr QStat OPC_QSTAT_PKSIZE_MAX = QStat::PkSizeMax;
inline constexpr QStat OPC_QSTAT_BITSIZE_MAX = QStat::BitSizeMax;
inline constexpr QStat OPC_QSTAT_PKSIZE_AVG = QStat::PkSizeAvg;
inline constexpr QStat OPC_QSTAT_BITSIZE_AVG = QStat::BitSizeAvg;
inline constexpr QStat OPC_QSTAT_OVERFLOWS = QStat::Overflows;
inline constexpr QStat OPC_QSTAT_UNDERFLOWS = QStat::Underflows;
inline constexpr QStat OPC_QSTAT_DELAY = QStat::Delay;  // verified
inline constexpr QStat OPC_QSTAT_DELAY_MAX = QStat::DelayMax;
inline constexpr QStat OPC_QSTAT_FREE_PKSIZE = QStat::FreePkSize;
inline constexpr QStat OPC_QSTAT_FREE_BITSIZE = QStat::FreeBitSize;
inline constexpr QStat OPC_QSTAT_UTIL = QStat::Util;
inline constexpr IntrptType OPC_INTRPT_BEGSIM = IntrptType::BeginSim;
inline constexpr IntrptType OPC_INTRPT_ENDSIM = IntrptType::EndSim;
inline constexpr IntrptType OPC_INTRPT_STRM = IntrptType::Stream;
inline constexpr IntrptType OPC_INTRPT_SELF = IntrptType::Self;
inline constexpr IntrptType OPC_INTRPT_REMOTE = IntrptType::Remote;
inline constexpr IntrptType OPC_INTRPT_PROCESS = IntrptType::Process;
inline constexpr IntrptType OPC_INTRPT_STAT = IntrptType::Stat;
inline constexpr IntrptType OPC_INTRPT_ACCESS = IntrptType::Access;
inline constexpr IntrptType OPC_INTRPT_FAIL = IntrptType::Fail;
inline constexpr IntrptType OPC_INTRPT_RECOVER = IntrptType::Recover;
inline constexpr IntrptType OPC_INTRPT_REGULAR = IntrptType::Regular;
inline constexpr IntrptType OPC_INTRPT_PROCEDURE = IntrptType::Procedure;
inline constexpr IntrptType OPC_INTRPT_MCAST = IntrptType::Mcast;
inline constexpr IntrptType OPC_INTRPT_INVALID = IntrptType::Invalid;
inline constexpr InvokeMode OPC_PROINV_DIRECT = InvokeMode::Direct;
inline constexpr InvokeMode OPC_PROINV_INDIRECT = InvokeMode::Indirect;
inline constexpr InvokeMode OPC_PROINV_ERROR = InvokeMode::Error;
inline constexpr TopoAssoc OPC_TOPO_ASSOC_IN = TopoAssoc::In;
inline constexpr TopoAssoc OPC_TOPO_ASSOC_OUT = TopoAssoc::Out;
inline constexpr TopoAssoc OPC_TOPO_ASSOC_THROUGH = TopoAssoc::Through;
inline constexpr ObjType OPC_OBJTYPE_GENERIC = ObjType::Generic;
inline constexpr ObjType OPC_OBJTYPE_PROC = ObjType::Processor;
inline constexpr ObjType OPC_OBJTYPE_QUEUE = ObjType::Queue;
inline constexpr ObjType OPC_OBJTYPE_STRM = ObjType::Stream;
inline constexpr ObjType OPC_OBJTYPE_STATWIRE = ObjType::Statwire;
inline constexpr ObjType OPC_OBJTYPE_SUBQ = ObjType::Subqueue;
// Node spellings: the model library writes NDFIX (197 call sites), the kernel's own name list
// has NODE_FIX; both mean a fixed node here.
inline constexpr ObjType OPC_OBJTYPE_NDFIX = ObjType::Node;
inline constexpr ObjType OPC_OBJTYPE_NODE_FIX = ObjType::Node;
inline constexpr ObjType OPC_OBJTYPE_NDMOB = ObjType::NodeMobile;
inline constexpr ObjType OPC_OBJTYPE_NODE_MOB = ObjType::NodeMobile;
inline constexpr ObjType OPC_OBJTYPE_NDSAT = ObjType::NodeSat;
inline constexpr ObjType OPC_OBJTYPE_NODE_SAT = ObjType::NodeSat;
inline constexpr ObjType OPC_OBJTYPE_SUBNET_FIX = ObjType::SubnetFix;
inline constexpr ObjType OPC_OBJTYPE_SUBNET_MOB = ObjType::SubnetMobile;
inline constexpr ObjType OPC_OBJTYPE_SUBNET_SAT = ObjType::SubnetSat;
inline constexpr ObjType OPC_OBJTYPE_LKSIMP = ObjType::LinkSimplex;
inline constexpr ObjType OPC_OBJTYPE_LKDUP = ObjType::LinkDuplex;
inline constexpr ObjType OPC_OBJTYPE_LKBUS = ObjType::LinkBus;
inline constexpr ObjType OPC_OBJTYPE_LKTAP = ObjType::LinkTap;
inline constexpr ObjType OPC_OBJTYPE_PTTX = ObjType::PtTx;
inline constexpr ObjType OPC_OBJTYPE_PTRX = ObjType::PtRx;
inline constexpr ObjType OPC_OBJTYPE_PTTXCH = ObjType::PtTxCh;
inline constexpr ObjType OPC_OBJTYPE_PTRXCH = ObjType::PtRxCh;
inline constexpr ObjType OPC_OBJTYPE_RATX = ObjType::RaTx;
inline constexpr ObjType OPC_OBJTYPE_RARX = ObjType::RaRx;
inline constexpr ObjType OPC_OBJTYPE_RATXCH = ObjType::RaTxCh;
inline constexpr ObjType OPC_OBJTYPE_RARXCH = ObjType::RaRxCh;
inline constexpr ObjType OPC_OBJTYPE_BUTX = ObjType::BusTx;
inline constexpr ObjType OPC_OBJTYPE_BURX = ObjType::BusRx;
inline constexpr ObjType OPC_OBJTYPE_BUTXCH = ObjType::BusTxCh;
inline constexpr ObjType OPC_OBJTYPE_BURXCH = ObjType::BusRxCh;
inline constexpr ObjType OPC_OBJTYPE_ANT = ObjType::Antenna;
inline constexpr ObjType OPC_OBJTYPE_COMP = ObjType::Compound;
inline constexpr ObjType OPC_OBJTYPE_PATH = ObjType::Path;
inline constexpr ObjType OPC_OBJTYPE_DEMAND_FLOW = ObjType::DemandFlow;
inline constexpr ObjType OPC_OBJTYPE_DEMAND_CONN = ObjType::DemandConn;
inline constexpr ObjType OPC_OBJTYPE_WDOMAIN = ObjType::WDomain;
// our addition: the top-level object. UNVERIFIED as OPNET vocabulary -- neither the kernel's
// name list nor the model library has OPC_OBJTYPE_NETWORK.
inline constexpr ObjType OPC_OBJTYPE_NETWORK = ObjType::Network;
inline constexpr ObjType OPC_OBJTYPE_INVALID = ObjType::Invalid;
inline constexpr SimErrorKind OPC_SIM_ERROR_ABORT = SimErrorKind::Abort;
inline constexpr SimErrorKind OPC_SIM_ERROR_WARNING = SimErrorKind::Warning;
inline constexpr SimErrorKind OPC_SIM_ERROR_RECOVER = SimErrorKind::Recover;
inline constexpr SimErrorKind OPC_SIM_ERROR_DIAGNOSTIC = SimErrorKind::Diagnostic;
inline constexpr Compcode OPC_COMPCODE_SUCCESS = Compcode::Success;
inline constexpr Compcode OPC_COMPCODE_FAILURE = Compcode::Failure;
inline constexpr ObjId OPC_OBJID_INVALID = kInvalidObjId;
// Doubles: OPNET's sentinels are the exact values +-1e100 (see types.hpp). OPC_DBL_INFINITY is
// the spelling the standard library uses (235 call sites); OPC_INFINITY occurs once, in a
// comment, and is kept only as an alias.
inline constexpr double OPC_DBL_INFINITY = kInfiniteDouble;
inline constexpr double OPC_DBL_NEG_INFINITY = -kInfiniteDouble;
inline constexpr double OPC_DBL_INVALID = kDisabledDouble;
inline constexpr double OPC_DBL_UNDEF = kDisabledDouble;  // UNVERIFIED: value not confirmed
inline constexpr double OPC_INFINITY = OPC_DBL_INFINITY;  // deprecated spelling
inline constexpr int OPC_LISTPOS_HEAD = -1;
inline constexpr int OPC_LISTPOS_TAIL = -2;
inline constexpr std::nullptr_t OPC_NIL = nullptr;

// ---- context (our additions) -----------------------------------------------------------------
bool op_kp_in_context();                     // true inside a process invocation on this thread
ProcessorModule* op_kp_module();             // current module or nullptr
Network* op_kp_network();                    // current network or nullptr
KpResult<ProcessorModule*> op_kp_module_of(ObjId module);  // any module of the current network

// ---- op_intrpt_* -----------------------------------------------------------------------------
KpResult<IntrptType> op_intrpt_type();
KpResult<int> op_intrpt_code();
KpResult<int> op_intrpt_strm();    // WrongInterrupt unless Stream/Access
KpResult<int> op_intrpt_stat();    // WrongInterrupt unless Stat
KpResult<double> op_intrpt_stat_value();  // our addition: value carried by a Stat interrupt
KpResult<ObjId> op_intrpt_source();
KpResult<const packet::Ici*> op_intrpt_ici();  // nullptr when none
// The current interrupt's ICI, writable, for the synchronous request/status idiom: a receiver of
// op_intrpt_force_remote (or of a forced send / op_pk_deliver_forced / op_strm_access) writes
// its answer into the very ICI the caller installed, and the caller reads it back when the call
// returns. KpError::NotFound for a scheduled interrupt, whose ICI is only a snapshot, and for an
// interrupt that carries no ICI. Reads of the answer must also go through this pointer: the
// snapshot op_intrpt_ici() returns keeps the values the ICI had when the call started.
KpResult<packet::Ici*> op_intrpt_ici_mut();
KpResult<void*> op_intrpt_state_ptr_get();
KpResult<Evhandle> op_intrpt_schedule_self(SimTime at, int code);
KpResult<Evhandle> op_intrpt_schedule_self(double at_seconds, int code);
KpResult<Evhandle> op_intrpt_schedule_remote(SimTime at, int code, ObjId module);
KpResult<Evhandle> op_intrpt_schedule_remote(double at_seconds, int code, ObjId module);
KpResult<Evhandle> op_intrpt_schedule_process(ProHandle h, SimTime at, int code);
KpResult<Evhandle> op_intrpt_schedule_process(ProHandle h, double at_seconds, int code);
KpResult<Evhandle> op_intrpt_schedule_call(SimTime at, int code, std::function<void(void*)> fn, void* arg);
KpResult<Evhandle> op_intrpt_schedule_call(double at_seconds, int code, std::function<void(void*)> fn, void* arg);
KpStatus op_intrpt_force_remote(int code, ObjId module);
KpStatus op_intrpt_disable(IntrptType type, int index, bool discard_pending = false);
KpStatus op_intrpt_enable(IntrptType type, int index);
KpStatus op_intrpt_enable_all();
// Cancels the pending self interrupts of the current process (every one of the module when the
// handle is invalid); returns how many were cancelled.
KpResult<std::size_t> op_intrpt_clear_self();
KpStatus op_intrpt_port_register();      // Unimplemented
KpStatus op_intrpt_port_deregister();    // Unimplemented
KpStatus op_intrpt_type_register();      // Unimplemented

// ---- op_ev_* ---------------------------------------------------------------------------------
bool op_ev_valid(const Evhandle& h);
KpResult<bool> op_ev_pending(const Evhandle& h);
KpStatus op_ev_cancel(const Evhandle& h);
KpStatus op_ev_cancel_if_pending(const Evhandle& h);
KpStatus op_ev_cancel_if_valid(const Evhandle& h);
SimTime op_ev_time(const Evhandle& h);
int op_ev_code(const Evhandle& h);
IntrptType op_ev_type(const Evhandle& h);
std::uint64_t op_ev_id(const Evhandle& h);
bool op_ev_equal(const Evhandle& a, const Evhandle& b);
KpResult<Evhandle> op_ev_current();
// The state pointer and ICI installed here are attached to every interrupt scheduled afterwards
// by this module (until replaced / cleared with nullptr).
KpStatus op_ev_state_install(void* state, void* print_proc = nullptr);
KpResult<void*> op_ev_state(const Evhandle& h);      // Unimplemented (state travels with the event)
KpResult<ObjId> op_ev_src_id(const Evhandle& h);     // Unimplemented
KpResult<const packet::Ici*> op_ev_ici(const Evhandle& h);  // Unimplemented
KpResult<std::string> op_ev_id_str_get(const Evhandle& h);
std::uint64_t op_ev_count();  // events executed by the kernel so far

// ---- op_pk_* ---------------------------------------------------------------------------------
KpResult<packet::Packet> op_pk_create(std::uint64_t size_bits);
KpResult<packet::Packet> op_pk_create_fmt(std::string_view format);
KpStatus op_pk_destroy(packet::Packet& pk);
KpResult<packet::Packet> op_pk_copy(const packet::Packet& pk);
KpResult<packet::PacketId> op_pk_id(const packet::Packet& pk);
KpResult<packet::PacketId> op_pk_tree_id(const packet::Packet& pk);  // parent id when cloned, else own id
KpResult<std::string> op_pk_id_str_get(const packet::Packet& pk);
KpResult<SimTime> op_pk_creation_time_get(const packet::Packet& pk);
KpResult<ObjId> op_pk_creation_mod_get(const packet::Packet& pk);
KpResult<std::uint64_t> op_pk_total_size_get(const packet::Packet& pk);
KpStatus op_pk_total_size_set(packet::Packet& pk, std::uint64_t bits);
KpResult<std::uint64_t> op_pk_bulk_size_get(const packet::Packet& pk);
KpStatus op_pk_bulk_size_set(packet::Packet& pk, std::uint64_t bits);
KpResult<std::string> op_pk_format(const packet::Packet& pk);  // "" for unformatted
KpStatus op_pk_format_print_proc_set();  // Unimplemented
KpStatus op_pk_print(const packet::Packet& pk);  // writes a one-line summary to the network log
// named fields
KpStatus op_pk_nfd_set(packet::Packet& pk, std::string_view field, packet::Value v);
KpStatus op_pk_nfd_set_int32(packet::Packet& pk, std::string_view field, std::int32_t v);
KpStatus op_pk_nfd_set_int64(packet::Packet& pk, std::string_view field, std::int64_t v);
KpStatus op_pk_nfd_set_dbl(packet::Packet& pk, std::string_view field, double v);
KpStatus op_pk_nfd_set_objid(packet::Packet& pk, std::string_view field, ObjId v);
KpStatus op_pk_nfd_set_pkt(packet::Packet& pk, std::string_view field, packet::Packet inner);
KpStatus op_pk_nfd_set_ptr(packet::Packet& pk, std::string_view field, void* p);  // stored as uint
KpResult<packet::Value> op_pk_nfd_get(const packet::Packet& pk, std::string_view field);
KpResult<std::int32_t> op_pk_nfd_get_int32(const packet::Packet& pk, std::string_view field);
KpResult<std::int64_t> op_pk_nfd_get_int64(const packet::Packet& pk, std::string_view field);
KpResult<double> op_pk_nfd_get_dbl(const packet::Packet& pk, std::string_view field);
KpResult<ObjId> op_pk_nfd_get_objid(const packet::Packet& pk, std::string_view field);
KpResult<packet::Packet> op_pk_nfd_get_pkt(packet::Packet& pk, std::string_view field);  // removes it
KpResult<void*> op_pk_nfd_get_ptr(const packet::Packet& pk, std::string_view field);
KpResult<packet::Packet> op_pk_nfd_access_pkt(const packet::Packet& pk, std::string_view field);  // copy, stays
KpResult<packet::Value> op_pk_nfd_access(const packet::Packet& pk, std::string_view field);
KpResult<bool> op_pk_nfd_is_set(const packet::Packet& pk, std::string_view field);
KpResult<bool> op_pk_nfd_exists(const packet::Packet& pk, std::string_view field);
KpStatus op_pk_nfd_strip(packet::Packet& pk, std::string_view field);  // resets to the default value
KpResult<std::uint64_t> op_pk_nfd_size(const packet::Packet& pk, std::string_view field);
KpStatus op_pk_nfd_size_set();  // Unimplemented (field widths are fixed by the format)
KpResult<std::size_t> op_pk_nfd_name_to_index(const packet::Packet& pk, std::string_view field);
KpResult<packet::FieldKind> op_pk_nfd_type(const packet::Packet& pk, std::string_view field);
KpResult<void*> op_pk_nfd_access_read_only_ptr(const packet::Packet& pk, std::string_view field);
// Field index of `field` in the registered format `format` (no packet needed).
KpResult<std::size_t> op_pk_name_to_index(std::string_view format, std::string_view field);
// indexed fields. OPNET's untyped op_pk_fd_set/get carry a field-type argument; ours take a
// packet::Value, which is the same information in C++ form (status "adapted"). The typed
// op_pk_fd_*_<type> family below is the one the standard models use.
KpStatus op_pk_fd_set(packet::Packet& pk, std::size_t index, packet::Value v);
KpResult<packet::Value> op_pk_fd_get(const packet::Packet& pk, std::size_t index);
KpResult<std::size_t> op_pk_fd_max_index(const packet::Packet& pk);
KpResult<std::uint64_t> op_pk_fd_size(const packet::Packet& pk, std::size_t index);
KpStatus op_pk_fd_strip(packet::Packet& pk, std::size_t index);
KpResult<bool> op_pk_fd_is_set(const packet::Packet& pk, std::size_t index);
KpStatus op_pk_fd_set_int32(packet::Packet& pk, std::size_t index, std::int32_t v);
KpStatus op_pk_fd_set_int64(packet::Packet& pk, std::size_t index, std::int64_t v);
KpStatus op_pk_fd_set_dbl(packet::Packet& pk, std::size_t index, double v);
KpStatus op_pk_fd_set_objid(packet::Packet& pk, std::size_t index, ObjId v);
KpStatus op_pk_fd_set_pkid(packet::Packet& pk, std::size_t index, packet::PacketId v);
KpStatus op_pk_fd_set_ptr(packet::Packet& pk, std::size_t index, void* p);   // stored as a uint
KpStatus op_pk_fd_set_info(packet::Packet& pk, std::size_t index, void* p);  // same, OPNET's name
KpStatus op_pk_fd_set_pkt(packet::Packet& pk, std::size_t index, packet::Packet inner);
KpResult<std::int32_t> op_pk_fd_get_int32(const packet::Packet& pk, std::size_t index);
KpResult<std::int64_t> op_pk_fd_get_int64(const packet::Packet& pk, std::size_t index);
KpResult<double> op_pk_fd_get_dbl(const packet::Packet& pk, std::size_t index);
KpResult<ObjId> op_pk_fd_get_objid(const packet::Packet& pk, std::size_t index);
KpResult<packet::PacketId> op_pk_fd_get_pkid(const packet::Packet& pk, std::size_t index);
KpResult<void*> op_pk_fd_get_ptr(const packet::Packet& pk, std::size_t index);
KpResult<packet::Packet> op_pk_fd_get_pkt(packet::Packet& pk, std::size_t index);  // removes it
KpResult<void*> op_pk_fd_access_ptr(const packet::Packet& pk, std::size_t index);
KpResult<void*> op_pk_fd_access_read_only_ptr(const packet::Packet& pk, std::size_t index);
KpStatus op_pk_bcast_unique();  // Unimplemented (bus/radio broadcast marking)
// encapsulation (our names; OPNET encapsulates through a packet-type field)
KpStatus op_pk_encap(packet::Packet& outer, packet::Packet inner);
KpResult<packet::Packet> op_pk_decap(packet::Packet& outer);
KpResult<packet::Packet> op_pk_encap_pk_get(packet::Packet& outer);  // OPNET's spelling of op_pk_decap
KpResult<const packet::Packet*> op_pk_encap_pk_access(const packet::Packet& outer);  // nullptr if none
KpStatus op_pk_encap_flag_set();     // Unimplemented
KpResult<bool> op_pk_encap_flag_is_set();  // Unimplemented
// ICI, priority, stamp
KpStatus op_pk_ici_set(packet::Packet& pk, packet::Ici ici);
KpResult<const packet::Ici*> op_pk_ici_get(const packet::Packet& pk);  // nullptr if none
KpStatus op_pk_priority_set(packet::Packet& pk, double priority);
KpResult<double> op_pk_priority_get(const packet::Packet& pk);
KpStatus op_pk_stamp(packet::Packet& pk);
KpResult<SimTime> op_pk_stamp_time_get(const packet::Packet& pk);
KpResult<ObjId> op_pk_stamp_mod_get(const packet::Packet& pk);
// streams
KpStatus op_pk_send(packet::Packet pk, int outstrm);
KpStatus op_pk_send_delayed(packet::Packet pk, int outstrm, SimTime delay);
KpStatus op_pk_send_delayed(packet::Packet pk, int outstrm, double delay_seconds);
KpStatus op_pk_send_forced(packet::Packet pk, int outstrm);
KpStatus op_pk_send_quiet(packet::Packet pk, int outstrm);
KpStatus op_pk_deliver(packet::Packet pk, ObjId module, int instrm);
KpStatus op_pk_deliver_delayed(packet::Packet pk, ObjId module, int instrm, SimTime delay);
KpStatus op_pk_deliver_forced(packet::Packet pk, ObjId module, int instrm);
KpStatus op_pk_deliver_quiet(packet::Packet pk, ObjId module, int instrm);
KpResult<packet::Packet> op_pk_get(int instrm);
// Time the packet was last taken into a subqueue, and how long ago that was.
KpResult<SimTime> op_q_insert_time(const packet::Packet& pk);
KpResult<SimTime> op_q_wait_time(const packet::Packet& pk);

// ---- op_strm_* -------------------------------------------------------------------------------
KpResult<bool> op_strm_empty(int instrm);
KpStatus op_strm_flush(int instrm);
KpStatus op_strm_access(int instrm);  // access interrupt at the stream's source, nested
KpResult<int> op_strm_max_index_in();   // highest connected input stream index (-1 if none)
KpResult<int> op_strm_max_index_out();

// ---- op_ici_* --------------------------------------------------------------------------------
KpResult<packet::Ici> op_ici_create(std::string_view format);
KpStatus op_ici_destroy(packet::Ici& ici);
KpStatus op_ici_install(std::optional<packet::Ici> ici);  // nullopt uninstalls
KpStatus op_ici_attr_set(packet::Ici& ici, std::string_view attr, packet::Value v);
KpStatus op_ici_attr_set_int32(packet::Ici& ici, std::string_view attr, std::int32_t v);
KpStatus op_ici_attr_set_int64(packet::Ici& ici, std::string_view attr, std::int64_t v);
KpStatus op_ici_attr_set_dbl(packet::Ici& ici, std::string_view attr, double v);
KpStatus op_ici_attr_set_ptr(packet::Ici& ici, std::string_view attr, void* p);
KpStatus op_ici_attr_set_str(packet::Ici& ici, std::string_view attr, std::string v);
KpResult<packet::Value> op_ici_attr_get(const packet::Ici& ici, std::string_view attr);
KpResult<std::int32_t> op_ici_attr_get_int32(const packet::Ici& ici, std::string_view attr);
KpResult<std::int64_t> op_ici_attr_get_int64(const packet::Ici& ici, std::string_view attr);
KpResult<double> op_ici_attr_get_dbl(const packet::Ici& ici, std::string_view attr);
KpResult<void*> op_ici_attr_get_ptr(const packet::Ici& ici, std::string_view attr);
KpResult<std::string> op_ici_attr_get_str(const packet::Ici& ici, std::string_view attr);
KpResult<bool> op_ici_attr_exists(const packet::Ici& ici, std::string_view attr);
KpResult<std::string> op_ici_format(const packet::Ici& ici);
KpStatus op_ici_print(const packet::Ici& ici);
KpResult<std::uint64_t> op_ici_id(const packet::Ici& ici);  // Unimplemented
KpStatus op_ici_format_print_proc_set();  // Unimplemented

// ---- op_stat_* -------------------------------------------------------------------------------
KpResult<Stathandle> op_stat_reg(std::string_view name, int index, StatScope scope);
KpStatus op_stat_write(const Stathandle& h, double v);
KpStatus op_stat_write_t(const Stathandle& h, double v, SimTime t);
KpStatus op_stat_write_t(const Stathandle& h, double v, double t_seconds);
KpStatus op_stat_scalar_write(std::string_view name, double v);
KpStatus op_stat_annotate(const Stathandle& h, std::string_view text);
bool op_stat_valid(const Stathandle& h);
KpResult<double> op_stat_local_read(int instat_index);  // OPC_DBL_INVALID before the first delivery
KpResult<double> op_stat_read(const Stathandle& h);    // last value written to our own statistic
// Registers a statistic against a topology object (an LSP path object, a link) rather than
// against the calling module: the results carry it under that object's hierarchical name. The
// MPLS/RSVP LSP and flow statistics are all of this kind.
KpResult<Stathandle> op_stat_obj_reg(ObjId obj, std::string_view name, int index, StatScope scope);
KpStatus op_stat_dim_size_get();   // Unimplemented
KpStatus op_stat_obj_dim_size_get();  // Unimplemented
// Gives a registered statistic a display name. The registration name stays the series key, so a
// statistic that has already been written is never orphaned; BGP registers two names with four
// indices each and renames the per-message-type indices (sim/docs/spec-bgp.md 16.1).
KpStatus op_stat_rename(const Stathandle& h, std::string_view display_name);

// ---- op_sim_* --------------------------------------------------------------------------------
KpResult<SimTime> op_sim_time();
KpResult<double> op_sim_time_sec();  // our addition
KpStatus op_sim_end(std::string_view line1, std::string_view line2 = "", std::string_view line3 = "",
                    std::string_view line4 = "");
KpStatus op_sim_message(std::string_view line1, std::string_view line2 = "");
KpStatus op_sim_error(SimErrorKind kind, std::string_view line1, std::string_view line2 = "");
bool op_sim_debug();
KpStatus op_sim_at_end();         // Unimplemented
KpStatus op_sim_info_get();       // Unimplemented
KpStatus op_sim_base_time_get();  // Unimplemented
KpStatus op_sim_anim();           // Unimplemented

// ---- op_prg_* --------------------------------------------------------------------------------
// Generic list of non-owning element pointers (the library's List idiom).
struct List {
    std::vector<void*> items;
};
std::unique_ptr<List> op_prg_list_create();
void op_prg_list_init(List& l);
int op_prg_list_size(const List& l);
KpStatus op_prg_list_insert(List& l, void* elem, int pos);  // OPC_LISTPOS_HEAD/TAIL or index
KpResult<void*> op_prg_list_access(const List& l, int pos);
KpResult<void*> op_prg_list_remove(List& l, int pos);
void op_prg_list_free(List& l);  // removes every element (elements are not freed)
KpStatus op_prg_list_insert_sorted(List& l, void* elem, const std::function<int(const void*, const void*)>& cmp);
KpStatus op_prg_list_sort(List& l, const std::function<int(const void*, const void*)>& cmp);  // stable
KpResult<int> op_prg_list_elem_find(const List& l, const void* elem);  // index, NotFound
KpStatus op_prg_list_elems_copy(const List& from, List& to);
KpStatus op_prg_list_map();  // Unimplemented
void* op_prg_mem_alloc(std::size_t bytes);  // zero-initialised
void* op_prg_mem_realloc(void* p, std::size_t bytes);
void op_prg_mem_free(void* p);
void op_prg_mem_copy(void* dst, const void* src, std::size_t bytes);
void* op_prg_mem_copy_create(const void* src, std::size_t bytes);
std::vector<std::string> op_prg_str_decomp(std::string_view s, std::string_view delims = " \t\r\n");
KpResult<rng::Rng> op_prg_random_gen_create(std::uint64_t seed);  // independent of the process stream
std::int64_t op_prg_random_integer_gen(rng::Rng& r, std::int64_t limit);  // [0, limit)
KpResult<ProcessorModule::LogHandle> op_prg_log_handle_create(int severity, std::string_view category,
                                                              std::string_view subcategory, int max_entries = 0);
KpStatus op_prg_log_entry_write(const ProcessorModule::LogHandle& h, std::string_view text);
KpStatus op_prg_log_entry_write_t();        // Unimplemented
KpStatus op_prg_log_entry_write_options();  // Unimplemented
KpStatus op_prg_log_handle_severity_set();  // Unimplemented
KpStatus op_prg_odb_print_major(std::string_view line1, std::string_view line2 = "", std::string_view line3 = "");
KpStatus op_prg_odb_print_minor(std::string_view line1, std::string_view line2 = "", std::string_view line3 = "");
bool op_prg_odb_ltrace_active(std::string_view label);
bool op_prg_odb_trace_active();
bool op_prg_odb_pktrace_active(const packet::Packet& pk);
void op_prg_odb_bkpt(std::string_view label);
KpStatus op_prg_odb_command_register();  // Unimplemented
KpStatus op_prg_pmo_define();            // Unimplemented
KpStatus op_prg_pmo_alloc();             // Unimplemented
KpStatus op_prg_cmo_define();            // Unimplemented
KpStatus op_prg_cmo_alloc();             // Unimplemented
KpStatus op_prg_cmo_dealloc();           // Unimplemented
KpStatus op_prg_gdf_read();              // Unimplemented
KpStatus op_prg_insert_sorted();         // Unimplemented
KpStatus op_prg_mt_global_lock();        // Unimplemented
KpStatus op_prg_mt_global_unlock();      // Unimplemented
KpStatus op_prg_mt_mutex_create();       // Unimplemented (a module is only touched by its own partition)
KpStatus op_prg_mt_mutex_lock();         // Unimplemented
KpStatus op_prg_mt_mutex_unlock();       // Unimplemented

// ---- op_ima_* --------------------------------------------------------------------------------
KpResult<AttrValue> op_ima_obj_attr_get(ObjId obj, std::string_view name);
KpStatus op_ima_obj_attr_get(ObjId obj, std::string_view name, int& out);
KpStatus op_ima_obj_attr_get(ObjId obj, std::string_view name, std::int64_t& out);
KpStatus op_ima_obj_attr_get(ObjId obj, std::string_view name, double& out);
KpStatus op_ima_obj_attr_get(ObjId obj, std::string_view name, std::string& out);
KpStatus op_ima_obj_attr_get(ObjId obj, std::string_view name, ObjId& out);
KpStatus op_ima_obj_attr_get(ObjId obj, std::string_view name, bool& out);
KpResult<double> op_ima_obj_attr_get_dbl(ObjId obj, std::string_view name);
KpResult<std::int32_t> op_ima_obj_attr_get_int32(ObjId obj, std::string_view name);
KpResult<std::string> op_ima_obj_attr_get_str(ObjId obj, std::string_view name);
KpResult<ObjId> op_ima_obj_attr_get_objid(ObjId obj, std::string_view name);
KpResult<bool> op_ima_obj_attr_get_toggle(ObjId obj, std::string_view name);
KpStatus op_ima_obj_attr_set(ObjId obj, std::string_view name, AttrValue v);
KpStatus op_ima_obj_attr_set_dbl(ObjId obj, std::string_view name, double v);
KpStatus op_ima_obj_attr_set_str(ObjId obj, std::string_view name, std::string v);
KpResult<bool> op_ima_obj_attr_exists(ObjId obj, std::string_view name);
KpResult<AttrValue> op_ima_sim_attr_get(std::string_view name);
KpStatus op_ima_sim_attr_get(std::string_view name, int& out);
KpStatus op_ima_sim_attr_get(std::string_view name, double& out);
KpStatus op_ima_sim_attr_get(std::string_view name, std::string& out);
KpResult<std::int32_t> op_ima_sim_attr_get_int32(std::string_view name);
KpResult<std::string> op_ima_sim_attr_get_str(std::string_view name);
KpResult<bool> op_ima_sim_attr_exists(std::string_view name);
KpResult<double> op_ima_sim_attr_get_dbl(std::string_view name);
KpResult<std::string> op_ima_obj_hname_get(ObjId obj);
KpStatus op_ima_obj_attr_get_color();               // Unimplemented (objects carry no colour)
KpStatus op_ima_obj_pos_get();                      // Unimplemented
KpStatus op_ima_obj_pos_notification_register();    // Unimplemented
KpStatus op_ima_obj_command();                      // Unimplemented
KpStatus op_ima_obj_event_notify();                 // Unimplemented
KpStatus op_ima_obj_state_get();                    // Unimplemented
KpStatus op_ima_obj_state_set();                    // Unimplemented
KpStatus op_ima_obj_svar_get();                     // Unimplemented
KpStatus op_ima_obj_selfdesc_characteristic_get();  // Unimplemented

// ---- op_id_* / op_topo_* ---------------------------------------------------------------------
KpResult<ObjId> op_id_self();
KpResult<ObjId> op_id_parent(ObjId obj);
KpResult<ObjType> op_id_to_type(ObjId obj);
KpResult<ObjId> op_id_from_name(ObjId parent, ObjType type, std::string_view name);
KpResult<bool> op_id_check(ObjId obj);  // true if the id names an object
KpResult<ObjId> op_topo_parent(ObjId obj);
KpResult<ObjId> op_topo_child(ObjId parent, ObjType type, int index);
KpResult<int> op_topo_child_count(ObjId parent, ObjType type);
// Streams/statwires attached to `module`: In = arriving, Out = leaving, Through = both.
KpResult<ObjId> op_topo_assoc(ObjId module, TopoAssoc assoc, ObjType type, int index);
KpResult<int> op_topo_assoc_count(ObjId module, TopoAssoc assoc, ObjType type);
// Far end of a stream/statwire seen from `module`.
KpResult<ObjId> op_topo_connect(ObjId stream_or_wire, ObjId module);
KpResult<int> op_topo_connect_count(ObjId stream_or_wire);  // always 1 for streams/wires
KpResult<ObjId> op_topo_object(ObjType type, int index);
KpResult<int> op_topo_object_count(ObjType type);

// ---- op_pro_* --------------------------------------------------------------------------------
KpResult<ProHandle> op_pro_create(std::string_view model, void* parmem);
KpStatus op_pro_invoke(ProHandle h, void* argmem);
KpStatus op_pro_destroy(ProHandle h);
KpStatus op_pro_destroy_options(ProHandle h, int options);  // options ignored
KpResult<ProHandle> op_pro_self();
KpResult<ProId> op_pro_id(ProHandle h);
KpResult<ProHandle> op_pro_parent(ProHandle h);
KpResult<ProHandle> op_pro_root(ProHandle h);  // root process of h's module
bool op_pro_valid(ProHandle h);
bool op_pro_equal(ProHandle a, ProHandle b);
KpResult<ProHandle> op_pro_invoker(ProHandle h, InvokeMode* mode);
KpResult<void*> op_pro_argmem_access();
KpResult<void*> op_pro_parmem_access();
KpStatus op_pro_modmem_install(void* mem);
KpResult<void*> op_pro_modmem_access();
KpResult<ObjId> op_pro_mod_objid(ProHandle h);
KpStatus op_pro_tag_set(ProHandle h, std::string_view tag);
KpStatus op_pro_svar_get();  // Unimplemented
// Process registry. OPNET has no op_pro_registry_* KP: the registry is the model-support
// library `oms_pr_*` (see the oms namespace below). These four are our own shorthand, kept
// because they read like the rest of the KP layer; they are marked as our addition in the
// coverage table. op_pro_registry_discover searches the whole network.
KpStatus op_pro_registry_register(std::string_view name);  // registers the current process
KpStatus op_pro_registry_attr_set(ProHandle h, std::string_view attr, AttrValue v);
KpResult<AttrValue> op_pro_registry_attr_get(ProHandle h, std::string_view attr);
KpResult<std::vector<ProHandle>> op_pro_registry_discover(
    std::string_view name, const std::vector<std::pair<std::string, AttrValue>>& match);

// ---- op_dist_* -------------------------------------------------------------------------------
// OPNET distribution names with OPNET argument order: constant(v), uniform(min,max),
// uniform_int(min,max), exponential(mean), normal(mean,variance),
// lognormal(mean,variance) -- both OF THE OUTCOME, converted here to the underlying
// normal's parameters the way oms_dist_support.ex.c:1087-1103 does (finding N1) --
// gamma(scale,shape), erlang(scale,shape), weibull(shape,scale), pareto(location,shape),
// triangular(min,max), poisson(mean), binomial(n,p), bernoulli(p), geometric(p),
// fast_normal(mean,variance). Others -> InvalidArgument.
KpResult<rng::Distribution> op_dist_load(std::string_view name, double a = 0, double b = 0);
KpResult<rng::Distribution> op_dist_load_from_string(std::string_view spec);  // "exponential (1.0)"
KpResult<double> op_dist_outcome(const rng::Distribution& d);  // drawn from the process stream
KpResult<double> op_dist_uniform(double limit);      // [0, limit)
KpResult<double> op_dist_exponential(double mean);
void op_dist_unload(rng::Distribution& d);           // no-op
KpStatus op_dist_qwait_est();                        // Unimplemented
KpStatus op_dist_qwait_estimate();                   // Unimplemented
KpStatus op_dist_qwait_gg1_handle_create();          // Unimplemented

// ---- op_subq_* / op_q_* ----------------------------------------------------------------------
KpResult<QIns> op_subq_pk_insert(int subq, packet::Packet pk, std::int32_t pos);
KpResult<packet::Packet> op_subq_pk_remove(int subq, std::int32_t pos);
KpResult<const packet::Packet*> op_subq_pk_access(int subq, std::int32_t pos);
KpResult<bool> op_subq_empty(int subq);
KpStatus op_subq_flush(int subq);
KpResult<double> op_subq_stat(int subq, QStat s);
KpStatus op_subq_priority_set();  // Unimplemented
KpStatus op_subq_sort();          // Unimplemented
KpResult<bool> op_q_empty();
KpStatus op_q_flush();
KpResult<double> op_q_stat(QStat s);  // over all subqueues (sum; max for *_MAX; mean for Delay/Util)

}  // namespace netlab::process::kp

// Model-support library: the process registry the standard models actually use
// (oms_pr_process_discover alone has 442 call sites). Discovery is scoped to one node, which is
// what makes a per-node protocol stack bind to its own processes.
namespace netlab::process::oms {

inline constexpr PrAttrType OMSC_PR_OBJID = PrAttrType::Objid;
inline constexpr PrAttrType OMSC_PR_STRING = PrAttrType::String;
inline constexpr PrAttrType OMSC_PR_NUMBER = PrAttrType::Number;
inline constexpr PrAttrType OMSC_PR_STRINGLIST = PrAttrType::StringList;  // not representable yet
inline constexpr PrAttrType OMSC_PR_PROHANDLE = PrAttrType::Prohandle;
inline constexpr PrAttrType OMSC_PR_POINTER = PrAttrType::Pointer;
inline constexpr PrAttrType OMSC_PR_ADDRESS = PrAttrType::Pointer;  // backward-compatible spelling
inline constexpr PrAttrType OMSC_PR_INT32 = PrAttrType::Int32;
inline constexpr PrAttrType OMSC_PR_INT64 = PrAttrType::Int64;
inline constexpr PrAttrType OMSC_PR_INVALID = PrAttrType::Invalid;

// Publishes `h` under `name` as a process of (node, module). The handle is the registry key.
KpResult<ProHandle> oms_pr_process_register(ObjId node, ObjId module, ProHandle h, std::string_view name);
// Handles registered under `name` on `neighbour` (kInvalidObjId = every node), with every
// (attribute, value) pair; ordered by handle.
KpResult<std::vector<ProHandle>> oms_pr_process_discover(
    ObjId neighbour, std::string_view name, const std::vector<std::pair<std::string, AttrValue>>& match = {});
KpStatus oms_pr_attr_set(ProHandle h, std::string_view attr, AttrValue v);
KpResult<AttrValue> oms_pr_attr_get(ProHandle h, std::string_view attr, PrAttrType type = PrAttrType::Invalid);
KpStatus oms_pr_print_registry(ObjId node);  // writes one log line per registered process

}  // namespace netlab::process::oms

namespace netlab::process::kp {

// ---- declared-only families --------------------------------------------------------------------
KpStatus op_sar_buf_create();
KpStatus op_sar_buf_destroy();
KpStatus op_sar_buf_options_set();
KpStatus op_sar_buf_size();
KpStatus op_sar_pk_is_segment();
KpStatus op_sar_segbuf_pk_insert();
KpStatus op_sar_srcbuf_seg_remove();
KpStatus op_sar_srcbuf_seg_access();
KpStatus op_sar_srcbuf_bits_flush();
KpStatus op_sar_rsmbuf_seg_insert();
KpStatus op_sar_rsmbuf_pk_remove();
KpStatus op_sar_rsmbuf_pk_count();
KpStatus op_sar_rsmbuf_pk_flush();
KpStatus op_anim_macro_create();
KpStatus op_anim_macro_close();
KpStatus op_apptrack_create();
KpStatus op_apptrack_destroy();
KpStatus op_radio_txch_rxgroup_get();
KpStatus op_radio_txch_rxgroup_set();
KpStatus op_rte_topo_print();
KpStatus op_tbl_modulation_get();
KpStatus op_tbl_pat_gain();
KpStatus op_td_get_dbl();
KpStatus op_td_get_int();

}  // namespace netlab::process::kp
