#include "netlab/mpls/path.hpp"

#include <format>

namespace netlab::mpls {

std::optional<std::size_t> PathObject::hop_index_of(std::string_view node) const {
    for (std::size_t i = 0; i < hops.size(); ++i) {
        if (hops[i].node_name == node) return i;
    }
    return std::nullopt;
}

process::ObjId PathList::add(PathObject p) {
    const auto id = static_cast<process::ObjId>(paths_.size());
    p.objid = id;
    by_name_[p.lsp_name] = paths_.size();
    paths_.push_back(std::move(p));
    return id;
}

PathObject* PathList::by_objid(process::ObjId id) {
    if (id >= paths_.size()) return nullptr;
    return &paths_[id];
}

const PathObject* PathList::by_objid(process::ObjId id) const {
    if (id >= paths_.size()) return nullptr;
    return &paths_[id];
}

PathObject* PathList::by_name(std::string_view name) {
    auto it = by_name_.find(name);
    return it == by_name_.end() ? nullptr : &paths_[it->second];
}

const PathObject* PathList::by_name(std::string_view name) const {
    auto it = by_name_.find(name);
    return it == by_name_.end() ? nullptr : &paths_[it->second];
}

std::vector<process::ObjId> PathList::associated_with(std::string_view node) const {
    std::vector<process::ObjId> out;
    for (const PathObject& p : paths_) {
        if (p.hop_index_of(node).has_value()) out.push_back(p.objid);
    }
    return out;
}

std::size_t PathList::count_starting_at(std::string_view node) const {
    std::size_t n = 0;
    for (const PathObject& p : paths_) {
        if (p.starts_at(node)) ++n;
    }
    return n;
}

bool PathList::any_dynamic() const {
    for (const PathObject& p : paths_) {
        if (MPLS_IS_DYNAMIC_LSP(p.attrs.lsp_type)) return true;
    }
    return false;
}

std::int32_t label_from_lsp_hop_get(const PathObject& lsp, std::string_view node) {
    for (const StaticHopInfo& h : lsp.hops) {
        if (h.node_name != node) continue;
        if (h.recorded_in_label != MPLSC_Label_Invalid) return h.recorded_in_label;
        if (h.label_in != MPLSC_Label_Invalid) return h.label_in;
        break;
    }
    // Not in the hop list, or the hop recorded nothing: the null label, which is the value the
    // reference model's result variable keeps when the walk finds no match (spec 22.3).
    return MPLSC_NULL_LABEL;
}

ResourceClasses::ResourceClasses() {
    for (std::int32_t bit = 0; bit < 32; ++bit) m_[std::format("Resource_Class_{}", bit)] = bit;
}

void ResourceClasses::set(std::string name, std::int32_t bit) { m_[std::move(name)] = bit; }

std::int32_t ResourceClasses::bit_num_get(std::string_view name) const {
    auto it = m_.find(name);
    return it == m_.end() ? -1 : it->second;
}

std::uint32_t ResourceClasses::bit_string_get(std::string_view csv) const {
    std::uint32_t mask = 0;
    std::size_t pos = 0;
    while (pos <= csv.size()) {
        const std::size_t comma = csv.find(',', pos);
        std::string_view token = csv.substr(pos, comma == std::string_view::npos ? csv.size() - pos : comma - pos);
        while (!token.empty() && (token.front() == ' ' || token.front() == '\t')) token.remove_prefix(1);
        while (!token.empty() && (token.back() == ' ' || token.back() == '\t')) token.remove_suffix(1);
        if (!token.empty()) {
            const std::int32_t bit = bit_num_get(token);
            if (bit >= 0 && bit < 32) mask |= (1u << static_cast<unsigned>(bit));
        }
        if (comma == std::string_view::npos) break;
        pos = comma + 1;
    }
    return mask;
}

bool rc_constraint_conformance_check(std::uint32_t intf_rc, std::uint32_t include_rc, std::uint32_t exclude_rc) {
    if ((intf_rc & exclude_rc) != 0) return false;
    if (include_rc == 0) return true;
    return (intf_rc & include_rc) != 0;
}

SignallingChoice signalling_protocol_invoke(const PathList& paths, std::int32_t scenario_protocol, bool is_gateway) {
    SignallingChoice c;
    if (!paths.any_dynamic()) return c;
    c.any_dynamic = true;
    for (const PathObject& p : paths.all()) {
        if (!MPLS_IS_DYNAMIC_LSP(p.attrs.lsp_type)) continue;
        if (scenario_protocol == MPLSC_LSP_SIGNALING_PROTOCOL_RSVP) {
            // RSVP-TE is only started on a gateway (a router); a workstation never starts it.
            if (is_gateway) c.start_rsvp = true;
        } else {
            c.start_cr_ldp = true;
        }
        break;  // only the first dynamic LSP is examined, so the decision is made once per node
    }
    return c;
}

}  // namespace netlab::mpls
