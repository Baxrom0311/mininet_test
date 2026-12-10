#include "netlab/multicast/igmp_attrs.hpp"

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

}  // namespace netlab::multicast
