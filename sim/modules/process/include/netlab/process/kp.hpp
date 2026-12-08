#pragma once
// Kernel Procedure (KP) compatibility layer: free functions with the OPNET-style names and
// semantics (names/semantics are public API knowledge; implemented from scratch). They act on
// the current invocation (thread-local), so they are valid only inside a process executive,
// a transition condition or a procedure-interrupt callback. Outside, they fail with
// Errc::no_context (or return an "invalid" value where the reference returns one).
// Functions that are declared but not implemented yet return Errc::unimplemented; see
// sim/docs/process-kp-coverage.md.
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/packet/ici.hpp"
#include "netlab/packet/packet.hpp"
#include "netlab/process/sim.hpp"
#include "netlab/process/types.hpp"
#include "netlab/rng/generator.hpp"
#include "netlab/rng/pdf_spec.hpp"

namespace netlab::process::kp {

using packet::Packet;
using DistPtr = std::shared_ptr<const rng::Distribution>;

// ---- context ----
Sim* current_sim();            // nullptr outside an invocation
Prohandle current_process();   // invalid outside

// ---- op_sim_* ----
double op_sim_time();
Status op_sim_end(std::string_view l0, std::string_view l1 = "", std::string_view l2 = "", std::string_view l3 = "");
Status op_sim_message(std::string_view l0, std::string_view l1 = "");
enum class SimErrorGravity { Abort, Recover, Warning, Diagnostic };
Status op_sim_error(SimErrorGravity g, std::string_view l1, std::string_view l2 = "");
bool op_sim_debug();
bool op_sim_anim();
bool op_sim_at_end();
Status op_sim_checkpoint();
Status op_sim_info_get(int info_type);

// ---- op_intrpt_* ----
IntrptType op_intrpt_type();
int op_intrpt_code();
int op_intrpt_strm();
int op_intrpt_stat();
Objid op_intrpt_source();
IciPtr op_intrpt_ici();
void* op_intrpt_state_ptr_get();
Result<Evhandle> op_intrpt_schedule_self(double time, int code);
Result<Evhandle> op_intrpt_schedule_remote(double time, int code, Objid mod_objid);
Result<Evhandle> op_intrpt_schedule_process(Prohandle h, double time, int code);
Result<Evhandle> op_intrpt_schedule_call(double time, int code, IntrptCallback callback, void* state);
Result<Evhandle> op_intrpt_schedule_mcast_global(double time, int code);
Status op_intrpt_force_remote(int code, Objid mod_objid);
Status op_intrpt_clear_self();
Status op_intrpt_type_register(IntrptType type, Prohandle h);
Status op_intrpt_port_register(int port_type, int port_index, Prohandle h);
Status op_intrpt_port_deregister(int port_type, int port_index);
Status op_intrpt_priority_set(IntrptType type, int code, int priority);
Status op_intrpt_priority_set_next(IntrptType type, int code, int priority);
Result<int> op_intrpt_priority_get(IntrptType type, int code);
Status op_intrpt_disable(IntrptType type, int code, bool next_only);
Status op_intrpt_enable(IntrptType type, int code);
Status op_intrpt_enable_all();
Status op_intrpt_esys_interface();

// ---- op_ev_* ----
Status op_ev_cancel(Evhandle& h);
Status op_ev_cancel_if_pending(Evhandle& h);
bool op_ev_pending(const Evhandle& h);
bool op_ev_valid(const Evhandle& h);
double op_ev_time(const Evhandle& h);
int op_ev_code(const Evhandle& h);
IntrptType op_ev_type(const Evhandle& h);
Objid op_ev_dst_id(const Evhandle& h);
Objid op_ev_src_id(const Evhandle& h);
bool op_ev_equal(const Evhandle& a, const Evhandle& b);
Result<Evhandle> op_ev_current();
Status op_ev_state_install(void* state);
Result<void*> op_ev_state(const Evhandle& h);
Status op_ev_state_clear(const Evhandle& h);
Result<int> op_ev_strm(const Evhandle& h);
Result<int> op_ev_stat(const Evhandle& h);
Result<IciPtr> op_ev_ici(const Evhandle& h);
Result<std::uint64_t> op_ev_id(const Evhandle& h);
Result<std::uint64_t> op_ev_current_execid();
Result<int> op_ev_count();
Result<Evhandle> op_ev_next(const Evhandle& h);
Result<Evhandle> op_ev_seek_time(double time, int flag);

// ---- op_pk_* ----
Result<Packet> op_pk_create(std::uint64_t bulk_size_bits);
Result<Packet> op_pk_create_fmt(std::string_view format_name);
Status op_pk_destroy(Packet& pk);
Result<Packet> op_pk_copy(const Packet& pk);  // new id, same contents
Result<Packet> op_pk_get(int instrm_index);
Status op_pk_send(Packet pk, int outstrm_index);
Status op_pk_send_forced(Packet pk, int outstrm_index);
Status op_pk_send_quiet(Packet pk, int outstrm_index);
Result<Evhandle> op_pk_send_delayed(Packet pk, int outstrm_index, double delay);
Result<Evhandle> op_pk_deliver(Packet pk, Objid mod_objid, int instrm_index);
Result<Evhandle> op_pk_deliver_delayed(Packet pk, Objid mod_objid, int instrm_index, double delay);
Status op_pk_deliver_forced(Packet pk, Objid mod_objid, int instrm_index);
Status op_pk_deliver_quiet(Packet pk, Objid mod_objid, int instrm_index);
std::uint64_t op_pk_total_size_get(const Packet& pk);
Status op_pk_total_size_set(Packet& pk, std::uint64_t bits);
std::uint64_t op_pk_bulk_size_get(const Packet& pk);
Status op_pk_bulk_size_set(Packet& pk, std::uint64_t bits);
packet::PacketId op_pk_id(const Packet& pk);
packet::PacketId op_pk_tree_id(const Packet& pk);
double op_pk_creation_time_get(const Packet& pk);
Status op_pk_creation_time_set(Packet& pk, double time);
std::string op_pk_format(const Packet& pk);  // "" for unformatted
Result<Objid> op_pk_creation_mod_get(const Packet& pk);
Status op_pk_creation_mod_set(Packet& pk, Objid mod);
// Named fields.
Status op_pk_nfd_set_int32(Packet& pk, std::string_view fd, std::int32_t v);
Status op_pk_nfd_set_int64(Packet& pk, std::string_view fd, std::int64_t v);
Status op_pk_nfd_set_dbl(Packet& pk, std::string_view fd, double v);
Status op_pk_nfd_set_objid(Packet& pk, std::string_view fd, Objid v);
Status op_pk_nfd_set_pkid(Packet& pk, std::string_view fd, packet::PacketId v);
Status op_pk_nfd_set_pkt(Packet& pk, std::string_view fd, Packet inner);  // encapsulate
Status op_pk_nfd_set_str(Packet& pk, std::string_view fd, std::string v);
Status op_pk_nfd_set_ptr(Packet& pk, std::string_view fd, void* v);
Status op_pk_nfd_set_info(Packet& pk, std::string_view fd, std::uint64_t size_bits);
Result<std::int32_t> op_pk_nfd_get_int32(const Packet& pk, std::string_view fd);
Result<std::int64_t> op_pk_nfd_get_int64(const Packet& pk, std::string_view fd);
Result<double> op_pk_nfd_get_dbl(const Packet& pk, std::string_view fd);
Result<Objid> op_pk_nfd_get_objid(const Packet& pk, std::string_view fd);
Result<packet::PacketId> op_pk_nfd_get_pkid(const Packet& pk, std::string_view fd);
Result<Packet> op_pk_nfd_get_pkt(Packet& pk, std::string_view fd);  // decapsulate (removes)
Result<Packet> op_pk_nfd_access_pkt(const Packet& pk, std::string_view fd);  // peek
Result<std::string> op_pk_nfd_get_str(const Packet& pk, std::string_view fd);
Result<void*> op_pk_nfd_get_ptr(const Packet& pk, std::string_view fd);
bool op_pk_nfd_is_set(const Packet& pk, std::string_view fd);
bool op_pk_nfd_exists(const Packet& pk, std::string_view fd);
Result<int> op_pk_nfd_name_to_index(const Packet& pk, std::string_view fd);
Result<std::uint64_t> op_pk_nfd_size(const Packet& pk, std::string_view fd);
Status op_pk_nfd_size_set(Packet& pk, std::string_view fd, std::uint64_t bits);
Status op_pk_nfd_strip(Packet& pk, std::string_view fd);
Result<int> op_pk_nfd_type(const Packet& pk, std::string_view fd);
// Indexed fields.
Result<std::int32_t> op_pk_fd_get_int32(const Packet& pk, int index);
Result<std::int64_t> op_pk_fd_get_int64(const Packet& pk, int index);
Result<double> op_pk_fd_get_dbl(const Packet& pk, int index);
Result<Packet> op_pk_fd_get_pkt(Packet& pk, int index);
Status op_pk_fd_set_int32(Packet& pk, int index, std::int32_t v);
Status op_pk_fd_set_int64(Packet& pk, int index, std::int64_t v);
Status op_pk_fd_set_dbl(Packet& pk, int index, double v);
Status op_pk_fd_set_pkt(Packet& pk, int index, Packet inner);
bool op_pk_fd_is_set(const Packet& pk, int index);
int op_pk_fd_max_index(const Packet& pk);
Result<std::string> op_pk_fd_index_to_name(const Packet& pk, int index);
Status op_pk_fd_strip(Packet& pk, int index);
Result<std::uint64_t> op_pk_fd_size(const Packet& pk, int index);
Result<int> op_pk_fd_type(const Packet& pk, int index);
Status op_pk_fd_set_ptr(Packet& pk, int index, void* v);
Result<void*> op_pk_fd_get_ptr(const Packet& pk, int index);
Status op_pk_fd_set_info(Packet& pk, int index, std::uint64_t size_bits);
int op_pk_num_fds(const Packet& pk);
// Encapsulated packet by format name (payload chain and packet fields).
Result<Packet> op_pk_encap_pk_get(Packet& pk, std::string_view format_name);
Result<Packet> op_pk_encap_pk_access(const Packet& pk, std::string_view format_name);
Status op_pk_encap_flag_set(Packet& pk, int index);
bool op_pk_encap_flag_is_set(const Packet& pk, int index);
// Priority (op_subq_pk_insert with kQposPrio), ICI, misc.
Status op_pk_priority_set(const Packet& pk, double prio);
double op_pk_priority_get(const Packet& pk);
Status op_pk_ici_set(Packet& pk, IciPtr ici);
IciPtr op_pk_ici_get(const Packet& pk);
Status op_pk_stamp(Packet& pk);
Result<double> op_pk_stamp_time_get(const Packet& pk);
Result<Objid> op_pk_stamp_mod_get(const Packet& pk);
Status op_pk_print(const Packet& pk);  // writes to the module log
Status op_pk_bcast_general(Packet pk);
Status op_pk_bcast_unique(Packet pk, Objid node);
Status op_pk_transfer(Packet& pk);
Status op_pk_convert_to_vvec(Packet& pk);
Status op_pk_convert_from_vvec(Packet& pk, std::string_view fmt);

// ---- op_ici_* ----
Result<IciPtr> op_ici_create(std::string_view format_name);
Status op_ici_destroy(IciPtr& ici);
Status op_ici_install(IciPtr ici);  // nullptr uninstalls
std::string op_ici_format(const IciPtr& ici);
Status op_ici_attr_set_int32(const IciPtr& ici, std::string_view name, std::int32_t v);
Status op_ici_attr_set_int64(const IciPtr& ici, std::string_view name, std::int64_t v);
Status op_ici_attr_set_dbl(const IciPtr& ici, std::string_view name, double v);
Status op_ici_attr_set_str(const IciPtr& ici, std::string_view name, std::string v);
Status op_ici_attr_set_ptr(const IciPtr& ici, std::string_view name, void* v);
Result<std::int32_t> op_ici_attr_get_int32(const IciPtr& ici, std::string_view name);
Result<std::int64_t> op_ici_attr_get_int64(const IciPtr& ici, std::string_view name);
Result<double> op_ici_attr_get_dbl(const IciPtr& ici, std::string_view name);
Result<std::string> op_ici_attr_get_str(const IciPtr& ici, std::string_view name);
Result<void*> op_ici_attr_get_ptr(const IciPtr& ici, std::string_view name);
bool op_ici_attr_exists(const IciPtr& ici, std::string_view name);
Result<std::uint64_t> op_ici_id(const IciPtr& ici);
Status op_ici_print(const IciPtr& ici);

// ---- op_strm_* ----
bool op_strm_empty(int instrm_index);
int op_strm_pksize(int instrm_index);
Status op_strm_flush(int instrm_index);
bool op_strm_connected(int strm_type, int index);
int op_strm_max_index_in();
int op_strm_max_index_out();
Status op_strm_access(int instrm_index);  // ACCESS interrupt (forced) to the upstream module
Result<int> op_strm_compat_q(int instrm_index);

// ---- op_stat_* ----
Result<Stathandle> op_stat_reg(std::string_view name, int index, StatScope scope);
Result<Stathandle> op_stat_obj_reg(std::string_view name, Objid obj, int index);
Status op_stat_write(Stathandle h, double value);
Status op_stat_write_t(Stathandle h, double value, double time);
Status op_stat_scalar_write(std::string_view name, double value);
Status op_stat_scalar_write_symbol(std::string_view name, std::string_view symbol, double value);
Status op_stat_local_write(int outstat_index, double value);
Result<double> op_stat_local_read(int instat_index);
bool op_stat_valid(Stathandle h);
Status op_stat_annotate(Stathandle h, std::string_view annotation);
Status op_stat_rename(Stathandle h, std::string_view new_name);
Result<int> op_stat_dim_size_get(std::string_view name, StatScope scope);
Result<int> op_stat_obj_dim_size_get(std::string_view name, Objid obj);
Status op_stat_tag_add_str(Stathandle h, std::string_view tag, std::string_view value);
Status op_stat_tag_add_dbl(Stathandle h, std::string_view tag, double value);
Status op_stat_tag_add_int32(Stathandle h, std::string_view tag, std::int32_t value);
Status op_stat_tag_add_int64(Stathandle h, std::string_view tag, std::int64_t value);
Result<Stathandle> op_stat_global_reg(std::string_view name);
Status op_stat_global_write(Stathandle h, double value);
Status op_stat_global_write_t(Stathandle h, double value, double time);

// ---- op_ima_* ----
Result<double> op_ima_obj_attr_get_dbl(Objid obj, std::string_view name);
Result<std::int32_t> op_ima_obj_attr_get_int32(Objid obj, std::string_view name);
Result<std::string> op_ima_obj_attr_get_str(Objid obj, std::string_view name);
Result<bool> op_ima_obj_attr_get_toggle(Objid obj, std::string_view name);
Result<Objid> op_ima_obj_attr_get_objid(Objid obj, std::string_view name);
Status op_ima_obj_attr_set_dbl(Objid obj, std::string_view name, double v);
Status op_ima_obj_attr_set_int32(Objid obj, std::string_view name, std::int32_t v);
Status op_ima_obj_attr_set_str(Objid obj, std::string_view name, std::string v);
Status op_ima_obj_attr_set_toggle(Objid obj, std::string_view name, bool v);
Status op_ima_obj_attr_set_objid(Objid obj, std::string_view name, Objid v);
bool op_ima_obj_attr_exists(Objid obj, std::string_view name);
Result<std::string> op_ima_obj_hname_get(Objid obj);
Result<double> op_ima_sim_attr_get_dbl(std::string_view name);
Result<std::int32_t> op_ima_sim_attr_get_int32(std::string_view name);
Result<std::string> op_ima_sim_attr_get_str(std::string_view name);
bool op_ima_sim_attr_exists(std::string_view name);
Result<void*> op_ima_obj_svar_get(Objid obj, std::string_view svar);
Status op_ima_obj_command(Objid obj, std::string_view command);
Status op_ima_obj_pos_get(Objid node);
Status op_ima_obj_pos_set_geodetic(Objid node, double lat, double lon, double alt);
Status op_ima_obj_pos_notification_register(Objid node, int code, int options);
Status op_ima_obj_event_notify(Objid obj, int event_type);
Status op_ima_traj_info_get(Objid obj, double time);
Result<void*> op_ima_obj_state_get(Objid obj);
Status op_ima_obj_state_set(Objid obj, void* state);

// ---- op_id_* / op_topo_* ----
Objid op_id_self();
ObjType op_id_to_type(Objid obj);
bool op_id_check(Objid obj);
Objid op_id_from_name(Objid parent, ObjType type, std::string_view name);
Objid op_id_from_hierarchical_name(std::string_view hname);
Result<Objid> op_id_from_userid(Objid parent, ObjType type, int userid);
Objid op_topo_parent(Objid obj);
Objid op_topo_child(Objid parent, ObjType type, int index);
int op_topo_child_count(Objid parent, ObjType type);
Objid op_topo_object(ObjType type, int index);
int op_topo_object_count(ObjType type);
Objid op_topo_assoc(Objid obj, int direction, ObjType type, int index);
int op_topo_assoc_count(Objid obj, int direction, ObjType type);
Objid op_topo_connect(Objid src, Objid dst, ObjType type, int index);
int op_topo_connect_count(Objid src, Objid dst, ObjType type);
int op_topo_num_nodes(Objid subnet);
int op_topo_num_subnets();
Result<int> op_topo_num_ptlinks(Objid obj);
Result<int> op_topo_num_buses(Objid obj);
Result<int> op_topo_num_taps(Objid obj);
Result<Objid> op_topo_tx_find(Objid src, Objid dst);
Result<Objid> op_topo_in_assoc(Objid obj, int index);
Result<Objid> op_topo_out_assoc(Objid obj, int index);
Result<int> op_topo_num_in_assoc(Objid obj);
Result<int> op_topo_num_out_assoc(Objid obj);

// ---- op_pro_* ----
Result<Prohandle> op_pro_create(std::string_view model, void* parmem);
Status op_pro_invoke(Prohandle h, void* argmem);
Status op_pro_destroy(Prohandle h);
Status op_pro_destroy_options(Prohandle h, int options);
Prohandle op_pro_self();
Prohandle op_pro_parent(Prohandle h);
Prohandle op_pro_root(Objid mod_objid);
int op_pro_id(Prohandle h);
bool op_pro_valid(Prohandle h);
bool op_pro_equal(Prohandle a, Prohandle b);
Objid op_pro_mod_objid(Prohandle h);
Prohandle op_pro_invoker(Prohandle h, InvMode* mode);
void* op_pro_argmem_access();
void* op_pro_parmem_access();
void* op_pro_modmem_access();
Status op_pro_modmem_install(void* mem);
Status op_pro_tag_set(Prohandle h, std::string_view tag);
Result<void*> op_pro_svar_get(Prohandle h, std::string_view svar);
// Process registry (discovery) in the style of the std-library helpers.
Status op_pro_registry_set(Prohandle h, std::string_view name, std::string_view value);
std::vector<Prohandle> op_pro_registry_discover(std::string_view name, std::string_view value);

// ---- op_dist_* ----
Result<DistPtr> op_dist_load(std::string_view name, double arg0, double arg1);
Result<DistPtr> op_dist_load_spec(std::string_view spec);  // rng::PdfSpec grammar, e.g. "exponential(1.0)"
Status op_dist_unload(DistPtr& d);
double op_dist_outcome(const DistPtr& d);
double op_dist_outcome_gen(const DistPtr& d, rng::Rng& gen);
double op_dist_uniform(double limit);
double op_dist_exponential(double mean);
Result<double> op_dist_outcome_ext(const DistPtr& d, double rand_num);
Status op_dist_qwait_estimate();

// ---- op_prg_* ----
class PrgList {
public:
    std::size_t size() const { return items_.size(); }
    std::vector<void*>& items() { return items_; }
    const std::vector<void*>& items() const { return items_; }

private:
    std::vector<void*> items_;
};
PrgList op_prg_list_create();
std::size_t op_prg_list_size(const PrgList& l);
Status op_prg_list_insert(PrgList& l, void* elem, int pos);  // kListposHead/Tail or index
Result<void*> op_prg_list_remove(PrgList& l, int pos);
Result<void*> op_prg_list_access(const PrgList& l, int pos);
Status op_prg_list_insert_sorted(PrgList& l, void* elem, int (*cmp)(const void*, const void*));
Status op_prg_list_sort(PrgList& l, int (*cmp)(const void*, const void*));
Result<std::size_t> op_prg_list_elem_find(const PrgList& l, void* elem);
Status op_prg_list_elems_copy(const PrgList& from, PrgList& to);
Status op_prg_list_transfer(PrgList& from, PrgList& to);
void op_prg_list_init(PrgList& l);
void op_prg_list_free(PrgList& l);
Status op_prg_list_map(PrgList& l, void (*fn)(void*));
void* op_prg_mem_alloc(std::size_t size);  // compat only: C-style memory
void op_prg_mem_free(void* p);
void* op_prg_mem_realloc(void* p, std::size_t size);
void* op_prg_mem_copy_create(const void* src, std::size_t size);
void op_prg_mem_copy(void* dst, const void* src, std::size_t size);
std::vector<std::string> op_prg_str_decomp(std::string_view s, std::string_view separators);
Status op_prg_odb_print_major(std::string_view l0, std::string_view l1 = "", std::string_view l2 = "");
Status op_prg_odb_print_minor(std::string_view l0, std::string_view l1 = "", std::string_view l2 = "");
bool op_prg_odb_ltrace_active(std::string_view label);
bool op_prg_odb_trace_active();
bool op_prg_odb_pktrace_active(const Packet& pk);
Status op_prg_odb_bkpt(std::string_view label);
Status op_prg_odb_command_register(std::string_view command);
struct LogHandle {
    std::string category, subcategory;
    int limit = 0;
    bool valid() const { return !category.empty(); }
};
Result<LogHandle> op_prg_log_handle_create(std::string_view category, std::string_view subcategory, int limit);
Status op_prg_log_entry_write(const LogHandle& h, std::string_view text);
Status op_prg_log_entry_write_t(const LogHandle& h, double time, std::string_view text);
Status op_prg_log_entry_write_options(const LogHandle& h, std::string_view text, int options);
Result<int> op_prg_log_handle_severity_get(const LogHandle& h);
Status op_prg_log_handle_severity_set(LogHandle& h, int severity);
Status op_prg_text_output(std::string_view text);
rng::Rng op_prg_random_gen_create(std::uint64_t seed);
double op_prg_random_double_gen(rng::Rng& g);
std::int64_t op_prg_random_integer_gen(rng::Rng& g, std::int64_t max_exclusive);
Status op_prg_random_gen_destroy(rng::Rng& g);
Status op_prg_pmo_define(std::string_view name, std::size_t size, int count);
Status op_prg_pmo_alloc();
Status op_prg_pmo_dealloc(void* p);
Status op_prg_cmo_define(std::string_view name);
Status op_prg_cmo_alloc(std::size_t size);
Status op_prg_cmo_dealloc(void* p);
Status op_prg_mt_global_lock();
Status op_prg_mt_global_unlock();
Status op_prg_mt_mutex_create(int options);
Status op_prg_mt_mutex_destroy();
Status op_prg_mt_mutex_lock(int mode);
Status op_prg_mt_mutex_unlock();
Status op_prg_gdf_read(std::string_view file);

// ---- op_subq_* / op_q_* ----
QInsResult op_subq_pk_insert(int subq_index, Packet pk, int pos);
Result<Packet> op_subq_pk_access(int q_select, int pos);
Result<Packet> op_subq_pk_remove(int q_select, int pos);
bool op_subq_empty(int subq_select);
Status op_subq_flush(int subq_select);
double op_subq_stat(int subq_select, int stat_flag);
Result<int> op_subq_index_map(int q_select);
Status op_subq_sort(int subq_select);
Status op_subq_pk_swap(int subq_select, int pos1, int pos2);
Status op_subq_print(int subq_select);
bool op_q_empty();
Status op_q_flush();
double op_q_stat(int stat_flag);
Result<double> op_q_insert_time(const Packet& pk);
Result<double> op_q_wait_time(const Packet& pk);

}  // namespace netlab::process::kp
