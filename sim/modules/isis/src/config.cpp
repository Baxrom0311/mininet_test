#include "netlab/isis/config.hpp"

#include <algorithm>
#include <format>

#include "netlab/process/kp.hpp"

namespace netlab::isis {

using namespace netlab::process;
using namespace netlab::process::kp;

namespace {

std::int64_t to_i(bool b) { return b ? 1 : 0; }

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
bool get_toggle(ObjId obj, std::string_view name, bool fallback) {
    const std::string s = get_str(obj, name, fallback ? "Enabled" : "Disabled");
    return s == "Enabled";
}
std::vector<ObjId> rows_of(ObjId owner, std::string_view compound) {
    std::vector<ObjId> out;
    auto id = op_ima_obj_attr_get_objid(owner, compound);
    if (!id) return out;
    const int n = op_topo_child_count(*id, ObjType::Generic).value_or(0);
    for (int k = 0; k < n; ++k) {
        if (auto c = op_topo_child(*id, ObjType::Generic, k)) out.push_back(*c);
    }
    return out;
}
// The per-level attribute names the GUI shows: "Priority.Level-1" and so on, kept as flat names
// because our attribute store has no nested compounds below a row.
std::string lvl(std::string_view base, std::size_t index) {
    return std::format("{}.Level-{}", base, index + 1);
}

}  // namespace

std::string_view level_attr_name(Level l) {
    switch (l) {
        case Level::L1: return "Level-1";
        case Level::L2: return "Level-2";
        case Level::L1L2: return "Level-1-2";
        case Level::None: break;
    }
    return "Level-1-2";
}

Level level_from_attr(std::string_view s, Level fallback) {
    if (s == "Level-1" || s == "Level-1-only" || s == "Level 1") return Level::L1;
    if (s == "Level-2" || s == "Level-2-only" || s == "Level 2") return Level::L2;
    if (s == "Level-1-2" || s == "Level 1-2") return Level::L1L2;
    return fallback;
}

std::string_view metric_style_name(int style) {
    switch (style) {
        case kMetricStyleNarrow: return "Narrow";
        case kMetricStyleWide: return "Wide";
        case kMetricStyleBoth: return "Both";
        default: break;
    }
    return "Wide";
}

int metric_style_from_attr(std::string_view s) {
    if (s == "Narrow") return kMetricStyleNarrow;
    if (s == "Both") return kMetricStyleBoth;
    return kMetricStyleWide;
}

// ---- writer -----------------------------------------------------------------------------------
namespace {

void write_iface_row(Network& net, ObjId row, const IfaceInfoConfig& f) {
    net.set_attr(row, "Name", AttrValue{f.name});
    net.set_attr(row, "Status", AttrValue{std::string(f.enabled ? "Enabled" : "Disabled")});
    net.set_attr(row, "Silent Mode", AttrValue{std::string(f.silent_mode ? "Enabled" : "Disabled")});
    net.set_attr(row, "Interface Type",
                 AttrValue{std::string(f.interface_type == IntfType::Broadcast ? "Broadcast" : "Point-to-Point")});
    net.set_attr(row, "Circuit Type", AttrValue{std::string(level_attr_name(f.circuit_type))});
    for (std::size_t k = 0; k < kIntfLevelMax; ++k) {
        const IfaceLevelConfig& c = f.levels[k];
        net.set_attr(row, lvl("Priority", k), AttrValue{static_cast<std::int64_t>(c.priority)});
        net.set_attr(row, lvl("Metrics", k), AttrValue{static_cast<std::int64_t>(c.metric)});
        net.set_attr(row, lvl("Timers.CSNP Interval", k), AttrValue{c.csnp_interval});
        net.set_attr(row, lvl("Timers.Hello Interval", k), AttrValue{c.hello_interval});
        net.set_attr(row, lvl("Timers.Hello Multiplier", k), AttrValue{static_cast<std::int64_t>(c.hello_multiplier)});
        net.set_attr(row, lvl("TE Metrics", k), AttrValue{c.te_metric});
        net.set_attr(row, lvl("Hello Padding", k), AttrValue{c.hello_padding});
        net.set_attr(row, lvl("Fastflood Threshold", k), AttrValue{static_cast<std::int64_t>(c.fastflood_threshold)});
        net.set_attr(row, lvl("LDP Synchronization", k), AttrValue{c.ldp_synchronization});
        net.set_attr(row, std::format("Authentication.Level-{} Password", k + 1), AttrValue{c.password});
    }
    net.set_attr(row, "Timers.Retransmit Interval", AttrValue{f.retransmit_interval});
    net.set_attr(row, "Timers.LSP Interval", AttrValue{f.lsp_interval});
    net.set_attr(row, "Timers.Retransmit Throttle Interval", AttrValue{f.retransmit_throttle_interval});
    net.set_attr(row, "Mesh Group", AttrValue{f.mesh_group});
    net.set_attr(row, "Tag", AttrValue{f.tag});
}

void write_redist(Network& net, ObjId params, const RedistConfig& r) {
    auto redist = net.add_compound(params, "Redistribution");
    if (!redist) return;
    net.set_attr(*redist, "Redistribution", AttrValue{std::string(r.enabled ? "Enabled" : "Disabled")});
    net.set_attr(*redist, "Default Metric", AttrValue{r.default_metric});
    net.set_attr(*redist, "Redistribution Limit.Maximum Prefixes Allowed", AttrValue{r.max_prefixes});
    net.set_attr(*redist, "Redistribution Limit.Threshold", AttrValue{r.threshold_percent});
    net.set_attr(*redist, "Redistribution Limit.Warning Only",
                 AttrValue{std::string(r.warning_only ? "Enabled" : "Disabled")});
    net.set_attr(*redist, "Redistribution Limit.Withdraw",
                 AttrValue{std::string(r.withdraw ? "Enabled" : "Disabled")});
    if (auto protos = net.add_compound(*redist, "Routing Protocols")) {
        for (const RedistProtoConfig& p : r.protocols) {
            auto row = net.add_row(*protos);
            if (!row) continue;
            net.set_attr(*row, "Protocol", AttrValue{p.protocol});
            net.set_attr(*row, "Redistribution", AttrValue{std::string(p.enabled ? "Enabled" : "Disabled")});
            net.set_attr(*row, "Metric", AttrValue{p.metric});
            net.set_attr(*row, "Route Map / Route Policy", AttrValue{p.route_map});
            net.set_attr(*row, "Target Level", AttrValue{std::string(level_attr_name(p.target_level))});
            net.set_attr(*row, "Metric Type", AttrValue{p.metric_type});
            net.set_attr(*row, "Redistribution Type",
                         AttrValue{std::string(p.ibgp_and_ebgp ? "IBGP and EBGP" : "EBGP Only")});
            net.set_attr(*row, "AS Number", AttrValue{p.as_number});
            net.set_attr(*row, "Process Tag", AttrValue{p.process_tag});
            net.set_attr(*row, "Route Filter", AttrValue{p.route_filter});
        }
    }
}

}  // namespace

void apply_config(Network& net, ObjId isis_module, const IsisConfig& cfg) {
    net.set_attr(isis_module, "write isis traffic stats", AttrValue{to_i(cfg.write_traffic_stats)});
    net.set_attr(isis_module, "isis record history", AttrValue{to_i(cfg.record_history)});
    auto top = net.add_compound(isis_module, "IS-IS Parameters");
    if (!top) return;
    auto processes = net.add_compound(*top, "Processes");
    if (!processes) return;
    auto prow = net.add_row(*processes);
    if (!prow) return;
    const ProcessConfig& p = cfg.process;
    net.set_attr(*prow, "Process Tag", AttrValue{p.process_tag});
    auto params = net.add_compound(*prow, "Process Parameters");
    if (!params) return;

    net.set_attr(*params, "Startup Parameters.Start Time", AttrValue{p.start_time});
    net.set_attr(*params, "Startup Parameters.Overload Bit", AttrValue{p.overload_bit});
    net.set_attr(*params, "Startup Parameters.Overload Timeout", AttrValue{p.overload_timeout});
    net.set_attr(*params, "Startup Parameters.Overload Suppress", AttrValue{p.overload_suppress});
    if (auto nets = net.add_compound(*params, "Network Entity Titles")) {
        for (const std::string& s : p.nets) {
            if (auto row = net.add_row(*nets)) net.set_attr(*row, "Network Entity Title", AttrValue{s});
        }
    }
    net.set_attr(*params, "System Type", AttrValue{std::string(level_attr_name(p.system_type))});
    for (std::size_t k = 0; k < kIntfLevelMax; ++k) {
        net.set_attr(*params, lvl("Metric Style", k), AttrValue{std::string(metric_style_name(p.metric_style[k]))});
        net.set_attr(*params, lvl("SPF Calculation Parameters.Minimum Interval", k), AttrValue{p.spf_min_interval[k]});
        net.set_attr(*params, lvl("SPF Calculation Parameters.Initial Wait", k), AttrValue{p.spf_initial_wait[k]});
        net.set_attr(*params, lvl("SPF Calculation Parameters.Wait Time Increment", k),
                     AttrValue{p.spf_wait_increment[k]});
        net.set_attr(*params, lvl("LS PDU Parameters.Max Lifetime", k), AttrValue{p.max_lifetime[k]});
        net.set_attr(*params, lvl("LS PDU Parameters.Refresh Interval", k), AttrValue{p.refresh_interval[k]});
        net.set_attr(*params, std::format("LS PDU Parameters.Authentication.Level-{} Password", k + 1),
                     AttrValue{p.lsp_password[k]});
        net.set_attr(*params, lvl("Address Family Parameters.ISPF", k),
                     AttrValue{std::string(p.ispf[k] ? "Enabled" : "Disabled")});
    }
    net.set_attr(*params, "Administrative Weight", AttrValue{p.admin_weight});
    if (auto pw = net.add_compound(*params, "Administrative Weight (Prefix)")) {
        for (const ProcessConfig::PrefixWeight& w : p.prefix_weights) {
            if (auto row = net.add_row(*pw)) {
                net.set_attr(*row, "Administrative Weight", AttrValue{w.admin_weight});
                net.set_attr(*row, "IP Address", AttrValue{w.address});
                net.set_attr(*row, "Wildcard", AttrValue{w.wildcard});
            }
        }
    }
    net.set_attr(*params, "Hello Padding", AttrValue{std::string(p.hello_padding ? "Enabled" : "Disabled")});
    net.set_attr(*params, "Sticky DR", AttrValue{std::string(p.sticky_dr ? "Enabled" : "Disabled")});
    net.set_attr(*params, "Partition Handling", AttrValue{p.partition_handling});
    net.set_attr(*params, "LS PDU Parameters.Zero Age Lifetime", AttrValue{p.zero_age_lifetime});
    net.set_attr(*params, "LS PDU Parameters.Min Generation Interval", AttrValue{p.min_generation_interval});
    net.set_attr(*params, "LS PDU Parameters.Max Size", AttrValue{p.max_size});
    net.set_attr(*params, "Multipath Routes Threshold", AttrValue{p.multipath_threshold});
    net.set_attr(*params, "System ID Length", AttrValue{static_cast<std::int64_t>(p.system_id_len)});
    net.set_attr(*params, "Maximum Area Addresses", AttrValue{static_cast<std::int64_t>(p.max_area_addrs)});
    net.set_attr(*params, "Authentication.Area Password", AttrValue{p.area_password});
    net.set_attr(*params, "Authentication.Domain Password", AttrValue{p.domain_password});
    net.set_attr(*params, "Nonstop Forwarding.Type", AttrValue{p.nsf_type});
    net.set_attr(*params, "Nonstop Forwarding.Interface Timer", AttrValue{p.nsf_interface_timer});
    net.set_attr(*params, "Nonstop Forwarding.Interface Expires", AttrValue{p.nsf_interface_expires});
    net.set_attr(*params, "Nonstop Forwarding.Lifetime", AttrValue{p.nsf_lifetime});
    net.set_attr(*params, "Address Family Configuration.Address Family", AttrValue{p.address_family});
    net.set_attr(*params, "Address Family Parameters.Adjacency Check",
                 AttrValue{std::string(p.adjacency_check ? "Enabled" : "Disabled")});
    net.set_attr(*params, "Address Family Parameters.Default Information Originate",
                 AttrValue{std::string(p.default_information_originate ? "Enabled" : "Disabled")});
    net.set_attr(*params, "Address Family Parameters.Routes Propagation.Propagate From",
                 AttrValue{p.routes_propagation});
    net.set_attr(*params, "OSType", AttrValue{p.os_type});
    net.set_attr(*params, "Address Family Parameters.Routes Propagation.Distribute Access List",
                 AttrValue{p.distribute_access_list});
    net.set_attr(*params, "Route Filters.Send Filter", AttrValue{p.send_filter});
    net.set_attr(*params, "Route Filters.Receive Filter", AttrValue{p.receive_filter});
    net.set_attr(*params, "Dynamic Hostname", AttrValue{p.dynamic_hostname});
    if (auto summ = net.add_compound(*params, "Address Summarization")) {
        for (const SummaryConfig& c : p.address_summarization) {
            auto row = net.add_row(*summ);
            if (!row) continue;
            net.set_attr(*row, "Address", AttrValue{c.address});
            net.set_attr(*row, "Subnet Mask", AttrValue{c.subnet_mask});
            net.set_attr(*row, "Metric", AttrValue{c.metric});
            net.set_attr(*row, "Level", AttrValue{std::string(level_attr_name(c.level))});
        }
    }
    for (std::size_t k = 0; k < kIntfLevelMax; ++k) {
        auto pp = net.add_compound(*params, lvl("SPF Calculation Parameters.Prefix Priority", k));
        if (!pp) continue;
        for (const PrefixPriorityConfig& c : p.prefix_priority[k]) {
            auto row = net.add_row(*pp);
            if (!row) continue;
            net.set_attr(*row, "Priority", AttrValue{c.priority});
            net.set_attr(*row, "Access List", AttrValue{c.access_list});
            net.set_attr(*row, "Tag", AttrValue{c.tag});
        }
    }
    if (auto pol = net.add_compound(*params, "Routing Policies")) {
        for (const RoutingPolicyConfig& c : p.routing_policies) {
            auto row = net.add_row(*pol);
            if (!row) continue;
            net.set_attr(*row, "Route Map / Route Policy", AttrValue{c.route_map});
            net.set_attr(*row, "Applicable Direction", AttrValue{c.direction});
        }
    }
    write_redist(net, *params, p.redist);

    if (auto ii = net.add_compound(*top, "Interface Information")) {
        for (const IfaceInfoConfig& f : cfg.interfaces) {
            if (auto row = net.add_row(*ii)) write_iface_row(net, *row, f);
        }
    }
}

// ---- reader -----------------------------------------------------------------------------------
namespace {

IfaceInfoConfig read_iface_row(ObjId row) {
    IfaceInfoConfig f;
    f.name = get_str(row, "Name", "IF0");
    f.enabled = get_str(row, "Status", "Enabled") == "Enabled";
    f.silent_mode = get_toggle(row, "Silent Mode", false);
    f.interface_type =
        get_str(row, "Interface Type", "Point-to-Point") == "Broadcast" ? IntfType::Broadcast : IntfType::P2P;
    f.circuit_type = level_from_attr(get_str(row, "Circuit Type", "Level-1-2"));
    for (std::size_t k = 0; k < kIntfLevelMax; ++k) {
        IfaceLevelConfig& c = f.levels[k];
        c.priority = static_cast<std::uint32_t>(get_int(row, lvl("Priority", k), kDefaultPriority));
        c.metric = static_cast<std::uint32_t>(get_int(row, lvl("Metrics", k), kDefaultMetric));
        c.csnp_interval = get_dbl(row, lvl("Timers.CSNP Interval", k), kDefaultCsnpInterval);
        c.hello_interval = get_dbl(row, lvl("Timers.Hello Interval", k), kDefaultHelloInterval);
        c.hello_multiplier =
            static_cast<std::uint32_t>(get_int(row, lvl("Timers.Hello Multiplier", k), kDefaultHelloMultiplier));
        c.te_metric = get_str(row, lvl("TE Metrics", k), "IGP Metric");
        c.hello_padding = get_str(row, lvl("Hello Padding", k), "Enabled");
        c.fastflood_threshold = static_cast<std::int32_t>(get_int(row, lvl("Fastflood Threshold", k), 10));
        c.ldp_synchronization = get_str(row, lvl("LDP Synchronization", k), "Disabled");
        c.password = get_str(row, std::format("Authentication.Level-{} Password", k + 1), "<Not Set>");
    }
    // Clamped to what the model's own tick counter can reach: above that the retransmission
    // would simply never fire for the whole run (spec 5.8, 24.21).
    f.retransmit_interval = std::clamp(get_dbl(row, "Timers.Retransmit Interval", kDefaultRetransmitInterval),
                                       0.0, kMaxRetransmitInterval);
    f.lsp_interval = get_dbl(row, "Timers.LSP Interval", 33.0);
    f.retransmit_throttle_interval = get_dbl(row, "Timers.Retransmit Throttle Interval", 33.0);
    f.mesh_group = get_str(row, "Mesh Group", "None");
    f.tag = get_int(row, "Tag", 0);
    return f;
}

RedistConfig read_redist(ObjId params) {
    RedistConfig r;
    auto redist = op_ima_obj_attr_get_objid(params, "Redistribution");
    if (!redist) return r;
    r.enabled = get_toggle(*redist, "Redistribution", false);
    r.default_metric = get_dbl(*redist, "Default Metric", -1);
    r.max_prefixes = get_int(*redist, "Redistribution Limit.Maximum Prefixes Allowed", 1000);
    r.threshold_percent = get_int(*redist, "Redistribution Limit.Threshold", 75);
    r.warning_only = get_toggle(*redist, "Redistribution Limit.Warning Only", false);
    r.withdraw = get_toggle(*redist, "Redistribution Limit.Withdraw", false);
    for (ObjId row : rows_of(*redist, "Routing Protocols")) {
        RedistProtoConfig p;
        p.protocol = get_str(row, "Protocol");
        p.enabled = get_toggle(row, "Redistribution", false);
        p.metric = get_dbl(row, "Metric", -1);
        p.route_map = get_str(row, "Route Map / Route Policy", "None");
        p.target_level = level_from_attr(get_str(row, "Target Level", "Level-2"), Level::L2);
        p.metric_type = get_str(row, "Metric Type", "Internal");
        p.ibgp_and_ebgp = get_str(row, "Redistribution Type", "EBGP Only") == "IBGP and EBGP";
        p.as_number = get_int(row, "AS Number", -1);
        p.process_tag = get_str(row, "Process Tag");
        p.route_filter = get_str(row, "Route Filter", "None");
        r.protocols.push_back(std::move(p));
    }
    return r;
}

}  // namespace

IsisConfig read_config(ObjId isis_module) {
    IsisConfig cfg;
    cfg.write_traffic_stats = get_int(isis_module, "write isis traffic stats", 0) != 0;
    cfg.record_history = get_int(isis_module, "isis record history", 0) != 0;
    auto top = op_ima_obj_attr_get_objid(isis_module, "IS-IS Parameters");
    if (!top) return cfg;
    // The model reads row 0 of `Processes` only: several IS-IS processes are not supported
    // (spec 16, 19.18).
    const auto process_rows = rows_of(*top, "Processes");
    if (!process_rows.empty()) {
        const ObjId prow = process_rows.front();
        ProcessConfig& p = cfg.process;
        p.process_tag = get_str(prow, "Process Tag");
        auto params = op_ima_obj_attr_get_objid(prow, "Process Parameters");
        if (params) {
            p.start_time = get_str(*params, "Startup Parameters.Start Time", "constant (0.0)");
            p.overload_bit = get_str(*params, "Startup Parameters.Overload Bit", "Disabled");
            p.overload_timeout = get_str(*params, "Startup Parameters.Overload Timeout", "N/A");
            p.overload_suppress = get_str(*params, "Startup Parameters.Overload Suppress", "None");
            for (ObjId row : rows_of(*params, "Network Entity Titles")) {
                p.nets.push_back(get_str(row, "Network Entity Title"));
            }
            p.system_type = level_from_attr(get_str(*params, "System Type", "Level-1-2"));
            for (std::size_t k = 0; k < kIntfLevelMax; ++k) {
                p.metric_style[k] = metric_style_from_attr(get_str(*params, lvl("Metric Style", k), "Wide"));
                p.spf_min_interval[k] =
                    get_dbl(*params, lvl("SPF Calculation Parameters.Minimum Interval", k), kDefaultSpfMinInterval);
                p.spf_initial_wait[k] = get_dbl(*params, lvl("SPF Calculation Parameters.Initial Wait", k), 5000.0);
                p.spf_wait_increment[k] =
                    get_dbl(*params, lvl("SPF Calculation Parameters.Wait Time Increment", k), 5000.0);
                p.max_lifetime[k] = get_dbl(*params, lvl("LS PDU Parameters.Max Lifetime", k), 1200.0);
                p.refresh_interval[k] = get_dbl(*params, lvl("LS PDU Parameters.Refresh Interval", k), 900.0);
                p.lsp_password[k] =
                    get_str(*params, std::format("LS PDU Parameters.Authentication.Level-{} Password", k + 1),
                            "<Not Set>");
                p.ispf[k] = get_toggle(*params, lvl("Address Family Parameters.ISPF", k), false);
            }
            p.admin_weight = get_int(*params, "Administrative Weight", kDefaultAdminWeight);
            for (ObjId row : rows_of(*params, "Administrative Weight (Prefix)")) {
                ProcessConfig::PrefixWeight w;
                w.admin_weight = get_int(row, "Administrative Weight", kDefaultAdminWeight);
                w.address = get_str(row, "IP Address");
                w.wildcard = get_str(row, "Wildcard", "0.0.0.0");
                p.prefix_weights.push_back(std::move(w));
            }
            p.hello_padding = get_toggle(*params, "Hello Padding", true);
            p.sticky_dr = get_toggle(*params, "Sticky DR", false);
            p.partition_handling = get_str(*params, "Partition Handling", "No Special Handling");
            p.zero_age_lifetime = get_dbl(*params, "LS PDU Parameters.Zero Age Lifetime", 60.0);
            p.min_generation_interval =
                get_dbl(*params, "LS PDU Parameters.Min Generation Interval", kDefaultLspGenInterval);
            p.max_size = get_int(*params, "LS PDU Parameters.Max Size", 1492);
            p.multipath_threshold = get_int(*params, "Multipath Routes Threshold", 6);
            p.system_id_len = static_cast<std::size_t>(get_int(*params, "System ID Length", kDefaultSystemIdLen));
            p.max_area_addrs = static_cast<std::uint8_t>(get_int(*params, "Maximum Area Addresses",
                                                                 static_cast<std::int64_t>(kDefaultMaxAreaAddrs)));
            p.area_password = get_str(*params, "Authentication.Area Password", "<Not Set>");
            p.domain_password = get_str(*params, "Authentication.Domain Password", "<Not Set>");
            p.nsf_type = get_str(*params, "Nonstop Forwarding.Type", "Cisco");
            p.nsf_interface_timer = get_dbl(*params, "Nonstop Forwarding.Interface Timer", 10.0);
            p.nsf_interface_expires = get_str(*params, "Nonstop Forwarding.Interface Expires", "3 resends");
            p.nsf_lifetime = get_dbl(*params, "Nonstop Forwarding.Lifetime", 60.0);
            p.address_family = get_str(*params, "Address Family Configuration.Address Family", "IPv4 - Unicast");
            p.adjacency_check = get_toggle(*params, "Address Family Parameters.Adjacency Check", true);
            p.default_information_originate =
                get_toggle(*params, "Address Family Parameters.Default Information Originate", false);
            p.routes_propagation =
                get_str(*params, "Address Family Parameters.Routes Propagation.Propagate From", "Level 1 to 2");
            p.os_type = get_str(*params, "OSType", "IOS XR");
            p.distribute_access_list = get_str(
                *params, "Address Family Parameters.Routes Propagation.Distribute Access List", "None");
            p.send_filter = get_str(*params, "Route Filters.Send Filter", "None");
            p.receive_filter = get_str(*params, "Route Filters.Receive Filter", "None");
            p.dynamic_hostname = get_str(*params, "Dynamic Hostname", "Disabled");
            for (ObjId row : rows_of(*params, "Address Summarization")) {
                SummaryConfig c;
                c.address = get_str(row, "Address");
                c.subnet_mask = get_str(row, "Subnet Mask", "255.255.255.0");
                c.metric = get_int(row, "Metric", -1);
                c.level = level_from_attr(get_str(row, "Level", "Level-2"), Level::L2);
                p.address_summarization.push_back(std::move(c));
            }
            for (std::size_t k = 0; k < kIntfLevelMax; ++k) {
                for (ObjId row :
                     rows_of(*params, lvl("SPF Calculation Parameters.Prefix Priority", k))) {
                    PrefixPriorityConfig c;
                    c.priority = get_str(row, "Priority", "Default");
                    c.access_list = get_str(row, "Access List", "None");
                    c.tag = get_int(row, "Tag", 0);
                    p.prefix_priority[k].push_back(std::move(c));
                }
            }
            for (ObjId row : rows_of(*params, "Routing Policies")) {
                RoutingPolicyConfig c;
                c.route_map = get_str(row, "Route Map / Route Policy", "<Not Set>");
                c.direction = get_str(row, "Applicable Direction", "In");
                p.routing_policies.push_back(std::move(c));
            }
            p.redist = read_redist(*params);
        }
    }
    for (ObjId row : rows_of(*top, "Interface Information")) cfg.interfaces.push_back(read_iface_row(row));
    return cfg;
}

SimAttrs read_sim_attrs() {
    SimAttrs a;
    if (op_ima_sim_attr_exists("Isis_Sim_Efficiency").value_or(false)) {
        a.sim_efficiency = op_ima_sim_attr_get_int32("Isis_Sim_Efficiency").value_or(0) != 0;
    }
    if (op_ima_sim_attr_exists("Isis_Stop_Time").value_or(false)) {
        a.stop_time = op_ima_sim_attr_get_dbl("Isis_Stop_Time").value_or(0.0);
    }
    const bool conf_exists = op_ima_sim_attr_exists("ISISC_CONF_LOG_LIMIT").value_or(false);
    const auto conf_value = conf_exists ? op_ima_sim_attr_get_int32("ISISC_CONF_LOG_LIMIT").value_or(kLogLimitDefault)
                                        : kLogLimitDefault;
    if (conf_exists) a.conf_log_limit = conf_value;
    if (op_ima_sim_attr_exists("ISISC_PROTO_LOG_LIMIT").value_or(false)) {
        a.proto_log_limit = op_ima_sim_attr_get_int32("ISISC_PROTO_LOG_LIMIT").value_or(kLogLimitDefault);
    }
    // The copy-paste defect of spec 16.3: the code tests for the existence of the results and
    // low-level attributes but then fetches the CONFIGURATION limit's value.
    if (op_ima_sim_attr_exists("ISISC_RESULTS_LOG_LIMIT").value_or(false)) a.results_log_limit = conf_value;
    if (op_ima_sim_attr_exists("ISISC_LOW_LEV_LOG_LIMIT").value_or(false)) a.low_lev_log_limit = conf_value;
    return a;
}


// ---- the published attribute interface (spec 16) ----------------------------------------------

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
const Symbols& toggle_symbols() {
    static const Symbols s = {{"Disabled", 0.0}, {"Enabled", 1.0}};
    return s;
}
const Symbols& level_symbols() {
    static const Symbols s = {{"Level-1", 1.0}, {"Level-2", 2.0}, {"Level-1-2", 3.0}};
    return s;
}

}  // namespace

const std::vector<AttrDef>& attribute_defs() {
    static const std::vector<AttrDef> defs = [] {
        std::vector<AttrDef> d;
        // -- `Processes` row (16.1) -------------------------------------------------------------
        d.push_back(a_str("Process Tag", "", "", "names this set of IS-IS attributes; no simulation effect"));
        // -- `Process Parameters` (16.1) ---------------------------------------------------------
        d.push_back(a_str("Startup Parameters.Start Time", "constant (0.0)", "seconds",
                          "distribution the start time is drawn from; an outcome below 10 s is clamped up"));
        d.push_back(a_str("Startup Parameters.Overload Bit", "Disabled", "", "no simulation effect"));
        d.push_back(a_str("Startup Parameters.Overload Timeout", "N/A", "seconds", "no simulation effect"));
        d.push_back(a_str("Startup Parameters.Overload Suppress", "None", "", "no simulation effect"));
        d.push_back(a_str("Network Entity Title", "", "",
                          "one row of `Network Entity Titles`: the area address and system id of this router"));
        d.push_back(a_str("System Type", "Level-1-2", "", "which levels this router runs", level_symbols()));
        d.push_back(a_int("Administrative Weight", kDefaultAdminWeight, "",
                          "administrative distance IS-IS installs routes with",
                          {{"20", 20.0}, {"90", 90.0}, {"100", 100.0}, {"110", 110.0},
                           {"115", 115.0}, {"120", 120.0}, {"170", 170.0}, {"220", 220.0}}));
        d.push_back(a_str("Administrative Weight (Prefix)", "None", "",
                          "per-prefix administrative distances; each row is an address and a wildcard"));
        d.push_back(a_str("IP Address", "", "", "the address column of an `Administrative Weight (Prefix)` row"));
        d.push_back(a_str("Wildcard", "0.0.0.0", "",
                          "the wildcard column of an `Administrative Weight (Prefix)` row"));
        d.push_back(a_int("Hello Padding", 1, "",
                          "pads a Hello to the full MTU; an option bit nothing in the model tests",
                          toggle_symbols()));
        d.push_back(a_int("Sticky DR", 0, "", "no simulation effect", toggle_symbols()));
        d.push_back(a_str("Partition Handling", "No Special Handling", "", "no simulation effect"));
        d.push_back(a_dbl("LS PDU Parameters.Zero Age Lifetime", 60.0, "seconds", "no simulation effect"));
        d.push_back(a_dbl("LS PDU Parameters.Min Generation Interval", kDefaultLspGenInterval, "seconds",
                          "parsed and never used, as in the reference"));
        d.push_back(a_int("LS PDU Parameters.Max Size", 1492, "bytes", "no simulation effect"));
        d.push_back(a_int("Multipath Routes Threshold", 6, "", "no simulation effect"));
        d.push_back(a_int("System ID Length", static_cast<std::int64_t>(kDefaultSystemIdLen), "bytes",
                          "length of the system id carried in every PDU"));
        d.push_back(a_int("Maximum Area Addresses", static_cast<std::int64_t>(kDefaultMaxAreaAddrs), "",
                          "the `Maximum Area Addresses` field of every PDU"));
        d.push_back(a_str("Authentication.Area Password", "<Not Set>", "", "no simulation effect"));
        d.push_back(a_str("Authentication.Domain Password", "<Not Set>", "", "no simulation effect"));
        d.push_back(a_str("Nonstop Forwarding.Type", "Cisco", "", "no simulation effect"));
        d.push_back(a_dbl("Nonstop Forwarding.Interface Timer", 10.0, "seconds", "no simulation effect"));
        d.push_back(a_str("Nonstop Forwarding.Interface Expires", "3 resends", "", "no simulation effect"));
        d.push_back(a_dbl("Nonstop Forwarding.Lifetime", 60.0, "seconds", "no simulation effect"));
        d.push_back(a_str("Address Family Configuration.Address Family", "IPv4 - Unicast", "",
                          "no simulation effect: only IPv4 unicast is modelled"));
        d.push_back(a_int("Address Family Parameters.Adjacency Check", 1, "",
                          "no simulation effect", toggle_symbols()));
        d.push_back(a_int("Address Family Parameters.Default Information Originate", 0, "",
                          "no simulation effect", toggle_symbols()));
        d.push_back(a_str("Address Family Parameters.Routes Propagation.Propagate From", "Level 1 to 2", "",
                          "no simulation effect"));
        d.push_back(a_str("Address Family Parameters.Routes Propagation.Distribute Access List", "None", "",
                          "no simulation effect"));
        d.push_back(a_str("OSType", "IOS XR", "", "no simulation effect"));
        d.push_back(a_str("Route Filters.Send Filter", "None", "", "no simulation effect"));
        d.push_back(a_str("Route Filters.Receive Filter", "None", "", "no simulation effect"));
        d.push_back(a_str("Dynamic Hostname", "Disabled", "", "no simulation effect"));
        d.push_back(a_str("Address Summarization", "None", "",
                          "aggregates this router advertises; rows of `Address`, `Subnet Mask`, `Metric`, `Level`"));
        d.push_back(a_str("Address", "", "", "the address column of an `Address Summarization` row"));
        d.push_back(a_str("Subnet Mask", "255.255.255.0", "",
                          "the mask column of an `Address Summarization` row"));
        d.push_back(a_str("Routing Policies", "None", "", "no simulation effect"));
        d.push_back(a_str("Route Map / Route Policy", "<Not Set>", "", "no simulation effect"));
        d.push_back(a_str("Applicable Direction", "In", "", "no simulation effect"));
        d.push_back(a_str("Priority", "Default", "",
                          "the priority column of an `SPF Calculation Parameters.Prefix Priority` row; "
                          "no simulation effect"));
        d.push_back(a_str("Access List", "None", "", "no simulation effect"));
        d.push_back(a_int("Tag", 0, "",
                          "the tag column of a `Prefix Priority` row, and of an interface row; no simulation effect"));
        // -- `Redistribution` (15.3, 16.1) --------------------------------------------------------
        d.push_back(a_int("Redistribution", 0, "", "redistribute other protocols into IS-IS", toggle_symbols()));
        d.push_back(a_dbl("Default Metric", -1, "", "fallback redistribution metric",
                          {{"Use Default Metric", -1.0}}));
        d.push_back(a_int("Redistribution Limit.Maximum Prefixes Allowed", 1000, "", "no simulation effect"));
        d.push_back(a_int("Redistribution Limit.Threshold", 75, "%", "no simulation effect"));
        d.push_back(a_str("Protocol", "", "", "the source protocol of one `Routing Protocols` row"));
        d.push_back(a_str("Metric Type", "Internal", "", "no simulation effect"));
        d.push_back(a_str("Redistribution Type", "", "", "BGP only: which BGP routes are redistributed"));
        d.push_back(a_int("AS Number", -1, "", "the source EIGRP instance of a redistribution row"));
        d.push_back(a_str("Route Filter", "None", "", "no simulation effect"));
        d.push_back(a_str("Target Level", "Level-2", "", "no simulation effect", level_symbols()));
        d.push_back(a_int("Metric", -1, "", "the metric a redistributed route is advertised with"));
        // -- `Interface Information` row (16.1, 16.2) ----------------------------------------------
        d.push_back(a_str("Status", "Enabled", "",
                          "whether this interface runs IS-IS; driven by IP's `Routing Protocol(s)`"));
        d.push_back(a_int("Silent Mode", 0, "", "no simulation effect", toggle_symbols()));
        d.push_back(a_str("Interface Type", "Point-to-Point", "", "`Point-to-Point` or `Broadcast`",
                          {{"Point-to-Point", 0.0}, {"Broadcast", 1.0}}));
        d.push_back(a_str("Circuit Type", "Level-1-2", "", "which levels run on this interface",
                          level_symbols()));
        d.push_back(a_dbl("Timers.Retransmit Interval", kDefaultRetransmitInterval, "seconds",
                          "period at which an unacknowledged LSP is retransmitted on a point-to-point link"));
        d.push_back(a_dbl("Timers.LSP Interval", 33.0, "milliseconds", "no simulation effect"));
        d.push_back(a_dbl("Timers.Retransmit Throttle Interval", 33.0, "milliseconds", "no simulation effect"));
        d.push_back(a_str("Mesh Group", "None", "", "no simulation effect"));
        // The per-level columns: each is a separate attribute per level, as the model reads them.
        for (std::size_t k = 0; k < kIntfLevelMax; ++k) {
            const std::string suffix = std::format(".Level-{}", k + 1);
            const std::string lv = std::format("level {}", k + 1);
            d.push_back(a_int("Priority" + suffix, kDefaultPriority, "",
                              "designated-router election priority at " + lv));
            d.push_back(a_int("Metrics" + suffix, kDefaultMetric, "", "cost of this interface at " + lv));
            d.push_back(a_dbl("Timers.CSNP Interval" + suffix, kDefaultCsnpInterval, "seconds",
                              "period between CSNPs sent by the designated router at " + lv));
            d.push_back(a_dbl("Timers.Hello Interval" + suffix, kDefaultHelloInterval, "seconds",
                              "Hello period at " + lv));
            d.push_back(a_int("Timers.Hello Multiplier" + suffix,
                              static_cast<std::int64_t>(kDefaultHelloMultiplier), "",
                              "hold time is this many hello intervals at " + lv));
            d.push_back(a_str("Metric Style" + suffix, "Wide", "",
                              "narrow (6-bit) or wide (24-bit) metrics at " + lv,
                              {{"Narrow", static_cast<double>(kMetricStyleNarrow)},
                               {"Wide", static_cast<double>(kMetricStyleWide)}}));
            d.push_back(a_dbl("SPF Calculation Parameters.Minimum Interval" + suffix, kDefaultSpfMinInterval,
                              "seconds", "shortest gap between two SPF runs at " + lv));
            d.push_back(a_dbl("SPF Calculation Parameters.Initial Wait" + suffix, 5000.0, "milliseconds",
                              "no simulation effect"));
            d.push_back(a_dbl("SPF Calculation Parameters.Wait Time Increment" + suffix, 5000.0, "milliseconds",
                              "no simulation effect"));
            d.push_back(a_str("SPF Calculation Parameters.Prefix Priority" + suffix, "None", "",
                              "no simulation effect"));
            d.push_back(a_dbl("LS PDU Parameters.Max Lifetime" + suffix, 1200.0, "seconds",
                              "no simulation effect"));
            d.push_back(a_dbl("LS PDU Parameters.Refresh Interval" + suffix, 900.0, "seconds",
                              "no simulation effect"));
            d.push_back(a_str(std::format("LS PDU Parameters.Authentication.Level-{} Password", k + 1),
                              "<Not Set>", "", "no simulation effect"));
            d.push_back(a_int("Address Family Parameters.ISPF" + suffix, 0, "", "no simulation effect",
                              toggle_symbols()));
            d.push_back(a_str("TE Metrics" + suffix, "IGP Metric", "", "no simulation effect"));
            d.push_back(a_str("Hello Padding" + suffix, "Enabled", "", "no simulation effect"));
            d.push_back(a_int("Fastflood Threshold" + suffix, 10, "", "no simulation effect"));
            d.push_back(a_str("LDP Synchronization" + suffix, "Disabled", "", "no simulation effect"));
            d.push_back(a_str(std::format("Authentication.Level-{} Password", k + 1), "<Not Set>", "",
                              "no simulation effect"));
        }
        // -- simulation attributes (16.3) ----------------------------------------------------------
        d.push_back(a_int("Isis_Sim_Efficiency", 0, "",
                          "simulation attribute: silences IS-IS from `Isis_Stop_Time` onwards",
                          toggle_symbols()));
        d.push_back(a_dbl("Isis_Stop_Time", 0, "seconds",
                          "simulation attribute: read only when efficiency is on"));
        d.push_back(a_int("ISISC_CONF_LOG_LIMIT", kLogLimitDefault, "",
                          "simulation attribute: cap on configuration log entries"));
        d.push_back(a_int("ISISC_PROTO_LOG_LIMIT", kLogLimitDefault, "",
                          "simulation attribute: cap on protocol log entries"));
        d.push_back(a_int("ISISC_RESULTS_LOG_LIMIT", kLogLimitDefault, "",
                          "simulation attribute: its presence enables the handle, and the CONFIGURATION "
                          "limit's value is what lands in it (the reference's defect, spec 16.3)"));
        d.push_back(a_int("ISISC_LOW_LEV_LOG_LIMIT", kLogLimitDefault, "",
                          "simulation attribute: same defect as the results limit"));
        // -- this port's own two module attributes (18.3) --------------------------------------------
        d.push_back(a_int("write isis traffic stats", 0, "",
                          "write the four traffic statistics; off by default so a default run matches a "
                          "reference capture sample for sample",
                          toggle_symbols()));
        d.push_back(a_int("isis record history", 0, "",
                          "keep a per-PDU history in the system; diagnostics for the tests, off in a run",
                          toggle_symbols()));
        return d;
    }();
    return defs;
}

}  // namespace netlab::isis
