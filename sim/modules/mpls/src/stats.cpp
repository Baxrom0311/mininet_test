#include "netlab/mpls/stats.hpp"

#include <algorithm>

#include "netlab/process/kp.hpp"

namespace netlab::mpls {

LspStatHandles& LspStatTable::ensure(process::ObjId lsp_objid, const Registrar& reg) {
    auto it = m_.find(lsp_objid);
    if (it != m_.end() && it->second.registered) return it->second;
    if (it == m_.end()) it = m_.emplace(lsp_objid, LspStatHandles{}).first;
    LspStatHandles& h = it->second;
    // The six handles the label-information-base layer registers together.
    const std::array<std::pair<std::string_view, process::Stathandle*>, 6> six{{
        {stat::lsp_traffic_in_bits, &h.traffic_in_bits},
        {stat::lsp_traffic_in_pkts, &h.traffic_in_pkts},
        {stat::lsp_traffic_out_bits, &h.traffic_out_bits},
        {stat::lsp_traffic_out_pkts, &h.traffic_out_pkts},
        {stat::lsp_delay, &h.delay},
        {stat::lsp_utilization, &h.utilization},
    }};
    for (const auto& [name, slot] : six) {
        if (reg) *slot = reg(lsp_objid, name);
        if (std::find(names_.begin(), names_.end(), name) == names_.end()) names_.emplace_back(name);
    }
    // The LSP manager registers the recovery time, the LDP manager the reroute time.
    if (reg) h.recovery_time = reg(lsp_objid, stat::lsp_recovery_time);
    if (std::find(names_.begin(), names_.end(), stat::lsp_recovery_time) == names_.end())
        names_.emplace_back(stat::lsp_recovery_time);
    if (reg) h.reroute_time = reg(lsp_objid, stat::lsp_reroute_time);
    if (std::find(names_.begin(), names_.end(), stat::lsp_reroute_time) == names_.end())
        names_.emplace_back(stat::lsp_reroute_time);
    h.registered = true;
    return h;
}

void LspStatTable::ensure_setup_time(process::ObjId lsp_objid, const Registrar& reg) {
    LspStatHandles& h = m_.try_emplace(lsp_objid).first->second;
    if (h.setup_time.valid()) return;
    if (reg) h.setup_time = reg(lsp_objid, stat::lsp_setup_time);
    if (std::find(names_.begin(), names_.end(), stat::lsp_setup_time) == names_.end())
        names_.emplace_back(stat::lsp_setup_time);
}

LspStatHandles* LspStatTable::find(process::ObjId lsp_objid) {
    auto it = m_.find(lsp_objid);
    return it == m_.end() ? nullptr : &it->second;
}

std::vector<std::string> LspStatTable::registered_names() const { return names_; }

LspStatTable::Registrar LspStatTable::kp_object_registrar() {
    return [](process::ObjId obj, std::string_view name) {
        auto h = process::kp::op_stat_obj_reg(obj, name, process::kp::OPC_STAT_INDEX_NONE,
                                              process::kp::OPC_STAT_LOCAL);
        return h ? *h : process::Stathandle{};
    };
}

}  // namespace netlab::mpls
