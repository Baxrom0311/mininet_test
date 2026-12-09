#include "netlab/rip/attributes.hpp"

#include <string>

#include "netlab/process/kp.hpp"

namespace netlab::rip {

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

void write_iface_row(Network& net, ObjId row, const IfaceRowConfig& f) {
    net.set_attr(row, attr::name, AttrValue{f.name});
    net.set_attr(row, attr::status, AttrValue{to_i(f.status)});
    net.set_attr(row, attr::silent_mode, AttrValue{to_i(f.silent_mode)});
    net.set_attr(row, attr::advertisement_mode, AttrValue{static_cast<std::int64_t>(f.advertisement_mode)});
    net.set_attr(row, attr::cost, AttrValue{static_cast<std::int64_t>(f.cost)});
    net.set_attr(row, attr::send_version, AttrValue{static_cast<std::int64_t>(f.send_version)});
    net.set_attr(row, attr::receive_version, AttrValue{static_cast<std::int64_t>(f.receive_version)});
    net.set_attr(row, attr::triggered_extension, AttrValue{to_i(f.triggered_extension)});
    // The two compound columns with no simulation effect exist so a configuration round-trips.
    if (auto rf = net.add_compound(row, std::string(attr::route_filters))) {
        net.set_attr(*rf, attr::send_filter, AttrValue{std::string("None")});
        net.set_attr(*rf, attr::receive_filter, AttrValue{std::string("None")});
    }
    (void)net.add_compound(row, std::string(attr::offset_lists));
}

IfaceRowConfig read_iface_row(ObjId row) {
    IfaceRowConfig f;
    f.name = get_str(row, attr::name, "N/A");
    f.status = get_int(row, attr::status, 0) != 0;
    f.silent_mode = get_int(row, attr::silent_mode, 0) != 0;
    f.advertisement_mode = static_cast<int>(
        get_int(row, attr::advertisement_mode, static_cast<std::int64_t>(AdvertiseMode::SplitHorizonWithPoisonReverse)));
    f.cost = static_cast<int>(get_int(row, attr::cost, kCostDefault));
    f.send_version =
        static_cast<int>(get_int(row, attr::send_version, static_cast<std::int64_t>(VersionMode::Default)));
    f.receive_version =
        static_cast<int>(get_int(row, attr::receive_version, static_cast<std::int64_t>(VersionMode::Default)));
    f.triggered_extension = get_int(row, attr::triggered_extension, 0) != 0;
    return f;
}

void write_iface_table(Network& net, ObjId owner, std::string_view table, const std::vector<IfaceRowConfig>& rows) {
    auto c = net.add_compound(owner, std::string(table));
    if (!c) return;
    for (const IfaceRowConfig& f : rows) {
        if (auto row = net.add_row(*c)) write_iface_row(net, *row, f);
    }
}

}  // namespace

// ---- symbol maps -------------------------------------------------------------------------------

const std::vector<std::pair<std::string, double>>& symbols_version() {
    static const std::vector<std::pair<std::string, double>> s = {{"Version 1", 1.0}, {"Version 2", 2.0}};
    return s;
}
const std::vector<std::pair<std::string, double>>& symbols_send_style() {
    static const std::vector<std::pair<std::string, double>> s = {{"Broadcast", 1.0},
                                                                  {"Broadcast & Multicast", 2.0}};
    return s;
}
const std::vector<std::pair<std::string, double>>& symbols_failure_impact() {
    static const std::vector<std::pair<std::string, double>> s = {{"Retain Route Table", 0.0},
                                                                  {"Clear Route Table", 1.0}};
    return s;
}
const std::vector<std::pair<std::string, double>>& symbols_auto_summary() {
    static const std::vector<std::pair<std::string, double>> s = {{"Disabled", 0.0}, {"Enabled", 1.0}};
    return s;
}
const std::vector<std::pair<std::string, double>>& symbols_interface_version() {
    static const std::vector<std::pair<std::string, double>> s = {
        {"None", 0.0}, {"Version1", 1.0}, {"Version2", 2.0}, {"Version1&2", 3.0}, {"Default", 4.0}};
    return s;
}
const std::vector<std::pair<std::string, double>>& symbols_advertisement_mode() {
    static const std::vector<std::pair<std::string, double>> s = {
        {"No Filtering", 0.0}, {"Split Horizon", 1.0}, {"Split Horizon with Poison Reverse", 2.0}};
    return s;
}
const std::vector<std::pair<std::string, double>>& symbols_silent_mode() {
    static const std::vector<std::pair<std::string, double>> s = {{"Disabled", 0.0}, {"Enabled", 1.0}};
    return s;
}
const std::vector<std::pair<std::string, double>>& symbols_route_invalid() {
    static const std::vector<std::pair<std::string, double>> s = {{"NOT_USED", RIPC_TIMER_INFINITY}, {"180", 180.0}};
    return s;
}
const std::vector<std::pair<std::string, double>>& symbols_flush() {
    static const std::vector<std::pair<std::string, double>> s = {
        {"NOT_USED", RIPC_TIMER_INFINITY}, {"120", 120.0}, {"240", 240.0}};
    return s;
}
const std::vector<std::pair<std::string, double>>& symbols_sim_efficiency() {
    static const std::vector<std::pair<std::string, double>> s = {{"Disabled", 0.0}, {"Enabled", 1.0}};
    return s;
}
const std::vector<std::pair<std::string, double>>& symbols_stop_time() {
    static const std::vector<std::pair<std::string, double>> s = {{"65", 65.0}, {"130", 130.0}};
    return s;
}

const std::vector<AttrDef>& attribute_defs() {
    static const std::vector<AttrDef> defs = [] {
        std::vector<AttrDef> d;
        d.push_back({std::string(kSimAttrSimEfficiency), AttrValue{static_cast<std::int64_t>(kSimEffDefault)}, "",
                     "Simulation Efficiency: switches both route timers to 1e100 and stops the update chain",
                     symbols_sim_efficiency()});
        d.push_back({std::string(kSimAttrStopTime), AttrValue{kStopTimeDefault}, "seconds",
                     "Simulation Efficiency: no RIP update is scheduled at or after this time",
                     symbols_stop_time()});
        d.push_back({std::string(attr::update_interval), AttrValue{kUpdateIntervalDefault}, "seconds",
                     "the regular-update period; no jitter",
                     {{"30", 30.0}}});
        d.push_back({std::string(attr::route_invalid), AttrValue{kRouteInvalidDefault}, "seconds",
                     "the route-invalid (timeout) timer", symbols_route_invalid()});
        d.push_back({std::string(attr::flush), AttrValue{kFlushDefault}, "seconds",
                     "absolute flush time; the garbage-collection interval is Flush - Route Invalid",
                     symbols_flush()});
        d.push_back({std::string(attr::holddown), AttrValue{kHolddownDefault}, "seconds",
                     "no effect on the simulation", {{"130", 130.0}, {"180", 180.0}}});
        d.push_back({std::string(attr::version), AttrValue{std::int64_t{1}}, "",
                     "the router-wide RIP version", symbols_version()});
        d.push_back({std::string(attr::auto_summary), AttrValue{std::int64_t{1}}, "",
                     "summarise at a major-network boundary", symbols_auto_summary()});
        d.push_back({std::string(attr::send_style), AttrValue{std::int64_t{1}}, "",
                     "consulted only for an interface whose Send Version is Version1&2",
                     symbols_send_style()});
        d.push_back({std::string(attr::failure_impact), AttrValue{std::int64_t{0}}, "",
                     "what a node failure does to the route table", symbols_failure_impact()});
        d.push_back({std::string(attr::admin_weight), AttrValue{kAdminWeightDefault}, "",
                     "the administrative distance RIP installs routes with",
                     {{"20", 20.0}, {"90", 90.0}, {"100", 100.0}, {"110", 110.0},
                      {"115", 115.0}, {"120", 120.0}, {"170", 170.0}, {"220", 220.0}}});
        d.push_back({std::string(attr::default_metric), AttrValue{std::int64_t{-1}}, "",
                     "fallback redistribution metric", {{"Not Configured", -1.0}}});
        d.push_back({std::string(attr::start_time), AttrValue{std::string(kStartTimeDefault)}, "seconds",
                     "absolute time of this instance's first regular update", {}});
        d.push_back({std::string(attr::cost), AttrValue{std::int64_t{kCostDefault}}, "",
                     "added to every metric received on this interface",
                     {{"1", 1.0}, {"2", 2.0}, {"3", 3.0}, {"4", 4.0}, {"5", 5.0}}});
        d.push_back({std::string(attr::send_version), AttrValue{std::int64_t{4}}, "",
                     "per-interface send version", symbols_interface_version()});
        d.push_back({std::string(attr::receive_version), AttrValue{std::int64_t{4}}, "",
                     "per-interface receive version", symbols_interface_version()});
        d.push_back({std::string(attr::advertisement_mode), AttrValue{std::int64_t{2}}, "",
                     "split horizon, split horizon with poison reverse, or no filtering",
                     symbols_advertisement_mode()});
        d.push_back({std::string(attr::silent_mode), AttrValue{std::int64_t{0}}, "",
                     "Enabled makes the interface Listen Only", symbols_silent_mode()});
        d.push_back({std::string(attr::triggered_extension), AttrValue{std::int64_t{0}}, "",
                     "the interface sends only the first update and triggered updates",
                     {{"Disabled", 0.0}, {"Enabled", 1.0}}});
        // The four log-message limits. Spec 18.12n: the reference reads them without declaring
        // them, so a scenario that does not define them never sees anything but the code
        // default; we declare all four with those defaults.
        d.push_back({std::string(kSimAttrConfigLogLimit), AttrValue{static_cast<std::int64_t>(kConfigLogLimitDefault)},
                     "", "cap for the configuration log handles", {}});
        d.push_back({std::string(kSimAttrProtocolLogLimit),
                     AttrValue{static_cast<std::int64_t>(kProtocolLogLimitDefault)}, "",
                     "cap for the protocol log handles", {}});
        d.push_back({std::string(kSimAttrResultsLogLimit),
                     AttrValue{static_cast<std::int64_t>(kResultsLogLimitDefault)}, "",
                     "cap for the results log handle", {}});
        d.push_back({std::string(kSimAttrLowLevelLogLimit),
                     AttrValue{static_cast<std::int64_t>(kLowLevelLogLimitDefault)}, "",
                     "cap for the low-level log handles", {}});
        return d;
    }();
    return defs;
}

// ---- writer ------------------------------------------------------------------------------------

void apply_config(Network& net, ObjId rip_module, const RipConfig& cfg) {
    net.set_attr(rip_module, "opnet rip install mask", AttrValue{to_i(cfg.deviations.opnet_rip_install_mask)});
    net.set_attr(rip_module, "opnet rip redist withdraw", AttrValue{to_i(cfg.deviations.opnet_rip_redist_withdraw)});
    auto params = net.add_compound(rip_module, std::string(attr::rip_parameters));
    if (!params) return;
    auto root = net.add_row(*params);  // child 0, which is what rip_v3 reads (spec 4.7)
    if (!root) return;
    auto procs = net.add_compound(*root, std::string(attr::process_parameters));
    if (!procs) return;
    for (const ProcessConfig& p : cfg.processes) {
        auto prow = net.add_row(*procs);
        if (!prow) continue;
        net.set_attr(*prow, attr::address_family, AttrValue{p.address_family});
        net.set_attr(*prow, attr::vrf_name, AttrValue{p.vrf_name});
        auto inner = net.add_compound(*prow, std::string(attr::process_parameters));
        if (!inner) continue;
        auto irow = net.add_row(*inner);
        if (!irow) continue;
        const ObjId pp = *irow;
        net.set_attr(pp, attr::start_time, AttrValue{p.start_time});
        if (auto t = net.add_compound(pp, std::string(attr::timers))) {
            if (auto trow = net.add_row(*t)) {
                net.set_attr(*trow, attr::update_interval, AttrValue{p.timers.update_interval});
                net.set_attr(*trow, attr::route_invalid, AttrValue{p.timers.route_invalid});
                net.set_attr(*trow, attr::flush, AttrValue{p.timers.flush});
                net.set_attr(*trow, attr::holddown, AttrValue{p.timers.holddown});
            }
        }
        net.set_attr(pp, attr::failure_impact, AttrValue{to_i(p.failure_impact_clear)});
        net.set_attr(pp, attr::version, AttrValue{static_cast<std::int64_t>(p.version)});
        net.set_attr(pp, attr::auto_summary, AttrValue{to_i(p.auto_summary)});
        net.set_attr(pp, attr::send_style, AttrValue{static_cast<std::int64_t>(p.send_style)});
        net.set_attr(pp, attr::admin_weight, AttrValue{p.admin_weight});
        (void)net.add_compound(pp, std::string(attr::network_information));              // no effect
        (void)net.add_compound(pp, std::string(attr::default_information_originate));    // no effect
        (void)net.add_compound(pp, std::string(attr::offset_lists));                     // no effect
        (void)net.add_compound(pp, std::string(attr::admin_weight_prefix));              // not implemented
        if (auto rf = net.add_compound(pp, std::string(attr::route_filters))) {
            if (auto rrow = net.add_row(*rf)) {
                net.set_attr(*rrow, attr::send_filter, AttrValue{p.send_filter});
                net.set_attr(*rrow, attr::receive_filter, AttrValue{p.receive_filter});
                (void)net.add_compound(*rrow, std::string(attr::routing_policies));
            }
        }
        if (auto rd = net.add_compound(pp, std::string(attr::redistribution))) {
            if (auto rdrow = net.add_row(*rd)) {
                net.set_attr(*rdrow, attr::default_metric,
                             AttrValue{static_cast<std::int64_t>(p.redistribution.default_metric)});
                if (auto rp = net.add_compound(*rdrow, std::string(attr::routing_protocols))) {
                    if (auto rprow = net.add_row(*rp)) {
                        for (const RedistRowConfig& r : p.redistribution.rows) {
                            auto proto = net.add_compound(*rprow, r.protocol);
                            if (!proto) continue;
                            auto prow2 = net.add_row(*proto);
                            if (!prow2) continue;
                            net.set_attr(*prow2, attr::redistribution, AttrValue{to_i(r.enabled)});
                            net.set_attr(*prow2, attr::metric, AttrValue{static_cast<std::int64_t>(r.metric)});
                            net.set_attr(*prow2, attr::route_map, AttrValue{r.route_map});
                            net.set_attr(*prow2, attr::route_filter, AttrValue{r.route_filter});
                            net.set_attr(*prow2, attr::redistribution_type,
                                         AttrValue{static_cast<std::int64_t>(r.bgp_type)});
                            net.set_attr(*prow2, attr::as_number, AttrValue{r.as_number});
                            net.set_attr(*prow2, attr::process_tag, AttrValue{r.process_tag});
                        }
                    }
                }
            }
        }
    }
    write_iface_table(net, *root, attr::interface_information, cfg.interfaces);
    write_iface_table(net, *root, attr::subinterface_information, cfg.subinterfaces);
    write_iface_table(net, *root, attr::aggregate_interfaces, cfg.aggregates);
    write_iface_table(net, *root, attr::tunnel_interfaces, cfg.tunnels);
}

// ---- reader ------------------------------------------------------------------------------------

RipConfig read_config(ObjId rip_module) {
    RipConfig cfg;
    cfg.processes.clear();
    cfg.deviations.opnet_rip_install_mask = get_int(rip_module, "opnet rip install mask", 0) != 0;
    cfg.deviations.opnet_rip_redist_withdraw = get_int(rip_module, "opnet rip redist withdraw", 0) != 0;
    const auto params = rows_of(rip_module, attr::rip_parameters);
    if (params.empty()) return cfg;
    const ObjId root = params.front();
    for (const ObjId prow : rows_of(root, attr::process_parameters)) {
        ProcessConfig p;
        p.address_family = get_str(prow, attr::address_family, "IPv4 - Any");
        p.vrf_name = get_str(prow, attr::vrf_name, std::string(kVrfNameGlobal));
        const auto inner = rows_of(prow, attr::process_parameters);
        if (inner.empty()) {
            cfg.processes.push_back(p);
            continue;
        }
        const ObjId pp = inner.front();
        p.start_time = get_str(pp, attr::start_time, std::string(kStartTimeDefault));
        const auto trows = rows_of(pp, attr::timers);
        if (!trows.empty()) {
            const ObjId t = trows.front();
            p.timers.update_interval = get_dbl(t, attr::update_interval, kUpdateIntervalDefault);
            p.timers.route_invalid = get_dbl(t, attr::route_invalid, kRouteInvalidDefault);
            p.timers.flush = get_dbl(t, attr::flush, kFlushDefault);
            p.timers.holddown = get_dbl(t, attr::holddown, kHolddownDefault);
        }
        p.failure_impact_clear = get_int(pp, attr::failure_impact, 0) != 0;
        p.version = static_cast<int>(get_int(pp, attr::version, 1));
        p.auto_summary = get_int(pp, attr::auto_summary, 1) != 0;
        p.send_style = static_cast<int>(get_int(pp, attr::send_style, 1));
        p.admin_weight = get_int(pp, attr::admin_weight, kAdminWeightDefault);
        const auto frows = rows_of(pp, attr::route_filters);
        if (!frows.empty()) {
            p.send_filter = get_str(frows.front(), attr::send_filter, "None");
            p.receive_filter = get_str(frows.front(), attr::receive_filter, "None");
        }
        const auto rdrows = rows_of(pp, attr::redistribution);
        if (!rdrows.empty()) {
            const ObjId rd = rdrows.front();
            p.redistribution.default_metric =
                static_cast<int>(get_int(rd, attr::default_metric, kDefaultMetricNotConfigured));
            const auto rprows = rows_of(rd, attr::routing_protocols);
            if (!rprows.empty()) {
                // Every compound child of the `Routing Protocols` row is one source protocol.
                const ObjId rp = rprows.front();
                const int n = op_topo_child_count(rp, OPC_OBJTYPE_GENERIC).value_or(0);
                for (int k = 0; k < n; ++k) {
                    auto proto = op_topo_child(rp, OPC_OBJTYPE_GENERIC, k);
                    if (!proto) continue;
                    Network* net = op_kp_network();
                    if (net == nullptr) continue;
                    RedistRowConfig r;
                    r.protocol = net->object(*proto).name;
                    const int rows = op_topo_child_count(*proto, OPC_OBJTYPE_GENERIC).value_or(0);
                    if (rows == 0) continue;
                    auto row = op_topo_child(*proto, OPC_OBJTYPE_GENERIC, 0);
                    if (!row) continue;
                    r.enabled = get_int(*row, attr::redistribution, 0) != 0;
                    r.metric = static_cast<int>(get_int(*row, attr::metric, kDefaultMetricNotConfigured));
                    r.route_map = get_str(*row, attr::route_map, "None");
                    r.route_filter = get_str(*row, attr::route_filter, "None");
                    r.bgp_type = static_cast<int>(get_int(*row, attr::redistribution_type, 0));
                    r.as_number = get_int(*row, attr::as_number, -1);
                    r.process_tag = get_str(*row, attr::process_tag);
                    p.redistribution.rows.push_back(std::move(r));
                }
            }
        }
        cfg.processes.push_back(std::move(p));
    }
    for (const ObjId row : rows_of(root, attr::interface_information)) cfg.interfaces.push_back(read_iface_row(row));
    for (const ObjId row : rows_of(root, attr::subinterface_information)) {
        cfg.subinterfaces.push_back(read_iface_row(row));
    }
    for (const ObjId row : rows_of(root, attr::aggregate_interfaces)) cfg.aggregates.push_back(read_iface_row(row));
    for (const ObjId row : rows_of(root, attr::tunnel_interfaces)) cfg.tunnels.push_back(read_iface_row(row));
    return cfg;
}

void apply_sim_attr_defaults(Network& net) {
    net.set_sim_attr(kSimAttrSimEfficiency, AttrValue{static_cast<std::int64_t>(kSimEffDefault)});
    net.set_sim_attr(kSimAttrStopTime, AttrValue{kStopTimeDefault});
    net.set_sim_attr(kSimAttrConfigLogLimit, AttrValue{static_cast<std::int64_t>(kConfigLogLimitDefault)});
    net.set_sim_attr(kSimAttrProtocolLogLimit, AttrValue{static_cast<std::int64_t>(kProtocolLogLimitDefault)});
    net.set_sim_attr(kSimAttrResultsLogLimit, AttrValue{static_cast<std::int64_t>(kResultsLogLimitDefault)});
    net.set_sim_attr(kSimAttrLowLevelLogLimit, AttrValue{static_cast<std::int64_t>(kLowLevelLogLimitDefault)});
}

void disable_sim_efficiency(Network& net) {
    net.set_sim_attr(kSimAttrSimEfficiency, AttrValue{static_cast<std::int64_t>(SimEffMode::Disabled)});
}

}  // namespace netlab::rip
