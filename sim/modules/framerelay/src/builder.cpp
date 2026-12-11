#include "netlab/framerelay/builder.hpp"

#include <algorithm>
#include <string_view>

#include "netlab/framerelay/access.hpp"
#include "netlab/framerelay/fr_switch.hpp"

namespace netlab::framerelay {

using namespace netlab::process;

const std::vector<FrLinkType>& link_types() {
    static const std::vector<FrLinkType> t = {
        {"FR_DS0", kRateDs0}, {"FR_DS1", kRateT1}, {"FR_T1", kRateT1},
        {"FR_E1", kRateE1},   {"FR_E3", kRateE3},  {"FR_T3", kRateT3},
    };
    return t;
}

std::optional<double> link_rate(std::string_view name) {
    for (const FrLinkType& t : link_types()) {
        if (name == t.name) return t.rate_bps;
    }
    return std::nullopt;
}

Builder::Builder(Network& net) : net_(net) { register_models(net_); }

ObjId Builder::add_access(const std::string& node_name, const AccessConfig& cfg, std::int32_t port_count,
                          std::uint32_t partition) {
    auto node = net_.add_node(node_name, partition);
    if (!node) return kInvalidObjId;
    return attach_access(*node, "fr", cfg, port_count, partition);
}

ObjId Builder::attach_access(ObjId node, const std::string& module_name, const AccessConfig& cfg,
                             std::int32_t port_count, std::uint32_t partition) {
    if (port_count < 1) port_count = 1;
    ModuleAttrs attrs;
    attrs.process_model = std::string(kModelAccess);
    attrs.subqueues = static_cast<std::uint32_t>(port_count);
    auto mod = net_.add_module(node, module_name, ModuleKind::Queue, attrs);
    if (!mod) return kInvalidObjId;
    apply_config(net_, *mod, cfg);
    mods_[*mod] = ModuleRec{node, 1, port_count, partition};
    return *mod;
}

ObjId Builder::add_switch(const std::string& node_name, const SwitchConfig& cfg, std::uint32_t partition) {
    auto node = net_.add_node(node_name, partition);
    if (!node) return kInvalidObjId;
    return attach_switch(*node, "fr_switch", cfg, partition);
}

ObjId Builder::attach_switch(ObjId node, const std::string& module_name, const SwitchConfig& cfg,
                             std::uint32_t partition) {
    const std::int32_t ports = cfg.port_count < 1 ? 1 : cfg.port_count;
    ModuleAttrs attrs;
    attrs.process_model = std::string(kModelSwitch);
    attrs.subqueues = static_cast<std::uint32_t>(ports);
    // The switch's own threshold ladder discards well before the hard capacity is reached; the
    // capacity is set anyway so that a misconfigured ladder cannot grow a buffer without bound.
    attrs.bit_capacity = cfg.buffer_capacity_bits;
    auto mod = net_.add_module(node, module_name, ModuleKind::Queue, attrs);
    if (!mod) return kInvalidObjId;
    SwitchConfig applied = cfg;
    applied.port_count = ports;
    if (applied.port_rate_bps.empty())
        applied.port_rate_bps.assign(static_cast<std::size_t>(ports), applied.default_rate_bps);
    apply_config(net_, *mod, applied);
    mods_[*mod] = ModuleRec{node, 0, ports, partition};
    return *mod;
}

std::optional<ObjId> Builder::node_of(ObjId module) const {
    const auto it = mods_.find(module);
    if (it == mods_.end()) return std::nullopt;
    return it->second.node;
}

std::optional<std::int32_t> Builder::stream_of(ObjId module, std::int32_t port) const {
    const auto it = mods_.find(module);
    if (it == mods_.end()) return std::nullopt;
    if (port < 0 || port >= it->second.port_count) return std::nullopt;
    return port + it->second.port_offset;
}

bool Builder::link(ObjId a, std::int32_t a_port, ObjId b, std::int32_t b_port, SimTime delay) {
    const auto ia = mods_.find(a);
    const auto ib = mods_.find(b);
    if (ia == mods_.end() || ib == mods_.end()) return false;
    const auto sa = stream_of(a, a_port);
    const auto sb = stream_of(b, b_port);
    if (!sa || !sb) return false;
    if (ia->second.partition != ib->second.partition && delay.ps() <= 0) return false;
    auto s1 = net_.add_stream(a, b, StreamAttrs{*sa, *sb, delay, IntrptMethod::Scheduled});
    auto s2 = net_.add_stream(b, a, StreamAttrs{*sb, *sa, delay, IntrptMethod::Scheduled});
    return s1.has_value() && s2.has_value();
}

}  // namespace netlab::framerelay
