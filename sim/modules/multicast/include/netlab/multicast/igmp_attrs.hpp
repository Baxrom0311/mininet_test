#pragma once
// The IGMP attribute trees and the derived timers (spec 9.2, 9.4, 9.5, 22.7).
//
// Two independent trees: the host side (two attributes on the `ip_igmp_host` process model) and
// the router side (`IP Multicasting -> IGMP Parameters` with a router-wide `Timers` group and a
// per-interface `Interface Information` list, each row with its own `Timers`, `Membership
// Groups` and `Subinterface Information`). Plus one simulation attribute, `IGMP Sim Efficiency`,
// read by both sides.
//
// Every timer exists twice; the per-interface value is read first and `-2`
// (`Same as Router-Wide Setting`) falls back to the router-wide value. `-1` (`Auto-Calculate`)
// then resolves through the formulas of spec 9.4. All of the resolved values are integers, as
// the model stores them, so `Query Interval / 4` truncates.
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/netaddr/ipv4.hpp"
#include "netlab/multicast/types.hpp"

namespace netlab::multicast {

// ---- the attribute names (spec 9.2, 9.3, 15.5) ------------------------------------------------
// The reference's own names, for the two attributes a scenario can set on the module and the two
// simulation attributes. They are constants so that the declaration in `FsmDef::attributes` and
// the reader can never drift apart.
namespace attr_name {
inline constexpr std::string_view igmp_parameters = "IGMP Parameters";
inline constexpr std::string_view robustness_variable = "Robustness Variable";
inline constexpr std::string_view unsolicited_report_interval = "Unsolicited Report Interval";
inline constexpr std::string_view igmp_sim_efficiency = "IGMP Sim Efficiency";
inline constexpr std::string_view pim_sm_sim_efficiency = "PIM-SM Sim Efficiency";
}  // namespace attr_name

// ---- host side (spec 9.2) --------------------------------------------------------------------
struct IgmpHostAttrs {
    std::int32_t robustness = 2;                 // `Robustness Variable`
    double unsolicited_report_interval = 10.0;   // `Unsolicited Report Interval`, seconds
};

// ---- router side: the raw attribute values (spec 9.4) ----------------------------------------
// `router_wide_defaults()` and `per_interface_defaults()` produce exactly the two default sets
// the binary attribute records hold.
struct IgmpTimerAttrs {
    std::int32_t robustness = 2;                              // --
    std::int32_t query_interval = 60;                         // seconds
    std::int32_t query_response_time = 10;                    // seconds
    std::int32_t querier_timeout = 120;                       // seconds (a LITERAL default)
    std::int32_t startup_query_interval = kIgmpAutoCalculate;  // seconds
    std::int32_t startup_query_count = kIgmpAutoCalculate;     // --
    std::int32_t last_member_query_interval = 1000;            // MILLISECONDS
    // A LITERAL 2, like `Robustness Variable` and `Querier Timeout`: its binary record holds the
    // value 2 with no symbolic label, so the router-wide default is not `Auto-Calculate`
    // (correction 29.16). `kIgmpAutoCalculate` still resolves to the robustness variable when a
    // user selects it.
    std::int32_t last_member_query_count = 2;  // --
    std::int32_t group_membership_interval = kIgmpAutoCalculate;  // seconds

    static IgmpTimerAttrs router_wide_defaults() { return {}; }
    // Every per-interface (and per-subinterface) timer defaults to `Same as Router-Wide Setting`.
    static IgmpTimerAttrs per_interface_defaults() {
        IgmpTimerAttrs a;
        a.robustness = kIgmpAsRouterWide;
        a.query_interval = kIgmpAsRouterWide;
        a.query_response_time = kIgmpAsRouterWide;
        a.querier_timeout = kIgmpAsRouterWide;
        a.startup_query_interval = kIgmpAsRouterWide;
        a.startup_query_count = kIgmpAsRouterWide;
        a.last_member_query_interval = kIgmpAsRouterWide;
        a.last_member_query_count = kIgmpAsRouterWide;
        a.group_membership_interval = kIgmpAsRouterWide;
        return a;
    }
};

// One `Subinterface Information` row (spec 9.1); it carries the same attribute set as a row of
// `Interface Information`.
struct IgmpSubifaceRow {
    std::string name;
    bool status = true;
    IgmpTimerAttrs timers = IgmpTimerAttrs::per_interface_defaults();
    std::vector<netaddr::Ipv4Address> membership_groups;
};

struct IgmpIfaceRow {
    std::string name;
    bool status = true;  // `IGMP Parameters -> Interface Information -> <name> -> Status`
    IgmpTimerAttrs timers = IgmpTimerAttrs::per_interface_defaults();
    // `Membership Groups`: static memberships of this interface. A syntactically invalid address
    // is skipped silently at configuration time, so this list holds parsed addresses only
    // (spec 9.5).
    std::vector<netaddr::Ipv4Address> membership_groups;
    std::vector<IgmpSubifaceRow> subifaces;
};

struct IgmpRouterAttrs {
    IgmpTimerAttrs router_wide = IgmpTimerAttrs::router_wide_defaults();
    std::vector<IgmpIfaceRow> ifaces;
};

// ---- the resolved values one interface process uses ------------------------------------------
struct IgmpTimers {
    std::int32_t robustness = 2;
    std::int32_t query_interval = 60;                 // seconds
    std::int32_t query_response_time = 10;            // seconds
    std::int32_t querier_timeout = 120;               // seconds
    std::int32_t startup_query_interval = 15;         // seconds
    std::int32_t startup_query_count = 2;
    std::int32_t last_member_query_interval = 1000;   // MILLISECONDS
    std::int32_t last_member_query_count = 2;
    std::int32_t group_membership_interval = 130;     // seconds
    // The static memberships of the interface the timers were read for (spec 9.5).
    std::vector<netaddr::Ipv4Address> membership_groups;
    // Set when `Query Response Time` exceeded `Query Interval` and was clamped down to it; the
    // model writes a configuration warning in that case (spec 9.4).
    bool response_time_clamped = false;

    // The shortened group timer used after a leave (spec 12.3):
    //     timer* = (Last Member Query Interval / 1000) * Last Member Query Count
    double timer_star() const {
        return (static_cast<double>(last_member_query_interval) / 1000.0) *
               static_cast<double>(last_member_query_count);
    }
    // The retransmit period of the last-member query procedure, in seconds.
    double last_member_query_seconds() const { return static_cast<double>(last_member_query_interval) / 1000.0; }
};

// Resolves one interface's timers. `row` is the matching `Interface Information` row, or nullptr
// when no row matched the interface name at all -- in which case EVERY timer is read from the
// router-wide group directly, including the ones whose per-interface default is
// `Same as Router-Wide Setting` (spec 9.4, the `OPC_OBJID_INVALID` reset).
//
// `sub` optionally names a `Subinterface Information` row of `row`, which is matched the same
// way and takes precedence over the interface row.
IgmpTimers resolve_igmp_timers(const IgmpTimerAttrs& router_wide, const IgmpIfaceRow* row,
                               const IgmpSubifaceRow* sub = nullptr);

// Finds the row whose `Name` equals `intf_name`, or nullptr. Rows are matched in order, and a
// subinterface row of any interface row matches too (spec 9.4); `sub_out` receives it.
const IgmpIfaceRow* find_igmp_row(const IgmpRouterAttrs& attrs, std::string_view intf_name,
                                  const IgmpSubifaceRow** sub_out = nullptr);

// True when `intf_name` has IGMP enabled: a matching row (or subinterface row) whose `Status` is
// set. An interface with no row at all is NOT IGMP enabled (spec 2.1).
bool igmp_iface_enabled(const IgmpRouterAttrs& attrs, std::string_view intf_name);

}  // namespace netlab::multicast
