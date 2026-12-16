// The IGMP attribute trees, the two magic values and the auto-calculate formulas
// (spec 9.2, 9.4, 9.5, 22.7).
#include <catch2/catch_test_macros.hpp>

#include <variant>
#include <vector>

#include "netlab/multicast/custom_mrp.hpp"
#include "netlab/multicast/igmp.hpp"
#include "netlab/multicast/igmp_attrs.hpp"
#include "netlab/multicast/node.hpp"
#include "netlab/multicast/pim.hpp"

using namespace netlab::multicast;
using netlab::netaddr::Ipv4Address;

namespace {
Ipv4Address a4(std::string_view s) { return *Ipv4Address::parse(s); }
}  // namespace

TEST_CASE("the host defaults are robustness 2 and a 10 s unsolicited report interval") {
    const IgmpHostAttrs h;
    CHECK(h.robustness == 2);
    CHECK(h.unsolicited_report_interval == 10.0);
}

TEST_CASE("the two magic values are -1 Auto-Calculate and -2 Same as Router-Wide Setting") {
    CHECK(kIgmpAutoCalculate == -1);
    CHECK(kIgmpAsRouterWide == -2);
}

TEST_CASE("the router-wide defaults are the literals the binary records hold") {
    const IgmpTimerAttrs a = IgmpTimerAttrs::router_wide_defaults();
    CHECK(a.robustness == 2);
    CHECK(a.query_interval == 60);
    CHECK(a.query_response_time == 10);
    // A LITERAL 120, not the auto-calculated 125 (spec 9.4, 28.2).
    CHECK(a.querier_timeout == 120);
    CHECK(a.startup_query_interval == kIgmpAutoCalculate);
    CHECK(a.startup_query_count == kIgmpAutoCalculate);
    CHECK(a.last_member_query_interval == 1000);
    // A LITERAL 2 as well: three of the nine records are labelled `Auto-Calculate`, and this is
    // not one of them (correction 29.16).
    CHECK(a.last_member_query_count == 2);
    CHECK(a.group_membership_interval == kIgmpAutoCalculate);
}

TEST_CASE("every per-interface timer defaults to Same as Router-Wide Setting") {
    const IgmpTimerAttrs a = IgmpTimerAttrs::per_interface_defaults();
    CHECK(a.robustness == kIgmpAsRouterWide);
    CHECK(a.query_interval == kIgmpAsRouterWide);
    CHECK(a.query_response_time == kIgmpAsRouterWide);
    CHECK(a.querier_timeout == kIgmpAsRouterWide);
    CHECK(a.startup_query_interval == kIgmpAsRouterWide);
    CHECK(a.startup_query_count == kIgmpAsRouterWide);
    CHECK(a.last_member_query_interval == kIgmpAsRouterWide);
    CHECK(a.last_member_query_count == kIgmpAsRouterWide);
    CHECK(a.group_membership_interval == kIgmpAsRouterWide);
}

TEST_CASE("the derived defaults a router actually uses (spec 9.4 table)") {
    IgmpIfaceRow row;
    row.name = "IF0";
    const IgmpTimers t = resolve_igmp_timers(IgmpTimerAttrs::router_wide_defaults(), &row);
    CHECK(t.robustness == 2);
    CHECK(t.query_interval == 60);
    CHECK(t.query_response_time == 10);
    CHECK(t.querier_timeout == 120);            // the literal default wins
    CHECK(t.startup_query_interval == 15);      // Query Interval / 4
    CHECK(t.startup_query_count == 2);          // = Robustness Variable
    CHECK(t.last_member_query_interval == 1000);
    CHECK(t.last_member_query_count == 2);      // = Robustness Variable
    CHECK(t.group_membership_interval == 130);  // 2 * 60 + 10
    CHECK(t.timer_star() == 2.0);               // (1000/1000) * 2
    CHECK(t.last_member_query_seconds() == 1.0);
    CHECK_FALSE(t.response_time_clamped);
}

TEST_CASE("the querier timeout auto-calculates to 125 s when asked to") {
    IgmpTimerAttrs rw = IgmpTimerAttrs::router_wide_defaults();
    rw.querier_timeout = kIgmpAutoCalculate;
    IgmpIfaceRow row;
    const IgmpTimers t = resolve_igmp_timers(rw, &row);
    CHECK(t.querier_timeout == 125);  // 2 * 60 + 10/2
}

TEST_CASE("the auto-calculated timers truncate to integers") {
    IgmpTimerAttrs rw = IgmpTimerAttrs::router_wide_defaults();
    rw.query_interval = 61;   // /4 = 15.25 -> 15
    rw.query_response_time = 7;
    rw.querier_timeout = kIgmpAutoCalculate;  // 2*61 + 3.5 = 125.5 -> 125
    IgmpIfaceRow row;
    const IgmpTimers t = resolve_igmp_timers(rw, &row);
    CHECK(t.startup_query_interval == 15);
    CHECK(t.querier_timeout == 125);
    CHECK(t.group_membership_interval == 129);  // 2*61 + 7
    rw.query_interval = 3;                      // /4 = 0.75 -> 0
    const IgmpTimers u = resolve_igmp_timers(rw, &row);
    CHECK(u.startup_query_interval == 0);
}

TEST_CASE("a per-interface value overrides the router-wide one, -2 falls back") {
    IgmpTimerAttrs rw = IgmpTimerAttrs::router_wide_defaults();
    rw.query_interval = 90;
    IgmpIfaceRow row;
    row.timers.query_interval = 30;                  // explicit per-interface value
    row.timers.query_response_time = kIgmpAsRouterWide;  // falls back to 10
    const IgmpTimers t = resolve_igmp_timers(rw, &row);
    CHECK(t.query_interval == 30);
    CHECK(t.query_response_time == 10);
    CHECK(t.startup_query_interval == 7);        // 30 / 4 = 7.5 -> 7
    CHECK(t.group_membership_interval == 70);    // 2 * 30 + 10
}

TEST_CASE("the robustness variable resolves -2 like every other timer (deviation 26.4f)") {
    // OPNET guards the router-wide fallback for `Robustness Variable` with an uninitialised
    // field, so a per-interface value of -2 may or may not resolve. We always resolve it.
    IgmpTimerAttrs rw = IgmpTimerAttrs::router_wide_defaults();
    rw.robustness = 3;
    IgmpIfaceRow row;
    row.timers.robustness = kIgmpAsRouterWide;
    const IgmpTimers t = resolve_igmp_timers(rw, &row);
    CHECK(t.robustness == 3);
    CHECK(t.startup_query_count == 3);
    // `Last Member Query Count` does NOT follow the robustness variable unless it is explicitly
    // set to `Auto-Calculate`: its default is the literal 2 (correction 29.16).
    CHECK(t.last_member_query_count == 2);
    CHECK(t.timer_star() == 2.0);
    CHECK(t.group_membership_interval == 190);  // 3 * 60 + 10
}

TEST_CASE("Last Member Query Count follows the robustness variable only when asked to") {
    IgmpTimerAttrs rw = IgmpTimerAttrs::router_wide_defaults();
    rw.robustness = 3;
    rw.last_member_query_count = kIgmpAutoCalculate;
    IgmpIfaceRow row;
    row.name = "IF0";
    const IgmpTimers t = resolve_igmp_timers(rw, &row);
    CHECK(t.last_member_query_count == 3);
    CHECK(t.timer_star() == 3.0);
}

TEST_CASE("Query Response Time above Query Interval is clamped down with a warning") {
    IgmpTimerAttrs rw = IgmpTimerAttrs::router_wide_defaults();
    rw.query_interval = 5;
    rw.query_response_time = 10;
    IgmpIfaceRow row;
    const IgmpTimers t = resolve_igmp_timers(rw, &row);
    CHECK(t.query_response_time == 5);
    CHECK(t.response_time_clamped);
    CHECK(t.group_membership_interval == 15);  // 2 * 5 + 5, computed from the clamped value
}

TEST_CASE("no matching interface row reads every timer from the router-wide group") {
    IgmpTimerAttrs rw = IgmpTimerAttrs::router_wide_defaults();
    rw.query_interval = 45;
    const IgmpTimers t = resolve_igmp_timers(rw, nullptr);
    CHECK(t.query_interval == 45);
    CHECK(t.querier_timeout == 120);
    CHECK(t.startup_query_interval == 11);  // 45 / 4 = 11.25 -> 11
}

TEST_CASE("a subinterface row takes precedence over its interface row") {
    IgmpRouterAttrs attrs;
    IgmpIfaceRow row;
    row.name = "IF0";
    row.timers.query_interval = 30;
    IgmpSubifaceRow sub;
    sub.name = "IF0.1";
    sub.timers.query_interval = 20;
    row.subifaces.push_back(sub);
    attrs.ifaces.push_back(row);

    const IgmpSubifaceRow* found_sub = nullptr;
    const IgmpIfaceRow* found = find_igmp_row(attrs, "IF0.1", &found_sub);
    REQUIRE(found != nullptr);
    REQUIRE(found_sub != nullptr);
    const IgmpTimers t = resolve_igmp_timers(attrs.router_wide, found, found_sub);
    CHECK(t.query_interval == 20);

    found_sub = nullptr;
    found = find_igmp_row(attrs, "IF0", &found_sub);
    REQUIRE(found != nullptr);
    CHECK(found_sub == nullptr);
    CHECK(resolve_igmp_timers(attrs.router_wide, found, found_sub).query_interval == 30);

    CHECK(find_igmp_row(attrs, "IF9") == nullptr);
}

TEST_CASE("an interface is IGMP enabled only through a matching row whose Status is set") {
    IgmpRouterAttrs attrs;
    IgmpIfaceRow row;
    row.name = "IF0";
    row.status = true;
    IgmpIfaceRow off;
    off.name = "IF1";
    off.status = false;
    IgmpSubifaceRow sub;
    sub.name = "IF1.1";
    sub.status = true;
    off.subifaces.push_back(sub);
    attrs.ifaces = {row, off};
    CHECK(igmp_iface_enabled(attrs, "IF0"));
    CHECK_FALSE(igmp_iface_enabled(attrs, "IF1"));
    CHECK(igmp_iface_enabled(attrs, "IF1.1"));
    CHECK_FALSE(igmp_iface_enabled(attrs, "IF2"));
}

TEST_CASE("static membership groups travel with the resolved timers (spec 9.5)") {
    IgmpIfaceRow row;
    row.name = "IF0";
    row.membership_groups = {a4("225.2.2.2"), a4("225.3.3.3")};
    const IgmpTimers t = resolve_igmp_timers(IgmpTimerAttrs::router_wide_defaults(), &row);
    REQUIRE(t.membership_groups.size() == 2);
    CHECK(t.membership_groups[0] == a4("225.2.2.2"));
    CHECK(t.membership_groups[1] == a4("225.3.3.3"));
}

// ---- the published attribute interface (spec 9.2, 9.3, 15.5) -----------------------------------

TEST_CASE("the two models with a reference attribute interface publish it, the other four do not") {
    const std::vector<netlab::process::AttrDef>& host = igmp_host_attribute_defs();
    REQUIRE(host.size() == 3);
    CHECK(host[0].name == attr_name::robustness_variable);
    CHECK(std::get<std::int64_t>(host[0].default_value) == IgmpHostAttrs{}.robustness);
    CHECK(host[1].name == attr_name::unsolicited_report_interval);
    CHECK(std::get<double>(host[1].default_value) == IgmpHostAttrs{}.unsolicited_report_interval);
    CHECK(host[1].units == "seconds");
    CHECK(host[2].name == attr_name::igmp_sim_efficiency);
    CHECK(std::get<std::int64_t>(host[2].default_value) == 1);
    CHECK(host[2].symbols.size() == 2);
    for (const netlab::process::AttrDef& a : host) CHECK_FALSE(a.doc.empty());

    const std::vector<netlab::process::AttrDef>& pim = pim_sm_attribute_defs();
    REQUIRE(pim.size() == 1);
    CHECK(pim[0].name == attr_name::pim_sm_sim_efficiency);
    CHECK(std::get<std::int64_t>(pim[0].default_value) == 1);

    CHECK(IgmpHost::table().attributes.size() == 3);
    CHECK(PimSm::table().attributes.size() == 1);
    // The four models whose reference `.pr.m` declares no attribute of its own.
    CHECK(McastDispatch::table().attributes.empty());
    CHECK(IgmpRouterIface::table().attributes.empty());
    CHECK(IgmpRouterGroup::table().attributes.empty());
    CHECK(CustomMrp::table().attributes.empty());
}
