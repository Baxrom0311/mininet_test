#include "netlab/framerelay/config.hpp"

#include <string_view>

#include "netlab/process/kp.hpp"

namespace netlab::framerelay {

using namespace netlab::process;
using namespace netlab::process::kp;

namespace {

AttrValue i64(std::int64_t v) { return AttrValue{v}; }
AttrValue i64(bool v) { return AttrValue{static_cast<std::int64_t>(v ? 1 : 0)}; }

std::string get_str(ObjId obj, std::string_view name, std::string fallback = {}) {
    auto v = op_ima_obj_attr_get_str(obj, name);
    if (!v) return fallback;
    return *v;
}
std::int64_t get_int(ObjId obj, std::string_view name, std::int64_t fallback = 0) {
    std::int64_t v = fallback;
    if (!op_ima_obj_attr_get(obj, name, v)) return fallback;
    return v;
}
double get_dbl(ObjId obj, std::string_view name, double fallback = 0) {
    double v = fallback;
    if (!op_ima_obj_attr_get(obj, name, v)) return fallback;
    return v;
}
std::vector<ObjId> rows_of(ObjId owner, std::string_view compound) {
    std::vector<ObjId> out;
    auto id = op_ima_obj_attr_get_objid(owner, compound);
    if (!id) return out;
    const int n = op_topo_child_count(*id, OPC_OBJTYPE_GENERIC).value_or(0);
    for (int k = 0; k < n; ++k) {
        if (auto c = op_topo_child(*id, OPC_OBJTYPE_GENERIC, k)) out.push_back(*c);
    }
    return out;
}

constexpr std::string_view kPortTable = "Port Configuration";
constexpr std::string_view kSwitchTable = "PVC Switching Table";
constexpr std::string_view kPvcTable = "PVC Connection Information";

}  // namespace

std::vector<std::string> CongestionThresholds::problems() const {
    std::vector<std::string> p;
    auto fraction = [&p](const char* what, double v) {
        if (!(v >= 0.0 && v <= 1.0)) p.emplace_back(std::string(what) + " is not a fraction of the buffer capacity");
    };
    fraction("Enable congestion status", enable_congestion);
    fraction("Start discarding DE frames", start_discarding_de);
    fraction("Start discarding all frames", start_discarding_all);
    fraction("Stop discarding all frames", stop_discarding_all);
    fraction("Stop discarding DE frames", stop_discarding_de);
    fraction("Disable congestion status", disable_congestion);
    if (!(disable_congestion <= enable_congestion))
        p.emplace_back("Disable congestion status is above Enable congestion status");
    if (!(enable_congestion <= start_discarding_de))
        p.emplace_back("Enable congestion status is above Start discarding DE frames");
    if (!(start_discarding_de <= start_discarding_all))
        p.emplace_back("Start discarding DE frames is above Start discarding all frames");
    if (!(stop_discarding_de <= stop_discarding_all))
        p.emplace_back("Stop discarding DE frames is above Stop discarding all frames");
    if (!(stop_discarding_de <= start_discarding_de))
        p.emplace_back("Stop discarding DE frames is above Start discarding DE frames");
    if (!(stop_discarding_all <= start_discarding_all))
        p.emplace_back("Stop discarding all frames is above Start discarding all frames");
    return p;
}

// ---- the switch --------------------------------------------------------------------------------

void apply_config(Network& net, ObjId switch_module, const SwitchConfig& cfg) {
    net.set_attr(switch_module, "Port Count", i64(static_cast<std::int64_t>(cfg.port_count)));
    net.set_attr(switch_module, "Buffer Capacity (for each subqueue)",
                 i64(static_cast<std::int64_t>(cfg.buffer_capacity_bits)));
    net.set_attr(switch_module, "Network action on DE bit", i64(cfg.network_action_on_de));
    net.set_attr(switch_module, "Enable congestion status", AttrValue{cfg.thresholds.enable_congestion});
    net.set_attr(switch_module, "Start discarding DE frames", AttrValue{cfg.thresholds.start_discarding_de});
    net.set_attr(switch_module, "Start discarding all frames", AttrValue{cfg.thresholds.start_discarding_all});
    net.set_attr(switch_module, "Stop discarding all frames", AttrValue{cfg.thresholds.stop_discarding_all});
    net.set_attr(switch_module, "Stop discarding DE frames", AttrValue{cfg.thresholds.stop_discarding_de});
    net.set_attr(switch_module, "Disable congestion status", AttrValue{cfg.thresholds.disable_congestion});
    net.set_attr(switch_module, "default data rate", AttrValue{cfg.default_rate_bps});
    net.set_attr(switch_module, "cloud statistics", i64(cfg.cloud_statistics));

    if (auto pt = net.add_compound(switch_module, std::string(kPortTable))) {
        for (std::size_t k = 0; k < cfg.port_rate_bps.size(); ++k) {
            if (auto row = net.add_row(*pt)) {
                net.set_attr(*row, "Port Number", i64(static_cast<std::int64_t>(k)));
                net.set_attr(*row, "data rate", AttrValue{cfg.port_rate_bps[k]});
            }
        }
    }
    if (auto st = net.add_compound(switch_module, std::string(kSwitchTable))) {
        for (const SwitchRowConfig& r : cfg.table) {
            if (auto row = net.add_row(*st)) {
                net.set_attr(*row, "Incoming Port", i64(static_cast<std::int64_t>(r.in_port)));
                net.set_attr(*row, "Incoming DLCI", i64(static_cast<std::int64_t>(r.in_dlci)));
                net.set_attr(*row, "Outgoing Port", i64(static_cast<std::int64_t>(r.out_port)));
                net.set_attr(*row, "Outgoing DLCI", i64(static_cast<std::int64_t>(r.out_dlci)));
            }
        }
    }
}

SwitchConfig read_switch_config(ObjId switch_module) {
    SwitchConfig cfg;
    cfg.port_count = static_cast<std::int32_t>(get_int(switch_module, "Port Count", 2));
    cfg.buffer_capacity_bits =
        static_cast<std::uint64_t>(get_int(switch_module, "Buffer Capacity (for each subqueue)",
                                           static_cast<std::int64_t>(kDefaultBufferCapacityBits)));
    cfg.network_action_on_de = get_int(switch_module, "Network action on DE bit", 1) != 0;
    cfg.thresholds.enable_congestion = get_dbl(switch_module, "Enable congestion status", kDefaultEnableCongestion);
    cfg.thresholds.start_discarding_de = get_dbl(switch_module, "Start discarding DE frames", kDefaultStartDiscardingDe);
    cfg.thresholds.start_discarding_all =
        get_dbl(switch_module, "Start discarding all frames", kDefaultStartDiscardingAll);
    cfg.thresholds.stop_discarding_all = get_dbl(switch_module, "Stop discarding all frames", kDefaultStopDiscardingAll);
    cfg.thresholds.stop_discarding_de = get_dbl(switch_module, "Stop discarding DE frames", kDefaultStopDiscardingDe);
    cfg.thresholds.disable_congestion = get_dbl(switch_module, "Disable congestion status", kDefaultDisableCongestion);
    cfg.default_rate_bps = get_dbl(switch_module, "default data rate", kRateT1);
    cfg.cloud_statistics = get_int(switch_module, "cloud statistics", 1) != 0;

    cfg.port_rate_bps.assign(static_cast<std::size_t>(cfg.port_count > 0 ? cfg.port_count : 0),
                             cfg.default_rate_bps);
    for (ObjId row : rows_of(switch_module, kPortTable)) {
        const auto port = static_cast<std::size_t>(get_int(row, "Port Number", -1));
        const double rate = get_dbl(row, "data rate", cfg.default_rate_bps);
        if (port < cfg.port_rate_bps.size()) cfg.port_rate_bps[port] = rate;
    }
    for (ObjId row : rows_of(switch_module, kSwitchTable)) {
        SwitchRowConfig r;
        r.in_port = static_cast<std::int32_t>(get_int(row, "Incoming Port", 0));
        r.in_dlci = static_cast<std::int32_t>(get_int(row, "Incoming DLCI", kDlciAutoAssign));
        r.out_port = static_cast<std::int32_t>(get_int(row, "Outgoing Port", 0));
        r.out_dlci = static_cast<std::int32_t>(get_int(row, "Outgoing DLCI", kDlciAutoAssign));
        cfg.table.push_back(r);
    }
    return cfg;
}

// ---- the access module -------------------------------------------------------------------------

void apply_config(Network& net, ObjId access_module, const AccessConfig& cfg) {
    net.set_attr(access_module, "default data rate", AttrValue{cfg.default_rate_bps});
    net.set_attr(access_module, "Maximum Frame Size", i64(static_cast<std::int64_t>(cfg.max_frame_octets)));
    net.set_attr(access_module, "SNAP Encapsulation", i64(cfg.snap_encapsulation));
    net.set_attr(access_module, "PVC Statistic Limit", i64(static_cast<std::int64_t>(cfg.pvc_statistic_limit)));
    if (auto pt = net.add_compound(access_module, std::string(kPortTable))) {
        for (std::size_t k = 0; k < cfg.port_rate_bps.size(); ++k) {
            if (auto row = net.add_row(*pt)) {
                net.set_attr(*row, "Port Number", i64(static_cast<std::int64_t>(k)));
                net.set_attr(*row, "data rate", AttrValue{cfg.port_rate_bps[k]});
            }
        }
    }
    if (auto ct = net.add_compound(access_module, std::string(kPvcTable))) {
        for (const AccessPvc& p : cfg.pvcs) {
            if (auto row = net.add_row(*ct)) {
                net.set_attr(*row, "Name", AttrValue{p.name});
                net.set_attr(*row, "DLC Identifier", i64(static_cast<std::int64_t>(p.dlci)));
                net.set_attr(*row, "Port Number", i64(static_cast<std::int64_t>(p.port)));
                net.set_attr(*row, "CIR", AttrValue{p.rate.cir_bps});
                net.set_attr(*row, "Bc", AttrValue{p.rate.bc_bits});
                net.set_attr(*row, "Be", AttrValue{p.rate.be_bits});
                net.set_attr(*row, "Traffic Shaping", i64(p.traffic_shaping));
                net.set_attr(*row, "VC Queue Size", i64(static_cast<std::int64_t>(p.shaping_queue_frames)));
                net.set_attr(*row, "Byte Increment", i64(p.byte_increment));
                net.set_attr(*row, "Limit", i64(p.traffic_limit));
            }
        }
    }
}

AccessConfig read_access_config(ObjId access_module) {
    AccessConfig cfg;
    cfg.default_rate_bps = get_dbl(access_module, "default data rate", kRateT1);
    cfg.max_frame_octets = static_cast<std::uint32_t>(get_int(access_module, "Maximum Frame Size", kDefaultMaxFrameOctets));
    cfg.snap_encapsulation = get_int(access_module, "SNAP Encapsulation", 0) != 0;
    cfg.pvc_statistic_limit = static_cast<std::int32_t>(get_int(access_module, "PVC Statistic Limit", kDefaultPvcStatisticLimit));
    for (ObjId row : rows_of(access_module, kPvcTable)) {
        AccessPvc p;
        p.name = get_str(row, "Name");
        p.dlci = static_cast<std::int32_t>(get_int(row, "DLC Identifier", kDlciAutoAssign));
        p.port = static_cast<std::int32_t>(get_int(row, "Port Number", 0));
        p.rate.cir_bps = get_dbl(row, "CIR", 0);
        p.rate.bc_bits = get_dbl(row, "Bc", 0);
        p.rate.be_bits = get_dbl(row, "Be", 0);
        p.traffic_shaping = get_int(row, "Traffic Shaping", 0) != 0;
        p.shaping_queue_frames = static_cast<std::uint32_t>(get_int(row, "VC Queue Size", 0));
        p.byte_increment = get_int(row, "Byte Increment", -1);
        p.traffic_limit = get_int(row, "Limit", -1);
        cfg.pvcs.push_back(p);
    }
    std::int32_t ports = 1;
    for (const AccessPvc& p : cfg.pvcs) ports = p.port + 1 > ports ? p.port + 1 : ports;
    cfg.port_rate_bps.assign(static_cast<std::size_t>(ports), cfg.default_rate_bps);
    for (ObjId row : rows_of(access_module, kPortTable)) {
        const auto port = static_cast<std::size_t>(get_int(row, "Port Number", -1));
        const double rate = get_dbl(row, "data rate", cfg.default_rate_bps);
        if (port < cfg.port_rate_bps.size()) cfg.port_rate_bps[port] = rate;
    }
    return cfg;
}

}  // namespace netlab::framerelay
