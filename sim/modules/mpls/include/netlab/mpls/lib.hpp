#pragma once
// The label information base and the label-stack operations (spec-mpls.md section 4).
//
// One label space holds three tables over one label range:
//   * the FTN (`flm_table_ptr`), keyed by FEC *name*, used for an unlabelled arrival at an
//     ingress LER;
//   * the ILM (`ilm_table_ptr`), a dense vector indexed by the incoming label value, used at a
//     transit or egress LSR;
//   * the NHLFE table (`nhlfe_table_ptr`), a dense vector indexed by NHLFE index.
// A FEC or a label maps to a *list* of NHLFEs, which is what makes load balancing and backup
// LSPs possible.
//
// Determinism: every string-keyed table here is an ordered map (CONTRACT.md forbids
// unordered-container iteration in anything that reaches a result), the free list is a FIFO
// deque, and the one random draw (the weighted NHLFE selector) takes its uniform from the
// calling process's own stream, passed in by the caller.
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/process/types.hpp"
#include "netlab/mpls/exp_phb.hpp"
#include "netlab/mpls/fec.hpp"
#include "netlab/mpls/types.hpp"

namespace netlab::mpls {

// ---- 4.4 the label-stack entry ---------------------------------------------------------------
// `selector` is declared by the reference model and never written; it is presumably the RFC 3032
// bottom-of-stack bit, which the model does not use because it derives "bottom of stack" from
// the length of the list (spec 26 item 6). We keep the member so the record is the same shape
// and never write it either.
struct LabelStackEntry {
    std::int32_t label = MPLSC_Label_Invalid;
    std::int32_t exp = 0;
    std::int32_t selector = 0;
    std::int32_t ttl = 0;
};

// Head of the vector is the TOP of the stack, as the reference model's list is.
using LabelStack = std::vector<LabelStackEntry>;

// ---- 4.5 the NHLFE record --------------------------------------------------------------------
struct Nhlfe {
    netaddr::Ipv4Address next_hop_address{};
    std::int32_t outgoing_label = MPLSC_Label_Invalid;  // 3 means "pop"
    std::int32_t outgoing_interface = kNoOutgoingInterface;
    LabelOperation label_operation = LabelOperation::Label_Operation_Push;
    std::vector<std::string> fecs;  // the incoming FECs mapped onto this NHLFE
    std::optional<ExpPhbMap> exp_to_phb;  // per-LSP map, else the node map is used
    std::int32_t nhlfe_table_index = NHLFE_INDEX_NOT_SET;
    process::ObjId lsp_objid = process::kInvalidObjId;
    std::string lsp_name;
    netaddr::Ipv4Address lsp_dest_address{};
    LspType lsp_type = MplsC_Lsp_Type_Unspec;
    double bw = 0;
    // false means the LSP is dead beyond this hop; the point of local repair uses it to switch
    // to the bypass tunnel.
    bool lsp_status = true;
    std::string bypass_tunnel_name;
    std::int32_t bypass_nhlfe_index = NHLFE_INDEX_NOT_SET;
    std::int32_t ref_count = 0;
    // False on a record whose last binding was released, which makes its slot in the dense NHLFE
    // table reusable: a prefix that flaps must not grow the table without bound (spec 11.8).
    bool in_use = true;
    // Rate-statistic bookkeeping (spec 19.2).
    SimTime last_in_stat_update_time = SimTime::max();
    SimTime last_out_stat_update_time = SimTime::max();
    std::int32_t in_flow_stat_index = -1;
    std::int32_t out_flow_stat_index = -1;
    std::int32_t link_flow_stat_index = -1;
};

// One element of a FEC's or a label's NHLFE list (`MplsT_NHLFE_Info`).
struct NhlfeInfo {
    std::int32_t nhlfe_index = NHLFE_INDEX_NOT_SET;
    double weight = 0;
    double original_weight = 0;
    process::ObjId lsp_objid = process::kInvalidObjId;
    std::string lsp_name;
};

// An FTN or ILM entry (`MplsT_Label_Info`). `nhlfes` is the list; an entry whose binding list was
// released by `label_free` has `bindings_released` set, which is the defect the spec records in
// section 4.2 and which our port repairs on reuse.
struct LabelInfo {
    std::int32_t label = MPLSC_Label_Invalid;
    std::string fec;
    std::optional<TrunkInstance> trunk;
    std::vector<NhlfeInfo> nhlfes;
};

// The result of a lookup: the NHLFE index the selector chose plus the entry's trunk instance (so
// the caller can run the conformance check against it).
struct LookupResult {
    std::int32_t nhlfe_index = NHLFE_INDEX_NOT_SET;
    LabelInfo* entry = nullptr;
    bool found() const { return nhlfe_index != NHLFE_INDEX_NOT_SET; }
};

// A uniform(0,1) source. The caller passes its own process's draw so that the sequence depends
// only on how many packets that node forwarded (spec 24.5 item 1).
using UniformFn = std::function<double()>;

class LabelSpace {
public:
    LabelSpace();

    // ---- 4.2 label allocation ----------------------------------------------------------------
    // The first dynamically allocated label of any label space is 16; labels rise strictly while
    // the free list is empty; a freed label comes back FIFO (appended at the tail, taken from
    // the head).
    std::int32_t allocate_new_label();
    // A configured static label. Increments `next_available_max_label` on every call and pads the
    // ILM with absent entries when the label is beyond its current end (spec 4.2).
    void allocate_static_label(std::int32_t label);
    // Frees the label: the ILM entry's NHLFE-binding list is released and the label is appended
    // to the tail of the free list. Our port recreates the binding list on reuse, which is the
    // one place the reference implementation leaves a null list behind.
    void label_free(std::int32_t label);
    std::int32_t next_available_max_label() const { return next_label_; }
    std::size_t ilm_size() const { return ilm_.size(); }
    const std::deque<std::int32_t>& freed_labels() const { return freed_; }

    // ---- tables -------------------------------------------------------------------------------
    LabelInfo* ilm_entry(std::int32_t label);
    const LabelInfo* ilm_entry(std::int32_t label) const;
    LabelInfo* ftn_entry(std::string_view fec);
    const LabelInfo* ftn_entry(std::string_view fec) const;
    const std::map<std::string, LabelInfo, std::less<>>& ftn() const { return flm_; }
    std::map<std::string, LabelInfo, std::less<>>& ftn() { return flm_; }
    std::size_t ftn_size() const { return flm_.size(); }

    std::int32_t nhlfe_add(Nhlfe n);  // returns the NHLFE index
    Nhlfe* nhlfe(std::int32_t index);
    const Nhlfe* nhlfe(std::int32_t index) const;
    std::size_t nhlfe_count() const { return nhlfes_.size(); }
    std::vector<Nhlfe>& nhlfes() { return nhlfes_; }
    const std::vector<Nhlfe>& nhlfes() const { return nhlfes_; }

    // Binds an NHLFE to an ILM entry (creating the entry when the label was reused) or to an FTN
    // entry. Both append at the tail of the entry's NHLFE list, which is what makes
    // `simple_selection_function` return the most recently added one, and both renormalise the
    // entry's non-backup weights afterwards (see `weights_renormalise`).
    void bind_nhlfe_to_label(std::int32_t label, const NhlfeInfo& info, const std::vector<std::string>& fecs = {});
    void bind_nhlfe_to_fec(std::string_view fec, const NhlfeInfo& info, std::int32_t label = MPLSC_Label_Invalid);

    // Divides every non-backup weight of one entry's NHLFE list by the sum of the list's
    // `original_weight`s, so that the configured weights are a *ratio* and the weighted selector
    // sees a probability split that sums to one. Runs on every bind (spec 4.3).
    static void weights_renormalise(LabelInfo& entry);

    // Releases everything one FEC's FTN entry owns and removes the entry: each bound NHLFE's
    // label goes back on the free list and the NHLFE records are marked unused, so a prefix that
    // flaps does not grow the NHLFE table without bound. Returns the number of NHLFE records
    // released (spec 11.8).
    std::size_t ftn_entry_release(std::string_view fec);

    // The FEC names whose FTN entry holds an NHLFE of `lsp_name`, in FEC-name order. Maintained
    // by the two bind methods, so a failure notification touches only the rows of the LSP that
    // failed instead of rescanning every table (spec 22.4).
    const std::vector<std::string>* fecs_of_lsp(std::string_view lsp_name) const;
    // The indices of the NHLFE records that belong to `lsp_name`, ascending. Maintained by
    // `nhlfe_add`, for the same reason: a network-wide failure notification reaches every node
    // of the scenario, so flipping one LSP's records must not walk the whole table.
    const std::vector<std::int32_t>* nhlfes_of_lsp(std::string_view lsp_name) const;

    // ---- 4.3 lookups and the two selectors ---------------------------------------------------
    // The FTN lookup runs the *weighted* selector (load balancing happens only at the ingress);
    // the ILM lookup runs the simple one, which takes the tail of the list.
    LookupResult nhlfe_from_fec_find(std::string_view fec, const UniformFn& uniform);
    LookupResult nhlfe_from_label_find(std::int32_t label);

    static std::int32_t simple_selection_function(const std::vector<NhlfeInfo>& list);
    static std::int32_t weighted_selection_function(const std::vector<NhlfeInfo>& list, const UniformFn& uniform);

    // ---- bypass tunnels -----------------------------------------------------------------------
    void bypass_tunnel_set(std::string name, std::int32_t nhlfe_index);
    std::optional<std::int32_t> bypass_tunnel(std::string_view name) const;
    const std::map<std::string, std::int32_t, std::less<>>& bypass_tunnels() const { return bypass_; }

private:
    void index_lsp_fec(std::string_view lsp_name, std::string_view fec);
    void index_lsp_nhlfe(std::string_view lsp_name, std::int32_t index);
    // True while any FTN or ILM entry still binds this NHLFE index.
    bool nhlfe_is_bound(std::int32_t index) const;

    std::map<std::string, LabelInfo, std::less<>> flm_;  // FTN, keyed by FEC name
    std::vector<std::optional<LabelInfo>> ilm_;          // dense, indexed by label value
    std::vector<Nhlfe> nhlfes_;
    std::deque<std::int32_t> freed_;
    std::deque<std::int32_t> freed_nhlfes_;  // FIFO, like the label free list
    std::map<std::string, std::int32_t, std::less<>> bypass_;
    // lsp_name -> the FEC names of the FTN entries that carry one of its NHLFEs, sorted.
    std::map<std::string, std::vector<std::string>, std::less<>> lsp_fecs_;
    // lsp_name -> the indices of its NHLFE records, ascending.
    std::map<std::string, std::vector<std::int32_t>, std::less<>> lsp_nhlfes_;
    std::int32_t next_label_ = MPLSC_MAX_RESERVED_LABEL + 1;
};

// A node's label spaces: one per interface, or one global one. Which it is is a property of the
// node (the reference model keeps the flag in the IP module data), and
// `label_space_handle_get(in_iface)` resolves it.
class LabelSpaceTable {
public:
    explicit LabelSpaceTable(bool global = true) : global_(global) {}
    bool global() const { return global_; }
    void set_global(bool g) { global_ = g; }
    // Resolves the label space for an incoming interface, creating it on first use.
    LabelSpace& handle_get(std::int32_t in_iface);
    LabelSpace* find(std::int32_t in_iface);
    const LabelSpace* find(std::int32_t in_iface) const;
    std::size_t size() const { return spaces_.size(); }
    std::map<std::int32_t, LabelSpace>& spaces() { return spaces_; }
    const std::map<std::int32_t, LabelSpace>& spaces() const { return spaces_; }

private:
    std::int32_t index_of(std::int32_t in_iface) const { return global_ ? 0 : in_iface; }
    bool global_ = true;
    std::map<std::int32_t, LabelSpace> spaces_;
};

// ---- 5.3 TE bindings -------------------------------------------------------------------------
// The ingress LER's statement "traffic matching these FECs, arriving on these interfaces, with
// this traffic trunk, goes onto this LSP".
struct TeBinding {
    std::vector<std::int32_t> bound_ifaces;
    std::vector<FecInfo> bound_fecs;
    std::string bound_trunk_name;
};

// `mpls_support_ftn_build`: writes the FTN entries of one binding onto one NHLFE, once per bound
// interface. The label space is the global one when the node uses global allocation and the
// bound interface's own otherwise, but the FEC *name* always carries the bound interface in its
// seventh field, because that is the name the forwarding path computes for a packet arriving
// there. A binding with no bound interface therefore installs nothing, exactly as the reference
// model's loop over the bound interfaces does (spec 5.1, 5.3).
void ftn_build(LabelSpaceTable& spaces, const TeBinding& binding, std::int32_t nhlfe_index, double weight,
               process::ObjId lsp_objid, std::string_view lsp_name,
               const std::optional<TrafficTrunk>& trunk = std::nullopt, SimTime now = SimTime{});

// The name-to-binding registry a node keeps for its LSPs.
class RegisteredLsps {
public:
    void create(std::string lsp_name, TeBinding binding);
    void destroy(std::string_view lsp_name);
    const TeBinding* find(std::string_view lsp_name) const;
    const std::map<std::string, TeBinding, std::less<>>& all() const { return m_; }

private:
    std::map<std::string, TeBinding, std::less<>> m_;
};

// `mpls_support_lsp_mappings_reset`: flips every mapping of one LSP. On failure
// (MPLSC_LSP_FAILURE) each NHLFE's `lsp_status` goes false and the weight of every FTN entry of
// that LSP becomes Failed_LSP_Weight (-2), so the weighted selector stops choosing it at once
// and falls through to the backup; on recovery the original weight is restored.
void lsp_mappings_reset(LabelSpaceTable& spaces, std::string_view lsp_name, std::int32_t status);

// `mpls_mgr_lsp_weight_set`: writes the weight of every FTN entry of one LSP in one label space.
void lsp_weight_set(LabelSpace& ls, std::string_view lsp_name, std::int32_t status);

}  // namespace netlab::mpls
