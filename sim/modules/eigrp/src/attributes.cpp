// The `EIGRP Parameters` attribute tree of sim/docs/spec-eigrp.md section 16.1: a writer, so a
// test or a scenario builder can configure a node, and a reader, which is all the process model
// ever does. Every default here is the attribute's own.
//
// Two layout differences from the reference, for the same reason the ip module has them
// (ip spec 20.32): a per-AS sub-table (`Hello Interval` and friends) is a column of the
// interface row rather than a nested compound -- one value for every AS of the interface, or a
// string of "<as>:<value>" rows -- and the metric inputs an
// interface contributes (`delay`, `bandwidth`, `load`, `reliability`) are columns of the row
// instead of being read out of IP's own user-metric record, which a process cannot reach.
#include <format>

#include "netlab/eigrp/processes.hpp"

namespace netlab::eigrp {

using namespace netlab::process;
using namespace netlab::process::kp;

namespace {

std::int64_t to_i(bool b) { return b ? 1 : 0; }

std::string get_str(ObjId obj, std::string_view name, std::string fallback = {}) {
    auto v = op_ima_obj_attr_get_str(obj, name);
    return v ? *v : fallback;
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

// A list of integers as a space-separated string, which is how the compact columns of this tree
// carry the `AS(es)` list and the per-prefix weights.
std::string join_ints(const std::vector<std::int32_t>& v) {
    std::string out;
    for (const std::int32_t i : v) {
        if (!out.empty()) out += " ";
        out += std::to_string(i);
    }
    return out;
}
std::vector<std::int32_t> split_ints(const std::string& s) {
    std::vector<std::int32_t> out;
    for (const std::string& tok : op_prg_str_decomp(s)) {
        try {
            out.push_back(static_cast<std::int32_t>(std::stol(tok)));
        } catch (...) {  // NOLINT: a malformed column is simply ignored, as the reference does
            continue;
        }
    }
    return out;
}

// A per-AS column: either one value for every AS of this interface, or "<as>:<value>" rows
// separated by spaces, which is how the flattened interface row carries the per-AS tables of
// spec 16.2.
template <class T>
std::string as_rows_text(const std::vector<std::pair<std::int32_t, T>>& rows) {
    std::string out;
    for (const auto& [as, value] : rows) {
        if (!out.empty()) out += " ";
        out += std::format("{}:{}", as, static_cast<double>(value));
    }
    return out;
}
std::vector<std::pair<std::int32_t, double>> as_rows_parse(const std::string& s) {
    std::vector<std::pair<std::int32_t, double>> out;
    for (const std::string& tok : op_prg_str_decomp(s)) {
        const auto colon = tok.find(':');
        if (colon == std::string::npos) continue;
        try {
            out.emplace_back(static_cast<std::int32_t>(std::stol(tok.substr(0, colon))),
                             std::stod(tok.substr(colon + 1)));
        } catch (...) {  // NOLINT: a malformed column is simply ignored, as the reference does
            continue;
        }
    }
    return out;
}

std::string offsets_text(const OffsetTable& t) {
    // "<access list>:<in|out>:<offset>" per row, rows separated by commas.
    std::string out;
    for (const MetricOffset& o : t.offsets) {
        if (!out.empty()) out += ",";
        out += std::format("{}:{}:{}", o.access_list, o.direction == MetricOffsetDir::In ? "in" : "out",
                           o.offset);
    }
    return out;
}
OffsetTable offsets_parse(const std::string& s) {
    OffsetTable t;
    std::size_t pos = 0;
    while (pos <= s.size() && !s.empty()) {
        const std::size_t comma = s.find(',', pos);
        const std::string row = s.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
        pos = comma == std::string::npos ? s.size() + 1 : comma + 1;
        if (row.empty()) continue;
        const std::size_t c1 = row.find(':');
        const std::size_t c2 = c1 == std::string::npos ? std::string::npos : row.find(':', c1 + 1);
        if (c1 == std::string::npos || c2 == std::string::npos) continue;
        MetricOffset o;
        o.access_list = row.substr(0, c1);
        o.direction = row.substr(c1 + 1, c2 - c1 - 1) == "out" ? MetricOffsetDir::Out : MetricOffsetDir::In;
        try {
            o.offset = std::stod(row.substr(c2 + 1));
        } catch (...) {  // NOLINT
            continue;
        }
        t.offsets.push_back(o);
    }
    return t;
}

void write_optional(Network& net, ObjId row, std::string_view name, const std::optional<double>& v) {
    net.set_attr(row, name, v.has_value() ? AttrValue{*v} : AttrValue{std::string("Not Configured")});
}
std::optional<double> read_optional(ObjId row, std::string_view name) {
    auto v = op_ima_obj_attr_get(row, name);
    if (!v) return std::nullopt;
    if (const auto* d = std::get_if<double>(&*v)) return *d;
    if (const auto* i = std::get_if<std::int64_t>(&*v)) return static_cast<double>(*i);
    return std::nullopt;  // "Not Configured"
}

}  // namespace

void apply_config(Network& net, ObjId eigrp_module, const NodeConfig& cfg) {
    net.set_sim_attr(sim_attr::sim_efficiency,
                     AttrValue{static_cast<std::int64_t>(cfg.sim_efficiency == SimEffMode::Enabled ? 1 : 0)});
    net.set_sim_attr(sim_attr::stop_time, AttrValue{cfg.stop_time});
    net.set_sim_attr(sim_attr::metric_file, AttrValue{cfg.metric_file});
    net.set_sim_attr(sim_attr::conf_log_limit, AttrValue{static_cast<std::int64_t>(cfg.conf_log_limit)});
    net.set_sim_attr(sim_attr::protocol_log_limit,
                     AttrValue{static_cast<std::int64_t>(cfg.protocol_log_limit)});
    net.set_sim_attr(sim_attr::results_log_limit, AttrValue{static_cast<std::int64_t>(cfg.results_log_limit)});
    net.set_sim_attr(sim_attr::low_level_log_limit,
                     AttrValue{static_cast<std::int64_t>(cfg.low_level_log_limit)});
    net.set_sim_attr(sim_attr::export_import, AttrValue{cfg.export_import});
    // The deviation switches are module attributes, so one node can be run in reference mode and
    // another in the corrected mode within the same scenario.
    const Deviations& dv = cfg.deviations;
    net.set_attr(eigrp_module, "opnet k5 formula", AttrValue{to_i(dv.opnet_k5_formula)});
    net.set_attr(eigrp_module, "opnet all zero k test", AttrValue{to_i(dv.opnet_all_zero_k_test)});
    net.set_attr(eigrp_module, "opnet tie feasibility", AttrValue{to_i(dv.opnet_tie_feasibility)});
    net.set_attr(eigrp_module, "sort after update", AttrValue{to_i(dv.sort_after_update)});
    net.set_attr(eigrp_module, "withdraw fib on active", AttrValue{to_i(dv.withdraw_fib_on_active)});
    net.set_attr(eigrp_module, "query excludes sender only", AttrValue{to_i(dv.query_excludes_sender_only)});
    net.set_attr(eigrp_module, "opnet keep successor count",
                 AttrValue{to_i(dv.opnet_keep_successor_count_on_dual_complete)});
    net.set_attr(eigrp_module, "opnet stale query neighbor", AttrValue{to_i(dv.opnet_stale_query_neighbor)});
    net.set_attr(eigrp_module, "sia timer", AttrValue{to_i(dv.sia_timer)});
    net.set_attr(eigrp_module, "active time seconds", AttrValue{dv.active_time});
    net.set_attr(eigrp_module, "split horizon all paths", AttrValue{to_i(dv.split_horizon_all_paths)});
    net.set_attr(eigrp_module, "opnet module wide auto summary",
                 AttrValue{to_i(dv.opnet_module_wide_auto_summary)});
    net.set_attr(eigrp_module, "opnet head insert redistributed",
                 AttrValue{to_i(dv.opnet_head_insert_redistributed)});
    net.set_attr(eigrp_module, "rfc external tlv", AttrValue{to_i(dv.rfc_external_tlv)});
    net.set_attr(eigrp_module, "opnet redist reliability 255",
                 AttrValue{to_i(dv.opnet_redist_reliability_255)});
    net.set_attr(eigrp_module, "opnet recovery metric zero", AttrValue{to_i(dv.opnet_recovery_metric_zero)});
    net.set_attr(eigrp_module, "reliable transport", AttrValue{to_i(dv.reliable_transport)});
    net.set_attr(eigrp_module, "rtp retransmit timeout", AttrValue{dv.rtp_retransmit_timeout});
    net.set_attr(eigrp_module, "rtp max retries", AttrValue{static_cast<std::int64_t>(dv.rtp_max_retries)});
    net.set_attr(eigrp_module, "stub routing", AttrValue{to_i(dv.stub_routing)});
    net.set_attr(eigrp_module, "opnet summary ext data", AttrValue{to_i(dv.opnet_summary_ext_data)});
    net.set_attr(eigrp_module, "opnet summary replace no upward",
                 AttrValue{to_i(dv.opnet_summary_replace_no_upward)});
    net.set_attr(eigrp_module, "opnet recovery head insert",
                 AttrValue{to_i(dv.opnet_recovery_head_insert)});

    auto params = net.add_compound(eigrp_module, std::string(attr::parameters));
    if (!params) return;
    auto processes = net.add_compound(*params, std::string(attr::process_parameters));
    if (!processes) return;
    for (const AsConfig& as : cfg.processes) {
        auto row = net.add_row(*processes);
        if (!row) continue;
        net.set_attr(*row, attr::process_id, AttrValue{static_cast<std::int64_t>(as.process_id)});
        net.set_attr(*row, attr::address_family, AttrValue{as.address_family});
        net.set_attr(*row, attr::vrf_name, AttrValue{as.vrf_name});
        net.set_attr(*row, attr::router_id, AttrValue{as.router_id_text});
        net.set_attr(*row, attr::start_time, AttrValue{as.start_time_dist});
        net.set_attr(*row, attr::autonomous_system, AttrValue{static_cast<std::int64_t>(as.as_id)});
        net.set_attr(*row, attr::auto_summary, AttrValue{to_i(as.auto_summary)});
        net.set_attr(*row, attr::variance, AttrValue{static_cast<std::int64_t>(as.variance)});
        net.set_attr(*row, attr::traffic_share,
                     AttrValue{std::string(as.traffic_share == TrafficShare::Balanced ? "Balanced"
                                                                                      : "Minimum")});
        net.set_attr(*row, attr::admin_weight_internal,
                     AttrValue{static_cast<std::int64_t>(as.admin_internal)});
        net.set_attr(*row, attr::admin_weight_external,
                     AttrValue{static_cast<std::int64_t>(as.admin_external)});
        net.set_attr(*row, attr::k1, AttrValue{as.k.k1});
        net.set_attr(*row, attr::k2, AttrValue{as.k.k2});
        net.set_attr(*row, attr::k3, AttrValue{as.k.k3});
        net.set_attr(*row, attr::k4, AttrValue{as.k.k4});
        net.set_attr(*row, attr::k5, AttrValue{as.k.k5});
        net.set_attr(*row, attr::offset_lists, AttrValue{offsets_text(as.offsets)});
        net.set_attr(*row, attr::route_filters, AttrValue{as.filter_in + "/" + as.filter_out});
        // Inert attributes, stored so a configuration round-trips (19.24, 19.25).
        net.set_attr(*row, attr::active_time, AttrValue{as.active_time});
        net.set_attr(*row, attr::multipath_routes_threshold, AttrValue{as.multipath_routes_threshold});
        net.set_attr(*row, attr::holddown, AttrValue{as.holddown});
        net.set_attr(*row, attr::default_information, AttrValue{as.default_information});
        net.set_attr(*row, attr::stub, AttrValue{static_cast<std::int64_t>(as.stub_flags)});
        net.set_attr(*row, "Stub Enabled", AttrValue{to_i(as.stub)});
        std::string passive;
        for (const std::string& p : as.passive_interfaces) {
            if (!passive.empty()) passive += " ";
            passive += p;
        }
        net.set_attr(*row, attr::passive_interfaces, AttrValue{passive});
        // Named filters.
        if (auto filters = net.add_compound(*row, "Filters")) {
            for (const RouteFilter& f : as.filters) {
                if (auto frow = net.add_row(*filters)) {
                    net.set_attr(*frow, attr::name, AttrValue{f.name});
                    net.set_attr(*frow, "Implicit Permit", AttrValue{to_i(f.implicit_permit)});
                    std::string rules;
                    for (const RouteFilterRule& r : f.rules) {
                        if (!rules.empty()) rules += " ";
                        rules += std::format("{}{}{}", r.permit ? "" : "!", r.exact ? "=" : "",
                                             r.prefix.to_string());
                    }
                    net.set_attr(*frow, "Rules", AttrValue{rules});
                }
            }
        }
        // Redistribution (spec 12.5).
        if (auto redist = net.add_compound(*row, std::string(attr::redistribution))) {
            net.set_attr(*redist, attr::redistribution, AttrValue{to_i(as.redist.enabled)});
            if (auto dm = net.add_row(*redist)) {
                net.set_attr(*dm, attr::name, AttrValue{std::string(attr::default_metric)});
                write_optional(net, *dm, attr::bandwidth, as.redist.def_bandwidth);
                write_optional(net, *dm, attr::delay, as.redist.def_delay);
                write_optional(net, *dm, attr::reliability, as.redist.def_reliability);
                write_optional(net, *dm, attr::load, as.redist.def_load);
                write_optional(net, *dm, attr::mtu, as.redist.def_mtu);
            }
            for (const RedistSource& s : as.redist.sources) {
                auto srow = net.add_row(*redist);
                if (!srow) continue;
                net.set_attr(*srow, attr::name, AttrValue{s.protocol});
                net.set_attr(*srow, attr::redistribution, AttrValue{to_i(s.enabled)});
                net.set_attr(*srow, attr::process_tag, AttrValue{s.process_tag});
                net.set_attr(*srow, attr::as_number, AttrValue{static_cast<std::int64_t>(s.as_number)});
                net.set_attr(*srow, attr::redistribution_type, AttrValue{s.redistribution_type});
                net.set_attr(*srow, attr::route_map, AttrValue{s.route_map});
                net.set_attr(*srow, attr::route_filter, AttrValue{s.route_filter});
                write_optional(net, *srow, attr::bandwidth, s.bandwidth);
                write_optional(net, *srow, attr::delay, s.delay);
                write_optional(net, *srow, attr::reliability, s.reliability);
                write_optional(net, *srow, attr::load, s.load);
                write_optional(net, *srow, attr::mtu, s.mtu);
            }
        }
    }
    auto ii = net.add_compound(*params, std::string(attr::interface_information));
    if (!ii) return;
    for (const IfaceConfig& f : cfg.interfaces) {
        auto row = net.add_row(*ii);
        if (!row) continue;
        net.set_attr(*row, attr::name, AttrValue{f.name});
        net.set_attr(*row, attr::status, AttrValue{std::string(f.runs_eigrp ? "Enabled" : "Disabled")});
        // A per-AS table is written as a string of "<as>:<value>" rows; a single value means it
        // applies to every AS of this interface (spec 16.2, and the layout note above).
        if (f.hello_interval_rows.empty()) {
            net.set_attr(*row, attr::hello_interval, AttrValue{f.hello_interval});
        } else {
            net.set_attr(*row, attr::hello_interval, AttrValue{as_rows_text(f.hello_interval_rows)});
        }
        if (f.hold_time_rows.empty()) {
            net.set_attr(*row, attr::hold_time, AttrValue{f.hold_time});
        } else {
            net.set_attr(*row, attr::hold_time, AttrValue{as_rows_text(f.hold_time_rows)});
        }
        if (f.split_horizon_rows.empty()) {
            net.set_attr(*row, attr::split_horizon, AttrValue{to_i(f.split_horizon)});
        } else {
            net.set_attr(*row, attr::split_horizon, AttrValue{as_rows_text(f.split_horizon_rows)});
        }
        net.set_attr(*row, attr::bandwidth_percent, AttrValue{f.bandwidth_percent});
        net.set_attr(*row, attr::next_hop_self, AttrValue{to_i(f.next_hop_self)});
        net.set_attr(*row, attr::ases, AttrValue{join_ints(f.ases)});
        net.set_attr(*row, "Passive", AttrValue{to_i(f.passive)});
        net.set_attr(*row, "Send Filter", AttrValue{f.send_filter});
        net.set_attr(*row, "Receive Filter", AttrValue{f.receive_filter});
        net.set_attr(*row, attr::offset_lists, AttrValue{offsets_text(f.offsets)});
        net.set_attr(*row, attr::delay, AttrValue{f.user_delay});
        net.set_attr(*row, attr::bandwidth, AttrValue{f.user_bandwidth});
        net.set_attr(*row, attr::load, AttrValue{f.user_load});
        net.set_attr(*row, attr::reliability, AttrValue{f.user_reliability});
        net.set_attr(*row, attr::authentication, AttrValue{to_i(f.authentication_enabled)});
        net.set_attr(*row, attr::mode, AttrValue{f.authentication_mode});
        net.set_attr(*row, attr::key_chain, AttrValue{f.authentication_key_chain});
        if (auto sa = net.add_compound(*row, std::string(attr::summary_addresses))) {
            for (const SummaryAddressRow& s : f.summary_addresses) {
                if (auto srow = net.add_row(*sa)) {
                    net.set_attr(*srow, attr::as, AttrValue{static_cast<std::int64_t>(s.as)});
                    net.set_attr(*srow, attr::address, AttrValue{s.prefix.network().to_string()});
                    net.set_attr(*srow, attr::mask, AttrValue{s.prefix.mask().to_string()});
                }
            }
        }
    }
}

NodeConfig read_config(ObjId eigrp_module) {
    NodeConfig cfg;
    if (auto v = op_ima_sim_attr_get_int32(sim_attr::sim_efficiency)) {
        cfg.sim_efficiency = *v == 0 ? SimEffMode::Disabled : SimEffMode::Enabled;
    }
    cfg.stop_time = op_ima_sim_attr_get_dbl(sim_attr::stop_time).value_or(kDefaultStopTime);
    cfg.metric_file =
        op_ima_sim_attr_get_str(sim_attr::metric_file).value_or(std::string(sim_attr::default_metric_file));
    cfg.conf_log_limit = op_ima_sim_attr_get_int32(sim_attr::conf_log_limit).value_or(kDefaultConfLogLimit);
    cfg.protocol_log_limit =
        op_ima_sim_attr_get_int32(sim_attr::protocol_log_limit).value_or(kDefaultProtocolLogLimit);
    cfg.results_log_limit =
        op_ima_sim_attr_get_int32(sim_attr::results_log_limit).value_or(kDefaultResultsLogLimit);
    cfg.low_level_log_limit =
        op_ima_sim_attr_get_int32(sim_attr::low_level_log_limit).value_or(kDefaultLowLevelLogLimit);
    cfg.export_import = op_ima_sim_attr_get_str(sim_attr::export_import).value_or(std::string("None"));

    Deviations& dv = cfg.deviations;
    auto flag = [&](std::string_view name, bool fallback) {
        return get_int(eigrp_module, name, fallback ? 1 : 0) != 0;
    };
    dv.opnet_k5_formula = flag("opnet k5 formula", false);
    dv.opnet_all_zero_k_test = flag("opnet all zero k test", false);
    dv.opnet_tie_feasibility = flag("opnet tie feasibility", false);
    dv.sort_after_update = flag("sort after update", true);
    dv.withdraw_fib_on_active = flag("withdraw fib on active", false);
    dv.query_excludes_sender_only = flag("query excludes sender only", true);
    dv.opnet_keep_successor_count_on_dual_complete = flag("opnet keep successor count", false);
    dv.opnet_stale_query_neighbor = flag("opnet stale query neighbor", false);
    dv.sia_timer = flag("sia timer", false);
    dv.active_time = get_dbl(eigrp_module, "active time seconds", dv.active_time);
    dv.split_horizon_all_paths = flag("split horizon all paths", false);
    dv.opnet_module_wide_auto_summary = flag("opnet module wide auto summary", false);
    dv.opnet_head_insert_redistributed = flag("opnet head insert redistributed", false);
    dv.rfc_external_tlv = flag("rfc external tlv", false);
    dv.opnet_redist_reliability_255 = flag("opnet redist reliability 255", false);
    dv.opnet_recovery_metric_zero = flag("opnet recovery metric zero", false);
    dv.reliable_transport = flag("reliable transport", false);
    dv.rtp_retransmit_timeout = get_dbl(eigrp_module, "rtp retransmit timeout", dv.rtp_retransmit_timeout);
    dv.rtp_max_retries = static_cast<std::uint32_t>(
        get_int(eigrp_module, "rtp max retries", static_cast<std::int64_t>(dv.rtp_max_retries)));
    dv.stub_routing = flag("stub routing", false);
    dv.opnet_summary_ext_data = flag("opnet summary ext data", false);
    dv.opnet_summary_replace_no_upward = flag("opnet summary replace no upward", false);
    dv.opnet_recovery_head_insert = flag("opnet recovery head insert", false);

    auto params = op_ima_obj_attr_get_objid(eigrp_module, attr::parameters);
    if (!params) return cfg;
    for (const ObjId row : rows_of(*params, attr::process_parameters)) {
        AsConfig as;
        as.process_id = static_cast<std::int32_t>(get_int(row, attr::process_id, kDefaultProcessId));
        as.address_family = get_str(row, attr::address_family, "IPv4 - Any");
        as.vrf_name = get_str(row, attr::vrf_name, "None");
        as.router_id_text = get_str(row, attr::router_id, "Auto Assigned");
        as.start_time_dist = get_str(row, attr::start_time, "constant (5)");
        as.as_id = static_cast<std::int32_t>(get_int(row, attr::autonomous_system, kAsIdSameAsProcessId));
        as.auto_summary = get_int(row, attr::auto_summary, 1) != 0;
        as.variance = static_cast<int>(get_int(row, attr::variance, kDefaultVariance));
        as.traffic_share =
            get_str(row, attr::traffic_share, "Balanced") == "Minimum" ? TrafficShare::Minimum
                                                                       : TrafficShare::Balanced;
        as.admin_internal =
            static_cast<std::uint32_t>(get_int(row, attr::admin_weight_internal, kDefaultAdminInternal));
        as.admin_external =
            static_cast<std::uint32_t>(get_int(row, attr::admin_weight_external, kDefaultAdminExternal));
        as.k.k1 = get_dbl(row, attr::k1, 1);
        as.k.k2 = get_dbl(row, attr::k2, 0);
        as.k.k3 = get_dbl(row, attr::k3, 1);
        as.k.k4 = get_dbl(row, attr::k4, 0);
        as.k.k5 = get_dbl(row, attr::k5, 0);
        as.offsets = offsets_parse(get_str(row, attr::offset_lists));
        const std::string filters = get_str(row, attr::route_filters);
        if (const std::size_t slash = filters.find('/'); slash != std::string::npos) {
            as.filter_in = filters.substr(0, slash);
            as.filter_out = filters.substr(slash + 1);
        }
        as.active_time = get_str(row, attr::active_time, "Disabled");
        as.multipath_routes_threshold = get_str(row, attr::multipath_routes_threshold, "Unlimited");
        as.holddown = get_str(row, attr::holddown, "Disabled");
        as.default_information = get_str(row, attr::default_information, "Not Configured");
        as.stub_flags = static_cast<std::uint32_t>(get_int(row, attr::stub, 0));
        as.stub = get_int(row, "Stub Enabled", 0) != 0;
        for (const std::string& name : op_prg_str_decomp(get_str(row, attr::passive_interfaces))) {
            as.passive_interfaces.push_back(name);
        }
        for (const ObjId frow : rows_of(row, "Filters")) {
            RouteFilter f;
            f.name = get_str(frow, attr::name);
            f.implicit_permit = get_int(frow, "Implicit Permit", 0) != 0;
            for (const std::string& tok : op_prg_str_decomp(get_str(frow, "Rules"))) {
                RouteFilterRule r;
                std::string text = tok;
                if (!text.empty() && text.front() == '!') {
                    r.permit = false;
                    text.erase(text.begin());
                }
                if (!text.empty() && text.front() == '=') {
                    r.exact = true;
                    text.erase(text.begin());
                }
                if (auto p = Ipv4Prefix::parse(text)) {
                    r.prefix = *p;
                    f.rules.push_back(r);
                }
            }
            as.filters.push_back(std::move(f));
        }
        if (auto redist = op_ima_obj_attr_get_objid(row, attr::redistribution)) {
            as.redist.enabled = get_int(*redist, attr::redistribution, 0) != 0;
            const int n = op_topo_child_count(*redist, OPC_OBJTYPE_GENERIC).value_or(0);
            for (int k = 0; k < n; ++k) {
                auto srow = op_topo_child(*redist, OPC_OBJTYPE_GENERIC, k);
                if (!srow) continue;
                const std::string name = get_str(*srow, attr::name);
                if (name == attr::default_metric) {
                    as.redist.def_bandwidth = read_optional(*srow, attr::bandwidth);
                    as.redist.def_delay = read_optional(*srow, attr::delay);
                    as.redist.def_reliability = read_optional(*srow, attr::reliability);
                    as.redist.def_load = read_optional(*srow, attr::load);
                    as.redist.def_mtu = read_optional(*srow, attr::mtu);
                    continue;
                }
                RedistSource s;
                s.protocol = name;
                s.enabled = get_int(*srow, attr::redistribution, 0) != 0;
                s.process_tag = get_str(*srow, attr::process_tag);
                s.as_number = static_cast<std::int32_t>(get_int(*srow, attr::as_number, kInvalidAs));
                s.redistribution_type = get_str(*srow, attr::redistribution_type);
                s.route_map = get_str(*srow, attr::route_map);
                s.route_filter = get_str(*srow, attr::route_filter);
                s.bandwidth = read_optional(*srow, attr::bandwidth);
                s.delay = read_optional(*srow, attr::delay);
                s.reliability = read_optional(*srow, attr::reliability);
                s.load = read_optional(*srow, attr::load);
                s.mtu = read_optional(*srow, attr::mtu);
                as.redist.sources.push_back(std::move(s));
            }
        }
        cfg.processes.push_back(std::move(as));
    }
    for (const ObjId row : rows_of(*params, attr::interface_information)) {
        IfaceConfig f;
        f.name = get_str(row, attr::name, "IF0");
        f.runs_eigrp = get_str(row, attr::status, "Disabled") == "Enabled";
        f.hello_interval = get_dbl(row, attr::hello_interval, kDefaultHelloInterval);
        f.hold_time = get_dbl(row, attr::hold_time, kHoldTimeThreeHelloTimes);
        f.split_horizon = get_int(row, attr::split_horizon, 1) != 0;
        f.hello_interval_rows = as_rows_parse(get_str(row, attr::hello_interval));
        f.hold_time_rows = as_rows_parse(get_str(row, attr::hold_time));
        for (const auto& [as, value] : as_rows_parse(get_str(row, attr::split_horizon))) {
            f.split_horizon_rows.emplace_back(as, value != 0.0);
        }
        f.bandwidth_percent = get_dbl(row, attr::bandwidth_percent, 50.0);
        f.next_hop_self = get_int(row, attr::next_hop_self, 1) != 0;
        f.ases = split_ints(get_str(row, attr::ases));
        f.passive = get_int(row, "Passive", 0) != 0;
        f.send_filter = get_str(row, "Send Filter");
        f.receive_filter = get_str(row, "Receive Filter");
        f.offsets = offsets_parse(get_str(row, attr::offset_lists));
        f.user_delay = get_dbl(row, attr::delay, -1.0);
        f.user_bandwidth = get_dbl(row, attr::bandwidth, -1.0);
        f.user_load = get_dbl(row, attr::load, -1.0);
        f.user_reliability = get_dbl(row, attr::reliability, -1.0);
        f.authentication_enabled = get_int(row, attr::authentication, 0) != 0;
        f.authentication_mode = get_str(row, attr::mode, "None");
        f.authentication_key_chain = get_str(row, attr::key_chain, "None");
        for (const ObjId srow : rows_of(row, attr::summary_addresses)) {
            SummaryAddressRow s;
            s.as = static_cast<std::int32_t>(get_int(srow, attr::as, kInvalidAs));
            const auto a = Ipv4Address::parse(get_str(srow, attr::address, "0.0.0.0"));
            const auto m = Ipv4Address::parse(get_str(srow, attr::mask, "255.255.255.0"));
            if (a && m) {
                if (auto p = Ipv4Prefix::from_mask(*a, *m)) s.prefix = *p;
            }
            f.summary_addresses.push_back(s);
        }
        cfg.interfaces.push_back(std::move(f));
    }
    // Every process row shares the node's filters, because `Route Filters` and `Offset Lists`
    // name access lists that live beside the process rows in the reference's tree.
    for (AsConfig& as : cfg.processes) {
        if (!as.filters.empty()) continue;
        if (!cfg.processes.empty()) as.filters = cfg.processes.front().filters;
    }
    return cfg;
}


// ---- the attribute interface (spec 16.1, 16.3) -------------------------------------------------
// One entry per configurable name, with the type and the default `read_config` above falls back
// to. Where the two could drift apart they are written from the same constant.

namespace {

using Symbols = std::vector<std::pair<std::string, double>>;

AttrDef a_int(std::string_view name, std::int64_t v, std::string_view units, std::string_view doc,
              Symbols syms = {}) {
    return AttrDef{std::string(name), AttrValue{v}, std::string(units), std::string(doc), std::move(syms)};
}
AttrDef a_dbl(std::string_view name, double v, std::string_view units, std::string_view doc,
              Symbols syms = {}) {
    return AttrDef{std::string(name), AttrValue{v}, std::string(units), std::string(doc), std::move(syms)};
}
AttrDef a_str(std::string_view name, std::string_view v, std::string_view units, std::string_view doc,
              Symbols syms = {}) {
    return AttrDef{std::string(name), AttrValue{std::string(v)}, std::string(units), std::string(doc),
                   std::move(syms)};
}

// The eight administrative distances the reference offers for every `Administrative Weight`.
const Symbols& admin_weight_symbols() {
    static const Symbols s = {{"20", 20.0},  {"90", 90.0},   {"100", 100.0}, {"110", 110.0},
                              {"115", 115.0}, {"120", 120.0}, {"170", 170.0}, {"220", 220.0}};
    return s;
}
const Symbols& toggle_symbols() {
    static const Symbols s = {{"Disabled", 0.0}, {"Enabled", 1.0}};
    return s;
}

}  // namespace

const std::vector<AttrDef>& attribute_defs() {
    static const std::vector<AttrDef> defs = [] {
        std::vector<AttrDef> d;
        // -- `Process Parameters` / `Address Family Parameters` (16.1) --------------------------
        d.push_back(a_int(attr::process_id, kDefaultProcessId, "", "identifies one EIGRP process of the node"));
        d.push_back(a_str(attr::address_family, "IPv4 - Any", "",
                          "no simulation effect: only IPv4 is modelled"));
        d.push_back(a_str(attr::vrf_name, "None", "", "the VRF this process is associated with"));
        d.push_back(a_str(attr::router_id, "Auto Assigned", "",
                          "dotted quad, or `Auto Assigned` to take IP's router id"));
        d.push_back(a_str(attr::start_time, "constant (5)", "seconds",
                          "distribution the first Hello's time is drawn from; an outcome <= 0 becomes 5 s"));
        d.push_back(a_int(attr::autonomous_system, kAsIdSameAsProcessId, "",
                          "the AS this process runs under",
                          {{"Same as Process ID", static_cast<double>(kAsIdSameAsProcessId)}}));
        d.push_back(a_int(attr::auto_summary, 1, "", "summarise at a major-network boundary", toggle_symbols()));
        d.push_back(a_str(attr::active_time, "Disabled", "minutes",
                          "no simulation effect unless the `sia timer` deviation is set"));
        d.push_back(a_int(attr::variance, kDefaultVariance, "",
                          "multiplier on the feasible distance for unequal-cost load sharing",
                          {{"1", 1.0}, {"2", 2.0}, {"3", 3.0}}));
        d.push_back(a_str(attr::traffic_share, "Balanced", "",
                          "`Balanced` shares in inverse proportion to metric, `Minimum` uses the best path only"));
        d.push_back(a_str(attr::multipath_routes_threshold, "Unlimited", "", "no simulation effect"));
        d.push_back(a_str(attr::passive_interfaces, "None", "",
                          "interfaces that run EIGRP but send no Hello"));
        d.push_back(a_str(attr::holddown, "Disabled", "seconds", "no simulation effect"));
        d.push_back(a_str(attr::maximum_hops, "", "", "no simulation effect"));
        d.push_back(a_str(attr::type_of_service, "", "", "no simulation effect; Cisco requires 0"));
        d.push_back(a_dbl(attr::k1, 1, "", "weight of bandwidth in the composite metric"));
        d.push_back(a_dbl(attr::k2, 0, "", "weight of load in the composite metric"));
        d.push_back(a_dbl(attr::k3, 1, "", "weight of delay in the composite metric"));
        d.push_back(a_dbl(attr::k4, 0, "", "weight of reliability in the composite metric"));
        d.push_back(a_dbl(attr::k5, 0, "", "reliability divisor of the composite metric; 0 removes the term"));
        d.push_back(a_str(attr::neighbors, "None", "", "no simulation effect"));
        d.push_back(a_int(attr::stub, 0, "",
                          "no simulation effect unless the `stub routing` deviation is set", toggle_symbols()));
        d.push_back(a_str(attr::default_information, "Not Configured", "", "read by no code path"));
        d.push_back(a_int(attr::redistribution, 0, "", "redistribute other protocols into this AS",
                          toggle_symbols()));
        d.push_back(a_int(attr::admin_weight_internal, kDefaultAdminInternal, "",
                          "administrative distance of an internal EIGRP route", admin_weight_symbols()));
        d.push_back(a_int(attr::admin_weight_external, kDefaultAdminExternal, "",
                          "administrative distance of an external EIGRP route", admin_weight_symbols()));
        d.push_back(a_str(attr::admin_weight_prefix, "None", "",
                          "per-prefix administrative distances; containment in configured order, last match wins"));
        d.push_back(a_str(attr::route_filters, "None", "",
                          "`<in>/<out>`: the access lists applied to received and sent routes"));
        d.push_back(a_str(attr::offset_lists, "None", "",
                          "metric offsets applied per access list and direction"));
        d.push_back(a_str(attr::network_information, "None", "", "no simulation effect"));
        // -- `Interface Information` row (16.1, 16.2) -------------------------------------------
        d.push_back(a_str(attr::status, "Disabled", "",
                          "whether this interface runs EIGRP; driven by IP's `Routing Protocol(s)`"));
        d.push_back(a_dbl(attr::hello_interval, kDefaultHelloInterval, "seconds",
                          "Hello period; a per-AS table is written as `<as>:<value>` rows"));
        d.push_back(a_dbl(attr::hold_time, kHoldTimeThreeHelloTimes, "seconds",
                          "neighbour hold time; a per-AS table is written as `<as>:<value>` rows",
                          {{"3 Hello Times", kHoldTimeThreeHelloTimes}}));
        d.push_back(a_dbl(attr::bandwidth_percent, 50.0, "%", "no simulation effect"));
        d.push_back(a_int(attr::split_horizon, 1, "",
                          "suppress a route on the interface it was learnt on", toggle_symbols()));
        d.push_back(a_str(attr::summary_addresses, "None", "", "manual aggregates advertised on this interface"));
        d.push_back(a_int(attr::authentication, 0, "", "no simulation effect", toggle_symbols()));
        d.push_back(a_str(attr::mode, "None", "", "no simulation effect; `MD5` is the only other value"));
        d.push_back(a_str(attr::key_chain, "None", "", "no simulation effect"));
        d.push_back(a_int(attr::next_hop_self, 1, "", "no simulation effect", toggle_symbols()));
        d.push_back(a_str(attr::ases, "", "", "which ASes send updates on this interface"));
        d.push_back(a_dbl(attr::delay, -1.0, "tens of microseconds",
                          "interface delay; -1 takes it from the data-rate table of spec 7.5",
                          {{"Default", -1.0}}));
        d.push_back(a_dbl(attr::bandwidth, -1.0, "kbit/sec",
                          "interface bandwidth; -1 takes the interface's own data rate", {{"Default", -1.0}}));
        d.push_back(a_dbl(attr::load, -1.0, "", "interface load, 0..255", {{"Default", -1.0}}));
        d.push_back(a_dbl(attr::reliability, -1.0, "", "interface reliability, 0..255", {{"Default", -1.0}}));
        d.push_back(a_str(attr::subinterface_information, "None", "", "no simulation effect"));
        d.push_back(a_str(attr::aggregate_interfaces, "None", "", "no simulation effect"));
        // -- simulation attributes (16.3) --------------------------------------------------------
        d.push_back(a_int(sim_attr::sim_efficiency, static_cast<std::int64_t>(SimEffMode::Enabled), "",
                          "simulation attribute: 0 disables it and pushes the stop time to +inf",
                          toggle_symbols()));
        d.push_back(a_dbl(sim_attr::stop_time, kDefaultStopTime, "seconds",
                          "simulation attribute: with efficiency on, every EIGRP activity ceases here"));
        d.push_back(a_str(sim_attr::metric_file, sim_attr::default_metric_file, "",
                          "simulation attribute: the data-rate -> delay table of spec 7.5"));
        d.push_back(a_int(sim_attr::conf_log_limit, kDefaultConfLogLimit, "",
                          "simulation attribute: cap on configuration log entries"));
        d.push_back(a_int(sim_attr::protocol_log_limit, kDefaultProtocolLogLimit, "",
                          "simulation attribute: read, and reaches no log handle in the reference"));
        d.push_back(a_int(sim_attr::results_log_limit, kDefaultResultsLogLimit, "",
                          "simulation attribute: cap on results log entries"));
        d.push_back(a_int(sim_attr::low_level_log_limit, kDefaultLowLevelLogLimit, "",
                          "simulation attribute: read, and reaches no log handle in the reference"));
        d.push_back(a_str(sim_attr::export_import, "None", "",
                          "simulation attribute: `Import` sends the root process to its inert state"));
        // -- the deviation switches of spec 19, which the root reads off the module itself -------
        const Deviations dv{};
        auto flag = [&d](std::string_view name, bool v, std::string_view doc) {
            d.push_back(a_int(name, v ? 1 : 0, "", doc, toggle_symbols()));
        };
        flag("opnet k5 formula", dv.opnet_k5_formula, "19.1: reproduce the reference's K5 expression");
        flag("opnet all zero k test", dv.opnet_all_zero_k_test, "19.2: leave K1 out of the all-zero test");
        flag("opnet tie feasibility", dv.opnet_tie_feasibility, "19.3: prune with `RD > FD`");
        flag("sort after update", dv.sort_after_update, "19.4: keep the destination lists sorted");
        flag("withdraw fib on active", dv.withdraw_fib_on_active, "19.5: withdraw the FIB entry when going active");
        flag("query excludes sender only", dv.query_excludes_sender_only,
             "19.7: a query excludes the sender, not its interface");
        flag("opnet keep successor count", dv.opnet_keep_successor_count_on_dual_complete,
             "19.8: do not reset the successor count at DUAL completion");
        flag("opnet stale query neighbor", dv.opnet_stale_query_neighbor, "19.9: leave `query_neighbor` stale");
        flag("sia timer", dv.sia_timer, "19.10: arm a stuck-in-active timer");
        d.push_back(a_dbl("active time seconds", dv.active_time, "seconds",
                          "19.10: the stuck-in-active timeout, read only with `sia timer` set"));
        flag("split horizon all paths", dv.split_horizon_all_paths,
             "19.11: apply split horizon to queries and every triggered update");
        flag("opnet module wide auto summary", dv.opnet_module_wide_auto_summary,
             "19.12: one `Auto Summary` for the whole module");
        flag("opnet head insert redistributed", dv.opnet_head_insert_redistributed,
             "19.13: insert a redistributed destination at the head");
        flag("rfc external tlv", dv.rfc_external_tlv, "19.16: emit RFC 7868's external TLV type");
        flag("opnet redist reliability 255", dv.opnet_redist_reliability_255,
             "19.17: hard-code reliability to 255 on redistribution");
        flag("opnet recovery metric zero", dv.opnet_recovery_metric_zero,
             "19.18: install the recovered route with metric 0");
        flag("reliable transport", dv.reliable_transport, "19.22: enable RTP (sequence numbers, acks, retries)");
        d.push_back(a_dbl("rtp retransmit timeout", dv.rtp_retransmit_timeout, "seconds",
                          "19.22: retransmission period, read only with `reliable transport` set"));
        d.push_back(a_int("rtp max retries", static_cast<std::int64_t>(dv.rtp_max_retries), "",
                          "19.22: retries before the adjacency is reset"));
        flag("stub routing", dv.stub_routing, "19.25: implement RFC 7868 stub routing");
        flag("opnet summary ext data", dv.opnet_summary_ext_data, "19.28: reproduce the inverted external-data test");
        flag("opnet summary replace no upward", dv.opnet_summary_replace_no_upward,
             "19.36: skip the upward re-selection on the update path");
        flag("opnet recovery head insert", dv.opnet_recovery_head_insert,
             "19.38: insert the recovered connected route at the head");
        return d;
    }();
    return defs;
}

}  // namespace netlab::eigrp
