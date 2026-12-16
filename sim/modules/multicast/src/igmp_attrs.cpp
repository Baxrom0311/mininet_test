#include "netlab/multicast/igmp_attrs.hpp"

#include "netlab/multicast/node.hpp"
#include "netlab/process/kp.hpp"

namespace netlab::multicast {

namespace {

// One timer's value: the per-interface (or per-subinterface) value unless it is
// `Same as Router-Wide Setting`.
std::int32_t pick(std::int32_t per_iface, std::int32_t router_wide) {
    return per_iface == kIgmpAsRouterWide ? router_wide : per_iface;
}

}  // namespace

IgmpTimers resolve_igmp_timers(const IgmpTimerAttrs& router_wide, const IgmpIfaceRow* row,
                               const IgmpSubifaceRow* sub) {
    // No matching row: read every timer from the router-wide group directly.
    const IgmpTimerAttrs& src = sub != nullptr ? sub->timers : (row != nullptr ? row->timers : router_wide);
    const bool have_row = row != nullptr || sub != nullptr;

    IgmpTimers t;
    t.robustness = have_row ? pick(src.robustness, router_wide.robustness) : router_wide.robustness;
    t.query_interval = have_row ? pick(src.query_interval, router_wide.query_interval) : router_wide.query_interval;
    t.query_response_time =
        have_row ? pick(src.query_response_time, router_wide.query_response_time) : router_wide.query_response_time;

    // `Query Response Time` greater than `Query Interval` is clamped down to it, with a
    // configuration warning (spec 9.4).
    if (t.query_response_time > t.query_interval) {
        t.query_response_time = t.query_interval;
        t.response_time_clamped = true;
    }

    t.querier_timeout = have_row ? pick(src.querier_timeout, router_wide.querier_timeout) : router_wide.querier_timeout;
    t.startup_query_interval = have_row ? pick(src.startup_query_interval, router_wide.startup_query_interval)
                                        : router_wide.startup_query_interval;
    t.startup_query_count =
        have_row ? pick(src.startup_query_count, router_wide.startup_query_count) : router_wide.startup_query_count;
    t.last_member_query_interval = have_row ? pick(src.last_member_query_interval, router_wide.last_member_query_interval)
                                            : router_wide.last_member_query_interval;
    t.last_member_query_count = have_row ? pick(src.last_member_query_count, router_wide.last_member_query_count)
                                         : router_wide.last_member_query_count;
    t.group_membership_interval = have_row ? pick(src.group_membership_interval, router_wide.group_membership_interval)
                                           : router_wide.group_membership_interval;

    // `Auto-Calculate` resolution. Every result is an integer, computed with an integer cast
    // after a floating-point expression (spec 9.4).
    const double robustness = static_cast<double>(t.robustness);
    const double interval = static_cast<double>(t.query_interval);
    const double response = static_cast<double>(t.query_response_time);
    if (t.querier_timeout == kIgmpAutoCalculate)
        t.querier_timeout = static_cast<std::int32_t>(robustness * interval + response / 2.0);
    if (t.startup_query_interval == kIgmpAutoCalculate)
        t.startup_query_interval = static_cast<std::int32_t>(interval / 4.0);
    if (t.startup_query_count == kIgmpAutoCalculate) t.startup_query_count = t.robustness;
    if (t.last_member_query_count == kIgmpAutoCalculate) t.last_member_query_count = t.robustness;
    if (t.group_membership_interval == kIgmpAutoCalculate)
        t.group_membership_interval = static_cast<std::int32_t>(robustness * interval + response);

    if (sub != nullptr) {
        t.membership_groups = sub->membership_groups;
    } else if (row != nullptr) {
        t.membership_groups = row->membership_groups;
    }
    return t;
}

const IgmpIfaceRow* find_igmp_row(const IgmpRouterAttrs& attrs, std::string_view intf_name,
                                  const IgmpSubifaceRow** sub_out) {
    if (sub_out != nullptr) *sub_out = nullptr;
    for (const IgmpIfaceRow& row : attrs.ifaces) {
        if (row.name == intf_name) return &row;
        for (const IgmpSubifaceRow& sub : row.subifaces) {
            if (sub.name != intf_name) continue;
            if (sub_out != nullptr) *sub_out = &sub;
            return &row;
        }
    }
    return nullptr;
}

bool igmp_iface_enabled(const IgmpRouterAttrs& attrs, std::string_view intf_name) {
    const IgmpSubifaceRow* sub = nullptr;
    const IgmpIfaceRow* row = find_igmp_row(attrs, intf_name, &sub);
    if (row == nullptr) return false;
    if (sub != nullptr) return sub->status;
    return row->status;
}


// ---- the published attribute interfaces (spec 9.2, 9.3, 15.5) ----------------------------------

namespace {

using process::AttrDef;
using process::AttrValue;
using Symbols = std::vector<std::pair<std::string, double>>;

Symbols toggle_symbols() { return {{"Disabled", 0.0}, {"Enabled", 1.0}}; }

}  // namespace

// The two names of `IGMP Parameters` on `ip_igmp_host`, and the simulation attributes. They are
// constants rather than string literals at the call sites so that the declaration and the
// override below can never name different attributes.
const std::vector<AttrDef>& igmp_host_attribute_defs() {
    static const std::vector<AttrDef> defs = [] {
        const IgmpHostAttrs host{};
        std::vector<AttrDef> d;
        d.push_back(AttrDef{std::string(attr_name::robustness_variable),
                            AttrValue{static_cast<std::int64_t>(host.robustness)}, "",
                            "IGMP tolerates this many lost packets less one; raises the unsolicited report count",
                            {}});
        d.push_back(AttrDef{std::string(attr_name::unsolicited_report_interval),
                            AttrValue{host.unsolicited_report_interval}, "seconds",
                            "gap between the repetitions of a host's initial report of a membership", {}});
        d.push_back(AttrDef{std::string(attr_name::igmp_sim_efficiency), AttrValue{std::int64_t{1}}, "",
                            "simulation attribute: with it enabled an IGMP query and an unsolicited report are "
                            "sent once instead of periodically",
                            toggle_symbols()});
        return d;
    }();
    return defs;
}

const std::vector<AttrDef>& pim_sm_attribute_defs() {
    static const std::vector<AttrDef> defs = [] {
        std::vector<AttrDef> d;
        d.push_back(AttrDef{std::string(attr_name::pim_sm_sim_efficiency), AttrValue{std::int64_t{1}}, "",
                            "simulation attribute: with it enabled every periodic PIM-SM message is sent once, "
                            "at the start of the run, instead of on its timer",
                            toggle_symbols()});
        return d;
    }();
    return defs;
}

void apply_attribute_overrides(process::ObjId module, McastSetup& setup) {
    namespace kp = netlab::process::kp;
    const IgmpHostAttrs host_defaults{};

    // `IGMP Parameters` lives on the module the host child runs in, as the reference promotes it
    // from `ip_igmp_host` to the IP module.
    if (auto v = kp::op_ima_obj_attr_get_int32(module, attr_name::robustness_variable)) {
        if (*v != host_defaults.robustness) setup.igmp_host.robustness = *v;
    }
    if (auto v = kp::op_ima_obj_attr_get_dbl(module, attr_name::unsolicited_report_interval)) {
        if (*v != host_defaults.unsolicited_report_interval) setup.igmp_host.unsolicited_report_interval = *v;
    }
    // The two efficiency switches are simulation attributes in the reference, and are read as
    // such here: `Network::set_sim_attr` is what sets them.
    if (kp::op_ima_sim_attr_exists(attr_name::igmp_sim_efficiency).value_or(false)) {
        if (auto v = kp::op_ima_sim_attr_get_int32(attr_name::igmp_sim_efficiency)) {
            if (*v == 0) setup.igmp_sim_efficiency = false;
        }
    }
    if (kp::op_ima_sim_attr_exists(attr_name::pim_sm_sim_efficiency).value_or(false)) {
        if (auto v = kp::op_ima_sim_attr_get_int32(attr_name::pim_sm_sim_efficiency)) {
            if (*v == 0) setup.pim_sim_efficiency = false;
        }
    }
}

}  // namespace netlab::multicast
