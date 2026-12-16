#include "netlab/ospf/config.hpp"

#include <cmath>
#include <charconv>
#include <optional>
#include <utility>

#include "netlab/process/kp.hpp"

namespace netlab::ospf {

InterfaceConfig default_interface_config() { return InterfaceConfig{}; }
ProcessConfig default_process_config() { return ProcessConfig{}; }
AreaConfig default_area_config() { return AreaConfig{}; }

std::optional<AreaType> area_type_from_symbol(std::string_view s) {
    if (s == "Normal") return AreaType::Normal;
    if (s == "Stub Area") return AreaType::Stub;
    if (s == "Totally Stub Area") return AreaType::TotallyStub;
    // "Not-So-Stubby-Area (NSSA)" and "NSSA Totally Stub Area" exist in the GUI and have no
    // enumerant in the model (spec 10.3): refused rather than half-configured.
    return std::nullopt;
}

std::optional<InterfaceType> interface_type_from_symbol(std::string_view s) {
    if (s == "Point To Point") return InterfaceType::PtToPt;
    if (s == "Broadcast") return InterfaceType::Broadcast;
    if (s == "Non-Broadcast") return InterfaceType::NonBroadcast;
    if (s == "Point To Multipoint") return InterfaceType::PtToMultiPt;
    if (s == "MANET") return InterfaceType::Manet;
    return std::nullopt;
}

int auto_cost(double reference_bandwidth_bps, double iface_bandwidth_bps) {
    if (!(iface_bandwidth_bps > 0.0)) return 1;
    const double raw = std::floor(reference_bandwidth_bps / iface_bandwidth_bps);
    if (!(raw > 0.0)) return 1;
    if (raw > static_cast<double>(kMaxLinkMetric)) return kMaxLinkMetric;
    return static_cast<int>(raw);
}


// ---- the published attribute interface (spec 12) ----------------------------------------------

namespace {

using process::AttrDef;
using process::AttrValue;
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
// The eight administrative distances every `Administrative Weight` offers (spec 12.3).
const Symbols& admin_weight_symbols() {
    static const Symbols s = {{"20", 20.0},   {"90", 90.0},   {"100", 100.0}, {"110", 110.0},
                              {"115", 115.0}, {"120", 120.0}, {"170", 170.0}, {"220", 220.0}};
    return s;
}

// One override step: the attribute is read, and applied only when it differs from the default
// this model declared for it. `op_ima_obj_attr_get` needs an active process context, which is
// where `apply_attribute_overrides` is called from.
std::optional<std::int64_t> changed_int(process::ObjId obj, std::string_view name, std::int64_t decl) {
    auto v = process::kp::op_ima_obj_attr_get_int32(obj, name);
    if (!v || static_cast<std::int64_t>(*v) == decl) return std::nullopt;
    return static_cast<std::int64_t>(*v);
}
std::optional<double> changed_dbl(process::ObjId obj, std::string_view name, double decl) {
    auto v = process::kp::op_ima_obj_attr_get_dbl(obj, name);
    if (!v || *v == decl) return std::nullopt;
    return *v;
}
std::optional<std::string> changed_str(process::ObjId obj, std::string_view name, std::string_view decl) {
    auto v = process::kp::op_ima_obj_attr_get_str(obj, name);
    if (!v || *v == decl) return std::nullopt;
    return *v;
}
std::optional<std::int64_t> changed_sim_int(std::string_view name, std::int64_t decl) {
    if (!process::kp::op_ima_sim_attr_exists(name).value_or(false)) return std::nullopt;
    auto v = process::kp::op_ima_sim_attr_get_int32(name);
    if (!v || static_cast<std::int64_t>(*v) == decl) return std::nullopt;
    return static_cast<std::int64_t>(*v);
}
std::optional<double> changed_sim_dbl(std::string_view name, double decl) {
    if (!process::kp::op_ima_sim_attr_exists(name).value_or(false)) return std::nullopt;
    auto v = process::kp::op_ima_sim_attr_get_dbl(name);
    if (!v || *v == decl) return std::nullopt;
    return *v;
}
std::optional<std::string> changed_sim_str(std::string_view name, std::string_view decl) {
    if (!process::kp::op_ima_sim_attr_exists(name).value_or(false)) return std::nullopt;
    auto v = process::kp::op_ima_sim_attr_get_str(name);
    if (!v || *v == decl) return std::nullopt;
    return *v;
}

// `Process Tag` and `Redistribution.Default Metric` are strings in the tree and integers to the
// model; an unparsable value is left alone rather than silently taken as zero.
std::optional<std::int64_t> parse_int(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    if (s.empty()) return std::nullopt;
    std::int64_t v = 0;
    const char* b = s.data();
    const char* e = b + s.size();
    const auto r = std::from_chars(b, e, v);
    if (r.ec != std::errc{} || r.ptr != e) return std::nullopt;
    return v;
}

constexpr std::string_view kStartTimeDefaultSpec = "uniform (5.0, 10.0)";
constexpr std::string_view kRouterIdDefault = "Auto Assigned";
constexpr std::string_view kSpfStyleLsaDriven = "LSA Driven";
constexpr std::string_view kDefaultRouteStatusDefault = "Do not Originate";
constexpr std::string_view kMetricTypeType2 = "External Type 2";
constexpr std::string_view kNotConfigured = "Not Configured";
constexpr std::string_view kExportImportDefault = "None";

}  // namespace

const std::vector<AttrDef>& attribute_defs() {
    static const std::vector<AttrDef> defs = [] {
        const ProcessConfig p{};
        const InterfaceConfig f{};
        const OspfSetup s{};
        std::vector<AttrDef> d;
        // -- 12.1 simulation attributes ---------------------------------------------------------
        d.push_back(a_int(attr::sim_efficiency, s.sim_efficiency ? 1 : 0, "",
                          "simulation attribute: with it on, every OSPF timer goes quiet past `OSPF Stop Time`",
                          toggle_symbols()));
        d.push_back(a_dbl(attr::stop_time, s.stop_time, "seconds",
                          "simulation attribute: read only when efficiency came back enabled"));
        d.push_back(a_str(attr::rte_table_export_import, kExportImportDefault, "",
                          "simulation attribute: `Import` sends the root process to its inert state"));
        d.push_back(a_str(attr::lsp_routing_protocol, "None", "",
                          "simulation attribute: which IGP MPLS takes its topology from; no effect in this port"));
        d.push_back(a_int(attr::conf_log_limit, kDefaultLogLimit, "",
                          "simulation attribute: cap on Configuration notification-log entries"));
        d.push_back(a_int(attr::protocol_log_limit, kDefaultLogLimit, "",
                          "simulation attribute: cap on Protocol notification-log entries"));
        d.push_back(a_int(attr::results_log_limit, kDefaultLogLimit, "",
                          "simulation attribute: cap on Results entries; the reference reads it under the "
                          "configuration limit's name, this port reads its own (spec 12.1)"));
        d.push_back(a_int(attr::lowlevel_log_limit, kDefaultLogLimit, "",
                          "simulation attribute: cap on Low-Level entries; same note as the results limit"));
        d.push_back(a_dbl(attr::routing_activity_idle_timer, s.routing_activity_idle_timer, "seconds",
                          "simulation attribute: how long the convergence package waits without routing "
                          "activity before it calls the network converged"));
        // -- 12.2 the module attribute and its tables ----------------------------------------------
        d.push_back(a_str(attr::parameters, "Default", "",
                          "the compound this whole interface hangs under; exactly one row"));
        d.push_back(a_str(attr::processes, "Default", "", "one row per OSPF process of this router"));
        d.push_back(a_str(attr::interface_information, "Default", "",
                          "one row per IP interface, matched by `Name`; installed through `OspfSetup::interfaces`"));
        d.push_back(a_str(attr::loopback_interfaces, "None", "",
                          "per-loopback `Name` and `Area ID`; installed through `OspfSetup::loopbacks`"));
        // -- 12.3 process parameters ----------------------------------------------------------------
        d.push_back(a_str(attr::process_tag, "1", "", "names this set of OSPF attributes"));
        d.push_back(a_int(attr::instance_id, static_cast<std::int64_t>(p.instance_id), "",
                          "OSPFv3 instance id; read by the reference and declared in no model file (spec 12.2)"));
        d.push_back(a_str(attr::vrf_name, p.vrf_name, "",
                          "the routing and forwarding table this process is associated with"));
        d.push_back(a_int(attr::version, p.version, "", "2 or 3", {{"OSPFv2", 2.0}, {"OSPFv3", 3.0}}));
        d.push_back(a_str(attr::router_id, kRouterIdDefault, "",
                          "dotted quad, or `Auto Assigned` to take the router id IP already computed"));
        d.push_back(a_str(attr::start_time, kStartTimeDefaultSpec, "seconds",
                          "distribution the start time is drawn from, once per process at init"));
        d.push_back(a_int(attr::admin_intra_area, p.admin_intra_area, "",
                          "administrative distance of an intra-area route", admin_weight_symbols()));
        d.push_back(a_int(attr::admin_inter_area, p.admin_inter_area, "",
                          "administrative distance of an inter-area route", admin_weight_symbols()));
        d.push_back(a_int(attr::admin_external, p.admin_external, "",
                          "administrative distance of an external route", admin_weight_symbols()));
        d.push_back(a_str(attr::admin_prefix, "None", "",
                          "per-prefix administrative distances; not read on this port's v2 paths"));
        d.push_back(a_dbl(attr::reference_bandwidth, p.reference_bandwidth, "bits/sec",
                          "numerator of the auto-calculated interface cost",
                          {{"10 Mbps", 1e7}, {"100 Mbps", 1e8}, {"1000 Mbps", 1e9}}));
        d.push_back(a_str(attr::spf_style, kSpfStyleLsaDriven, "",
                          "`LSA Driven` recalculates on a topology change, `Periodic` on a timer",
                          {{"Periodic", static_cast<double>(kSpfCalcPeriodic)},
                           {"LSA Driven", static_cast<double>(kSpfCalcLsaDriven)}}));
        d.push_back(a_dbl(attr::spf_delay, p.spf_delay, "seconds",
                          "delay between the triggering LSA and the SPF run (LSA-driven only)"));
        d.push_back(a_dbl(attr::spf_hold_time, p.spf_hold_time, "seconds",
                          "shortest gap between two SPF runs, in either style"));
        d.push_back(a_str(attr::area_information, "Not Specified", "",
                          "one row per area this router knows; installed through `ProcessConfig::areas`"));
        d.push_back(a_str(attr::area_summarization, "No Address Aggregation", "",
                          "the aggregates an area border router advertises"));
        d.push_back(a_str(attr::virtual_links, "None", "",
                          "rows of `Transit Area` and `Neighbor Router ID`, with their own three timers"));
        d.push_back(a_str(attr::default_route_status, kDefaultRouteStatusDefault, "",
                          "whether this router advertises itself as the default gateway",
                          {{"Do not Originate", static_cast<double>(kDefaultRouteDoNotOriginate)},
                           {"Originate", static_cast<double>(kDefaultRouteOriginate)},
                           {"Originate Always", static_cast<double>(kDefaultRouteOriginateAlways)}}));
        d.push_back(a_int(attr::default_route_metric, 1, "",
                          "cost of the default route this router originates, and of an area's default summary",
                          {{"1", 1.0}, {"20", 20.0}}));
        d.push_back(a_str(attr::default_route_metric_type, kMetricTypeType2, "",
                          "external metric type of the originated default route",
                          {{"External Type 1", static_cast<double>(ExternalMetricType::Type1)},
                           {"External Type 2", static_cast<double>(ExternalMetricType::Type2)}}));
        d.push_back(a_str(attr::external_route_information, "None", "",
                          "static external routes this router introduces into the domain"));
        d.push_back(a_int(attr::redistribution, 0, "", "redistribute other protocols into OSPF",
                          toggle_symbols()));
        d.push_back(a_str(attr::redistribution_default_metric, kNotConfigured, "",
                          "fallback redistribution metric; the `Enabled` shorthand means 20",
                          {{"Not Configured", -1.0}, {"0", 0.0}, {"20", 20.0}}));
        d.push_back(a_str(attr::network_information, "None", "",
                          "no simulation effect, by the attribute's own help text"));
        // -- 12.4 interface row ----------------------------------------------------------------
        d.push_back(a_int(attr::intf_status, f.enabled ? 1 : 0, "",
                          "whether this interface runs OSPF; driven by IP's `Routing Protocol(s)`",
                          toggle_symbols()));
        d.push_back(a_int(attr::silent_mode, f.passive_mode ? 1 : 0, "",
                          "a passive interface is advertised and sends no Hello", toggle_symbols()));
        d.push_back(a_str(attr::intf_type, "Point To Point", "", "the OSPF network type of this interface",
                          {{"Point To Point", static_cast<double>(InterfaceType::PtToPt)},
                           {"Broadcast", static_cast<double>(InterfaceType::Broadcast)},
                           {"Non-Broadcast", static_cast<double>(InterfaceType::NonBroadcast)},
                           {"Point To Multipoint", static_cast<double>(InterfaceType::PtToMultiPt)},
                           {"MANET", static_cast<double>(InterfaceType::Manet)}}));
        d.push_back(a_int(attr::router_priority, f.router_priority, "",
                          "designated-router election priority; 0 makes the interface ineligible"));
        d.push_back(a_str(attr::area_id, "0.0.0.0", "", "the area this interface belongs to"));
        d.push_back(a_str(attr::process_tags, "1", "",
                          "which OSPF processes run here; only the first tag is used"));
        d.push_back(a_int(attr::cost, f.cost, "",
                          "cost of this interface, and of a static external route row",
                          {{"Auto Calculate", static_cast<double>(kCostAutoCalculate)}, {"1", 1.0}}));
        d.push_back(a_str(attr::te_metric, "IGP Metric", "",
                          "traffic-engineering metric; not read on the v2 LSA path"));
        d.push_back(a_dbl(attr::transmission_delay, f.transmit_delay, "seconds",
                          "added to an LSA's age when it is flooded or retransmitted"));
        d.push_back(a_dbl(attr::hello_interval, f.hello_interval, "seconds", "Hello period"));
        d.push_back(a_dbl(attr::router_dead_interval, f.router_dead_interval, "seconds",
                          "a neighbour is declared down after this long without a Hello"));
        d.push_back(a_dbl(attr::retransmission_interval, f.retransmit_interval, "seconds",
                          "period at which an unacknowledged LSA or Database Description is resent"));
        d.push_back(a_str(attr::neighbor_list, "None", "",
                          "static neighbours of an NBMA or point-to-multipoint interface; only the "
                          "address column is read, and the row's priority is the literal 1"));
        // -- 12.5 area row, 12.6 external route row -----------------------------------------------
        d.push_back(a_str(attr::area_type, "Normal", "", "normal, stub or totally stub",
                          {{"Normal", static_cast<double>(AreaType::Normal)},
                           {"Stub Area", static_cast<double>(AreaType::Stub)},
                           {"Totally Stub Area", static_cast<double>(AreaType::TotallyStub)}}));
        d.push_back(a_str(attr::dest_address, "Specify ...", "",
                          "destination of one `External Route Information` row"));
        d.push_back(a_str(attr::dest_mask, "Specify ...", "", "mask of that row",
                          {{"Class A", 8.0}, {"Class B", 16.0}, {"Class C", 24.0}}));
        d.push_back(a_str(attr::metric_type, "Type 2", "", "external metric type of that row",
                          {{"Type 1", static_cast<double>(ExternalMetricType::Type1)},
                           {"Type 2", static_cast<double>(ExternalMetricType::Type2)}}));
        d.push_back(a_str(attr::forwarding_address, "None", "",
                          "0.0.0.0 costs the route from the ASBR, anything else from the forwarding address"));
        d.push_back(a_str(attr::transit_area, "", "", "transit area of one `Virtual Links` row"));
        d.push_back(a_str(attr::neighbor_router_id, "", "", "far end of one `Virtual Links` row"));
        return d;
    }();
    return defs;
}

void apply_attribute_overrides(process::ObjId module, OspfSetup& setup) {
    const OspfSetup sd{};
    // -- the simulation attributes (12.1) ------------------------------------------------------
    if (auto v = changed_sim_int(attr::sim_efficiency, sd.sim_efficiency ? 1 : 0)) {
        setup.sim_efficiency = *v != 0;
    }
    if (auto v = changed_sim_dbl(attr::stop_time, sd.stop_time)) setup.stop_time = *v;
    if (auto v = changed_sim_str(attr::rte_table_export_import, kExportImportDefault)) {
        setup.import_rte_table = *v == "Import";
    }
    if (auto v = changed_sim_dbl(attr::routing_activity_idle_timer, sd.routing_activity_idle_timer)) {
        setup.routing_activity_idle_timer = *v;
    }
    if (auto v = changed_sim_int(attr::conf_log_limit, kDefaultLogLimit)) {
        setup.conf_log_limit = static_cast<int>(*v);
    }
    if (auto v = changed_sim_int(attr::protocol_log_limit, kDefaultLogLimit)) {
        setup.protocol_log_limit = static_cast<int>(*v);
    }
    if (auto v = changed_sim_int(attr::results_log_limit, kDefaultLogLimit)) {
        setup.results_log_limit = static_cast<int>(*v);
    }
    if (auto v = changed_sim_int(attr::lowlevel_log_limit, kDefaultLogLimit)) {
        setup.lowlevel_log_limit = static_cast<int>(*v);
    }
    // -- the process-wide scalars (12.3). The reference's tree can hold several processes; the
    // attribute interface is flat here, so what it configures is process row 0, which is the
    // only row a single-process scenario has.
    if (setup.processes.empty()) return;
    ProcessConfig& p = setup.processes.front();
    const ProcessConfig pd{};
    if (auto v = changed_str(module, attr::process_tag, "1")) {
        if (auto tag = parse_int(*v)) p.tag = static_cast<std::int32_t>(*tag);
    }
    if (auto v = changed_int(module, attr::instance_id, static_cast<std::int64_t>(pd.instance_id))) {
        if (*v >= 0 && *v <= 255) p.instance_id = static_cast<std::uint8_t>(*v);
    }
    if (auto v = changed_str(module, attr::vrf_name, pd.vrf_name)) p.vrf_name = *v;
    if (auto v = changed_int(module, attr::version, pd.version)) p.version = static_cast<int>(*v);
    if (auto v = changed_str(module, attr::router_id, kRouterIdDefault)) p.router_id_text = *v;
    if (auto v = changed_str(module, attr::start_time, kStartTimeDefaultSpec)) p.start_time_spec = *v;
    if (auto v = changed_int(module, attr::admin_intra_area, pd.admin_intra_area)) p.admin_intra_area = *v;
    if (auto v = changed_int(module, attr::admin_inter_area, pd.admin_inter_area)) p.admin_inter_area = *v;
    if (auto v = changed_int(module, attr::admin_external, pd.admin_external)) p.admin_external = *v;
    if (auto v = changed_dbl(module, attr::reference_bandwidth, pd.reference_bandwidth)) {
        p.reference_bandwidth = *v;
    }
    if (auto v = changed_str(module, attr::spf_style, kSpfStyleLsaDriven)) {
        p.spf_lsa_driven = *v != "Periodic";
    }
    if (auto v = changed_dbl(module, attr::spf_delay, pd.spf_delay)) p.spf_delay = *v;
    if (auto v = changed_dbl(module, attr::spf_hold_time, pd.spf_hold_time)) p.spf_hold_time = *v;
    if (auto v = changed_str(module, attr::default_route_status, kDefaultRouteStatusDefault)) {
        if (*v == "Originate") {
            p.default_route.status = kDefaultRouteOriginate;
        } else if (*v == "Originate Always") {
            p.default_route.status = kDefaultRouteOriginateAlways;
        } else {
            p.default_route.status = kDefaultRouteDoNotOriginate;
        }
    }
    if (auto v = changed_int(module, attr::default_route_metric, 1)) {
        p.default_route.metric = static_cast<int>(*v);
    }
    if (auto v = changed_str(module, attr::default_route_metric_type, kMetricTypeType2)) {
        p.default_route.metric_type =
            *v == "External Type 1" ? ExternalMetricType::Type1 : ExternalMetricType::Type2;
    }
    if (auto v = changed_int(module, attr::redistribution, 0)) p.redistribution.enabled = *v != 0;
    if (auto v = changed_str(module, attr::redistribution_default_metric, kNotConfigured)) {
        if (*v == "Enabled") {
            p.redistribution.default_metric = 20;
        } else if (auto n = parse_int(*v)) {
            p.redistribution.default_metric = static_cast<int>(*n);
        }
    }
}

}  // namespace netlab::ospf
