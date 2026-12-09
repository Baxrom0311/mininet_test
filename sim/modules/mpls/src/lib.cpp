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

std::int32_t LabelSpace::nhlfe_add(Nhlfe n) {
    const auto index = static_cast<std::int32_t>(nhlfes_.size());
    n.nhlfe_table_index = index;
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

    // With a global label space exactly one mapping is built for the whole node, with incoming
    // interface 0 (the incoming interface is irrelevant in that case); otherwise one mapping per
    // bound interface.
    std::vector<std::int32_t> ifaces;
    if (spaces.global()) {
        ifaces.push_back(0);
    } else {
        ifaces = binding.bound_ifaces;
    }
    for (std::int32_t iface : ifaces) {
        LabelSpace& ls = spaces.handle_get(iface);
        for (const FecInfo& f : binding.bound_fecs) {
            ls.bind_nhlfe_to_fec(f.fec_name, info);
            if (trunk.has_value()) {
                LabelInfo* e = ls.ftn_entry(f.fec_name);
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
    for (auto& [name, entry] : ls.ftn()) {
        (void)name;
        for (NhlfeInfo& info : entry.nhlfes) {
            if (info.lsp_name != lsp_name) continue;
            if (status == MPLSC_LSP_FAILURE) {
                info.weight = Failed_LSP_Weight;
            } else {
                info.weight = info.original_weight;
            }
        }
    }
}

void lsp_mappings_reset(LabelSpaceTable& spaces, std::string_view lsp_name, std::int32_t status) {
    for (auto& [index, ls] : spaces.spaces()) {
        (void)index;
        for (Nhlfe& n : ls.nhlfes()) {
            if (n.lsp_name != lsp_name) continue;
            n.lsp_status = (status != MPLSC_LSP_FAILURE);
        }
        lsp_weight_set(ls, lsp_name, status);
    }
}

}  // namespace netlab::mpls
