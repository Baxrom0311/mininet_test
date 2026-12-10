#include "netlab/mpls/lib.hpp"

#include <algorithm>

namespace netlab::mpls {

LabelSpace::LabelSpace() {
    // The reserved labels 0..15 are pre-created as ILM entries, and the first dynamically
    // allocated label is therefore 16 (spec 4.2).
    for (std::int32_t l = 0; l <= MPLSC_MAX_RESERVED_LABEL; ++l) {
        if (static_cast<std::size_t>(l) >= ilm_.size()) ilm_.resize(static_cast<std::size_t>(l) + 1);
        LabelInfo e;
        e.label = l;
        ilm_[static_cast<std::size_t>(l)] = std::move(e);
    }
    next_label_ = MPLSC_MAX_RESERVED_LABEL + 1;
}

std::int32_t LabelSpace::allocate_new_label() {
    std::int32_t label;
    bool reused = false;
    if (!freed_.empty()) {
        label = freed_.front();  // FIFO: the oldest freed label comes back first
        freed_.pop_front();
        reused = true;
    } else {
        label = next_label_;
        ++next_label_;
    }
    if (static_cast<std::size_t>(label) >= ilm_.size()) ilm_.resize(static_cast<std::size_t>(label) + 1);
    std::optional<LabelInfo>& slot = ilm_[static_cast<std::size_t>(label)];
    if (!slot.has_value()) {
        LabelInfo e;
        e.label = label;
        slot = std::move(e);
    } else if (reused) {
        // The reference implementation skips entry creation here precisely because an entry
        // already exists, and `label_free` left its binding list null, so the next bind operates
        // on a null list. Our port recreates the list, which is the deviation spec 4.2 asks for.
        slot->nhlfes.clear();
        slot->fec.clear();
        slot->trunk.reset();
        slot->label = label;
    }
    return label;
}

void LabelSpace::allocate_static_label(std::int32_t label) {
    // Every call advances the next-available counter, and a label beyond the end of the ILM pads
    // it with absent entries, so the first dynamic label after static configuration is not
    // simply max(static) + 1 (spec 4.2, open item 26.8).
    ++next_label_;
    if (label < 0) return;
    if (static_cast<std::size_t>(label) >= ilm_.size()) ilm_.resize(static_cast<std::size_t>(label) + 1);
    std::optional<LabelInfo>& slot = ilm_[static_cast<std::size_t>(label)];
    if (!slot.has_value()) {
        LabelInfo e;
        e.label = label;
        slot = std::move(e);
    }
}

void LabelSpace::label_free(std::int32_t label) {
    if (label < 0 || static_cast<std::size_t>(label) >= ilm_.size()) return;
    std::optional<LabelInfo>& slot = ilm_[static_cast<std::size_t>(label)];
    if (slot.has_value()) slot->nhlfes.clear();
    freed_.push_back(label);  // appended at the TAIL
}

LabelInfo* LabelSpace::ilm_entry(std::int32_t label) {
    if (label < 0 || static_cast<std::size_t>(label) >= ilm_.size()) return nullptr;
    std::optional<LabelInfo>& slot = ilm_[static_cast<std::size_t>(label)];
    return slot.has_value() ? &*slot : nullptr;
}

const LabelInfo* LabelSpace::ilm_entry(std::int32_t label) const {
    if (label < 0 || static_cast<std::size_t>(label) >= ilm_.size()) return nullptr;
    const std::optional<LabelInfo>& slot = ilm_[static_cast<std::size_t>(label)];
    return slot.has_value() ? &*slot : nullptr;
}

LabelInfo* LabelSpace::ftn_entry(std::string_view fec) {
    auto it = flm_.find(fec);
    return it == flm_.end() ? nullptr : &it->second;
}

const LabelInfo* LabelSpace::ftn_entry(std::string_view fec) const {
    auto it = flm_.find(fec);
    return it == flm_.end() ? nullptr : &it->second;
}

void LabelSpace::index_lsp_nhlfe(std::string_view lsp_name, std::int32_t index) {
    if (lsp_name.empty()) return;
    std::vector<std::int32_t>& list = lsp_nhlfes_[std::string(lsp_name)];
    auto at = std::lower_bound(list.begin(), list.end(), index);
    if (at == list.end() || *at != index) list.insert(at, index);
}

const std::vector<std::int32_t>* LabelSpace::nhlfes_of_lsp(std::string_view lsp_name) const {
    auto it = lsp_nhlfes_.find(lsp_name);
    return it == lsp_nhlfes_.end() ? nullptr : &it->second;
}

std::int32_t LabelSpace::nhlfe_add(Nhlfe n) {
    if (!freed_nhlfes_.empty()) {
        const std::int32_t index = freed_nhlfes_.front();  // FIFO, like the label free list
        freed_nhlfes_.pop_front();
        n.nhlfe_table_index = index;
        n.in_use = true;
        index_lsp_nhlfe(n.lsp_name, index);
        nhlfes_[static_cast<std::size_t>(index)] = std::move(n);
        return index;
    }
    const auto index = static_cast<std::int32_t>(nhlfes_.size());
    n.nhlfe_table_index = index;
    n.in_use = true;
    index_lsp_nhlfe(n.lsp_name, index);
    nhlfes_.push_back(std::move(n));
    return index;
}

Nhlfe* LabelSpace::nhlfe(std::int32_t index) {
    if (index < 0 || static_cast<std::size_t>(index) >= nhlfes_.size()) return nullptr;
    return &nhlfes_[static_cast<std::size_t>(index)];
}

const Nhlfe* LabelSpace::nhlfe(std::int32_t index) const {
    if (index < 0 || static_cast<std::size_t>(index) >= nhlfes_.size()) return nullptr;
    return &nhlfes_[static_cast<std::size_t>(index)];
}

void LabelSpace::weights_renormalise(LabelInfo& entry) {
    // Only the non-backup entries count towards the total, and the divisor is the sum of the
    // *configured* weights, so a repeated bind cannot compound the division.
    double total = 0;
    for (const NhlfeInfo& e : entry.nhlfes) {
        if (e.weight >= 0) total += e.original_weight;
    }
    if (total <= 0) return;
    for (NhlfeInfo& e : entry.nhlfes) {
        if (e.weight >= 0) e.weight = e.original_weight / total;
    }
}

void LabelSpace::index_lsp_fec(std::string_view lsp_name, std::string_view fec) {
    if (lsp_name.empty()) return;
    std::vector<std::string>& list = lsp_fecs_[std::string(lsp_name)];
    auto at = std::lower_bound(list.begin(), list.end(), fec);
    if (at == list.end() || *at != fec) list.insert(at, std::string(fec));
}

const std::vector<std::string>* LabelSpace::fecs_of_lsp(std::string_view lsp_name) const {
    auto it = lsp_fecs_.find(lsp_name);
    return it == lsp_fecs_.end() ? nullptr : &it->second;
}

bool LabelSpace::nhlfe_is_bound(std::int32_t index) const {
    for (const auto& [name, entry] : flm_) {
        (void)name;
        for (const NhlfeInfo& b : entry.nhlfes) {
            if (b.nhlfe_index == index) return true;
        }
    }
    for (const std::optional<LabelInfo>& slot : ilm_) {
        if (!slot.has_value()) continue;
        for (const NhlfeInfo& b : slot->nhlfes) {
            if (b.nhlfe_index == index) return true;
        }
    }
    return false;
}

std::size_t LabelSpace::ftn_entry_release(std::string_view fec) {
    auto it = flm_.find(fec);
    if (it == flm_.end()) return 0;
    const std::vector<NhlfeInfo> bindings = it->second.nhlfes;
    // The FEC's own incoming label, if the binding allocated one, goes back on the free list.
    // The NHLFE's *outgoing* label does not: it belongs to the downstream node's label space and
    // was handed to us in a label mapping.
    const std::int32_t own_label = it->second.label;
    for (const NhlfeInfo& b : bindings) {
        auto fi = lsp_fecs_.find(b.lsp_name);
        if (fi == lsp_fecs_.end()) continue;
        auto at = std::lower_bound(fi->second.begin(), fi->second.end(), fec);
        if (at != fi->second.end() && *at == fec) fi->second.erase(at);
        if (fi->second.empty()) lsp_fecs_.erase(fi);
    }
    flm_.erase(it);
    if (own_label > MPLSC_MAX_RESERVED_LABEL) label_free(own_label);

    std::size_t released = 0;
    for (const NhlfeInfo& b : bindings) {
        Nhlfe* n = nhlfe(b.nhlfe_index);
        if (n == nullptr || !n->in_use) continue;
        if (nhlfe_is_bound(b.nhlfe_index)) continue;  // another FEC or label still uses it
        auto ni = lsp_nhlfes_.find(n->lsp_name);
        if (ni != lsp_nhlfes_.end()) {
            auto at = std::lower_bound(ni->second.begin(), ni->second.end(), b.nhlfe_index);
            if (at != ni->second.end() && *at == b.nhlfe_index) ni->second.erase(at);
            if (ni->second.empty()) lsp_nhlfes_.erase(ni);
        }
        *n = Nhlfe{};
        n->nhlfe_table_index = b.nhlfe_index;
        n->in_use = false;
        freed_nhlfes_.push_back(b.nhlfe_index);
        ++released;
    }
    return released;
}

void LabelSpace::bind_nhlfe_to_label(std::int32_t label, const NhlfeInfo& info,
                                     const std::vector<std::string>& fecs) {
    if (label < 0) return;
    if (static_cast<std::size_t>(label) >= ilm_.size()) ilm_.resize(static_cast<std::size_t>(label) + 1);
    std::optional<LabelInfo>& slot = ilm_[static_cast<std::size_t>(label)];
    if (!slot.has_value()) {
        LabelInfo e;
        e.label = label;
        slot = std::move(e);
    }
    slot->nhlfes.push_back(info);
    weights_renormalise(*slot);
    if (!fecs.empty()) slot->fec = fecs.front();
    Nhlfe* n = nhlfe(info.nhlfe_index);
    if (n != nullptr) {
        for (const std::string& f : fecs) {
            if (std::find(n->fecs.begin(), n->fecs.end(), f) == n->fecs.end()) n->fecs.push_back(f);
        }
    }
}

void LabelSpace::bind_nhlfe_to_fec(std::string_view fec, const NhlfeInfo& info, std::int32_t label) {
    auto it = flm_.find(fec);
    if (it == flm_.end()) {
        LabelInfo e;
        e.label = label;
        e.fec = std::string(fec);
        it = flm_.emplace(std::string(fec), std::move(e)).first;
    } else if (label != MPLSC_Label_Invalid) {
        it->second.label = label;
    }
    it->second.nhlfes.push_back(info);
    weights_renormalise(it->second);
    index_lsp_fec(info.lsp_name, fec);
    Nhlfe* n = nhlfe(info.nhlfe_index);
    if (n != nullptr && std::find(n->fecs.begin(), n->fecs.end(), fec) == n->fecs.end()) {
        n->fecs.emplace_back(fec);
    }
}

std::int32_t LabelSpace::simple_selection_function(const std::vector<NhlfeInfo>& list) {
    if (list.empty()) return NHLFE_INDEX_NOT_SET;
    return list.back().nhlfe_index;  // the TAIL, i.e. the most recently added
}

std::int32_t LabelSpace::weighted_selection_function(const std::vector<NhlfeInfo>& list, const UniformFn& uniform) {
    if (list.empty()) return NHLFE_INDEX_NOT_SET;
    const double r = uniform ? uniform() : 0.0;  // one draw per forwarded packet
    double total = 0;
    for (const NhlfeInfo& e : list) {
        if (e.weight >= 0) {
            total += e.weight;
            if (total >= r) return e.nhlfe_index;
        }
    }
    for (const NhlfeInfo& e : list) {  // no primary matched: the first operational backup
        if (e.weight == Backup_LSP_Weight) return e.nhlfe_index;
    }
    return NHLFE_INDEX_NOT_SET;
}

LookupResult LabelSpace::nhlfe_from_fec_find(std::string_view fec, const UniformFn& uniform) {
    LookupResult r;
    LabelInfo* e = ftn_entry(fec);
    if (e == nullptr) return r;
    r.entry = e;
    r.nhlfe_index = weighted_selection_function(e->nhlfes, uniform);
    return r;
}

LookupResult LabelSpace::nhlfe_from_label_find(std::int32_t label) {
    LookupResult r;
    LabelInfo* e = ilm_entry(label);
    if (e == nullptr) return r;
    r.entry = e;
    r.nhlfe_index = simple_selection_function(e->nhlfes);
    return r;
}

void LabelSpace::bypass_tunnel_set(std::string name, std::int32_t nhlfe_index) {
    bypass_[std::move(name)] = nhlfe_index;
}

std::optional<std::int32_t> LabelSpace::bypass_tunnel(std::string_view name) const {
    auto it = bypass_.find(name);
    if (it == bypass_.end()) return std::nullopt;
    return it->second;
}

LabelSpace& LabelSpaceTable::handle_get(std::int32_t in_iface) {
    const std::int32_t key = index_of(in_iface);
    auto it = spaces_.find(key);
    if (it == spaces_.end()) it = spaces_.emplace(key, LabelSpace{}).first;
    return it->second;
}

LabelSpace* LabelSpaceTable::find(std::int32_t in_iface) {
    auto it = spaces_.find(index_of(in_iface));
    return it == spaces_.end() ? nullptr : &it->second;
}

const LabelSpace* LabelSpaceTable::find(std::int32_t in_iface) const {
    auto it = spaces_.find(index_of(in_iface));
    return it == spaces_.end() ? nullptr : &it->second;
}

void ftn_build(LabelSpaceTable& spaces, const TeBinding& binding, std::int32_t nhlfe_index, double weight,
               process::ObjId lsp_objid, std::string_view lsp_name, const std::optional<TrafficTrunk>& trunk,
               SimTime now) {
    NhlfeInfo info;
    info.nhlfe_index = nhlfe_index;
    info.weight = weight;
    info.original_weight = weight;
    info.lsp_objid = lsp_objid;
    info.lsp_name = std::string(lsp_name);

    // One mapping per bound interface. The label space is the global one when the node uses
    // global allocation and the interface's own otherwise, but the FEC name always carries the
    // bound interface, because the attributes tie an interface to a FEC name while the name the
    // forwarding path computes carries the interface the packet arrived on.
    for (std::int32_t iface : binding.bound_ifaces) {
        LabelSpace& ls = spaces.handle_get(spaces.global() ? 0 : iface);
        for (const FecInfo& f : binding.bound_fecs) {
            FecInfo bound = f;
            bound.in_iface = iface;
            bound.fec_name = fec_compute(bound);
            ls.bind_nhlfe_to_fec(bound.fec_name, info);
            if (trunk.has_value()) {
                LabelInfo* e = ls.ftn_entry(bound.fec_name);
                if (e != nullptr && !e->trunk.has_value()) e->trunk = traffic_trunk_activate(*trunk, now);
            }
        }
    }
}

void RegisteredLsps::create(std::string lsp_name, TeBinding binding) { m_[std::move(lsp_name)] = std::move(binding); }

void RegisteredLsps::destroy(std::string_view lsp_name) {
    auto it = m_.find(lsp_name);
    if (it != m_.end()) m_.erase(it);
}

const TeBinding* RegisteredLsps::find(std::string_view lsp_name) const {
    auto it = m_.find(lsp_name);
    return it == m_.end() ? nullptr : &it->second;
}

void lsp_weight_set(LabelSpace& ls, std::string_view lsp_name, std::int32_t status) {
    // Only the FTN entries that actually carry one of this LSP's NHLFEs, taken from the label
    // space's own lsp_name index, so a failure notification costs O(rows of this LSP) instead of
    // a full rescan of every table.
    const std::vector<std::string>* fecs = ls.fecs_of_lsp(lsp_name);
    if (fecs == nullptr) return;
    for (const std::string& fec : *fecs) {
        LabelInfo* entry = ls.ftn_entry(fec);
        if (entry == nullptr) continue;
        // One pass flips the matched entries and sums the surviving weights; the second
        // renormalises, so the share of a failed LSP goes to the remaining primaries and the
        // backup is only reached when none is left. The divisor is the *current* weight here,
        // not the configured one, which is the difference between this path and a fresh bind.
        double total = 0;
        for (NhlfeInfo& info : entry->nhlfes) {
            if (info.lsp_name == lsp_name) {
                info.weight = status == MPLSC_LSP_FAILURE ? Failed_LSP_Weight : info.original_weight;
            }
            if (info.weight >= 0) total += info.weight;
        }
        if (total <= 0) continue;
        for (NhlfeInfo& info : entry->nhlfes) {
            if (info.weight >= 0) info.weight /= total;
        }
    }
}

void lsp_mappings_reset(LabelSpaceTable& spaces, std::string_view lsp_name, std::int32_t status) {
    if (lsp_name.empty()) return;  // an orphaned NHLFE record must never be flipped by accident
    for (auto& [index, ls] : spaces.spaces()) {
        (void)index;
        // Only this LSP's own records, from the label space's index, instead of a walk over
        // every NHLFE of every space: a failure notification is network-wide, so every node pays
        // for every link or node failure anywhere (spec 22.4).
        if (const std::vector<std::int32_t>* own = ls.nhlfes_of_lsp(lsp_name)) {
            for (std::int32_t i : *own) {
                Nhlfe* n = ls.nhlfe(i);
                if (n == nullptr || !n->in_use) continue;
                n->lsp_status = (status != MPLSC_LSP_FAILURE);
            }
        }
        lsp_weight_set(ls, lsp_name, status);
    }
}

}  // namespace netlab::mpls
