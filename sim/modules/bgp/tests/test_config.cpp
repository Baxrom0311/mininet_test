// spec-bgp.md section 15: the attribute names, defaults and the resolution rules.
#include <algorithm>
#include <catch2/catch_test_macros.hpp>

#include "bgpfix.hpp"
#include "netlab/bgp/config.hpp"

using namespace netlab::bgp;
using namespace netlab::bgp::testing;

namespace {

const process::AttrDef* find_attr(const std::vector<process::AttrDef>& defs, std::string_view name) {
    const auto it = std::find_if(defs.begin(), defs.end(),
                                 [name](const process::AttrDef& d) { return d.name == name; });
    return it == defs.end() ? nullptr : &*it;
}

double default_number(const std::vector<process::AttrDef>& defs, std::string_view name) {
    const process::AttrDef* d = find_attr(defs, name);
    if (d == nullptr) return -12345;
    const double* v = std::get_if<double>(&d->default_value);
    return v == nullptr ? -12345 : *v;
}

std::string default_string(const std::vector<process::AttrDef>& defs, std::string_view name) {
    const process::AttrDef* d = find_attr(defs, name);
    if (d == nullptr) return "<missing>";
    const std::string* v = std::get_if<std::string>(&d->default_value);
    return v == nullptr ? "<not a string>" : *v;
}

}  // namespace

TEST_CASE("15.1 the router-wide defaults") {
    const RouterConfig r;
    CHECK(r.start_time == 70.0);
    CHECK(r.scan_time == 60.0);
    CHECK(r.hold_timer == 180.0);
    CHECK(r.keep_alive_timer == 60.0);
    CHECK(r.connect_retry_timer == 120.0);
    CHECK(r.mrai == 30.0);
    CHECK(r.confed_id == -1);
    CHECK_FALSE(r.cluster_id.has_value());
    CHECK(r.client_to_client_reflection);
    CHECK(r.send_community == SendCommunity::None);
    CHECK(r.next_hop_self == BGPC_NEXT_HOP_SELF_DISABLED);
    CHECK(r.default_metric == BGPC_REDIST_METRIC_NOT_CONFIGURED);
    // The default symbol of `Failure Detection Mode` is Fast External Fallover, so fallover is
    // on by default and the setting is router-wide.
    CHECK(r.fast_external_fallover);
    CHECK(r.as_number == BGPC_AS_NUM_AUTO_ASSGN);
}

TEST_CASE("15.1 the published attribute names, defaults and symbol maps") {
    const auto defs = declare_attributes();
    CHECK(default_number(defs, "Start Time") == 70.0);
    CHECK(default_number(defs, "Scan Time") == 60.0);
    CHECK(default_number(defs, "Hold Timer") == 180.0);
    CHECK(default_number(defs, "Keep Alive Timer") == 60.0);
    CHECK(default_number(defs, "Connect Retry Timer") == 120.0);
    CHECK(default_number(defs, "Min Route Advertisement Interval") == 30.0);
    CHECK(default_number(defs, "Confederation ID") == -1);
    CHECK(default_number(defs, "Failure Detection Mode") == BGPC_FAST_EXTERNAL_FALLOVER);
    CHECK(default_string(defs, "Status") == "Disabled");
    CHECK(default_string(defs, "Cluster ID") == "Not Configured");
    CHECK(default_string(defs, "Client-to-Client Reflection") == "Enabled");
    CHECK(default_string(defs, "Send-Community") == "None");

    const process::AttrDef* hold = find_attr(defs, "Hold Timer");
    REQUIRE(hold != nullptr);
    CHECK(hold->symbols == std::vector<std::pair<std::string, double>>{{"30", 30}, {"60", 60}, {"90", 90},
                                                                      {"180", 180}});
    const process::AttrDef* ka = find_attr(defs, "Keep Alive Timer");
    REQUIRE(ka != nullptr);
    CHECK(ka->symbols.size() == 3);
    const process::AttrDef* fail = find_attr(defs, "Failure Detection Mode");
    REQUIRE(fail != nullptr);
    REQUIRE(fail->symbols.size() == 3);
    CHECK(fail->symbols[0].first == "Fast External Fallover");
    CHECK(fail->symbols[0].second == 0);

    // 15.1.1: the flow-analysis-only group is published and never read.
    for (std::string_view name : unread_router_attributes()) {
        INFO(name);
        CHECK(find_attr(defs, name) != nullptr);
    }
    CHECK(unread_router_attributes().size() >= 24);
}

TEST_CASE("15.2 the two administrative weights are the Cisco values") {
    const AddrFamilyConfig f;
    CHECK(f.family == AddrFamily::Ipv4);
    CHECK(f.admin_weight_ebgp == 20);
    CHECK(f.admin_weight_ibgp == 200);
    CHECK(f.vrf_name == "None");
    CHECK(f.redist_default_metric == BGPC_REDIST_METRIC_NOT_CONFIGURED);
    // The attribute codes are not the family index: IPv6 is 4.
    CHECK(BGPC_ADDR_FAMILY_ATTR_IPV4 == 0);
    CHECK(BGPC_ADDR_FAMILY_ATTR_VPNV4 == 1);
    CHECK(BGPC_ADDR_FAMILY_ATTR_IPV6 == 4);
    CHECK(static_cast<int>(AddrFamily::Ipv6) == 2);
}

TEST_CASE("15.3 the per-neighbour defaults") {
    const NeighborConfig n;
    CHECK(n.remote_as == BGPC_AS_NUM_UNASSIGNED);
    CHECK(n.update_source == "Not Used");
    CHECK(n.ebgp_multihop == BGPC_NO_EBGP_MULTIHOP);
    CHECK_FALSE(n.allow_own_as_number);
    CHECK_FALSE(n.as_override);
    CHECK(n.route_file == "NOT_USED");
    CHECK(n.families.empty());
    CHECK(n.family_of(AddrFamily::Ipv4) == nullptr);
    // 6.4: both strings mean "leave the update source unset".
    CHECK(update_source_unset("Not Used"));
    CHECK(update_source_unset("Default"));
    CHECK(update_source_unset(""));
    CHECK_FALSE(update_source_unset("IF0"));
    CHECK_FALSE(update_source_unset("10.0.0.1"));
}

TEST_CASE("15.4 the per-neighbour per-family defaults") {
    const NeighborAfConfig a;
    CHECK(a.next_hop_self == BGPC_NEXT_HOP_SELF_NOT_CONFIGURED);
    CHECK(a.send_community == SendCommunity::NotConfigured);
    CHECK(a.mrai == -1.0);
    CHECK_FALSE(a.rr_client);
    CHECK(a.client_to_client_reflection);
    CHECK_FALSE(a.default_originate);
    CHECK(a.weight == 0);
    CHECK(a.filters.pre_filter_in.empty());
}

TEST_CASE("20.3 test 21 the MRAI defaults are 30 for eBGP and 5 for iBGP") {
    RouterConfig r;
    r.mrai = -1;  // nothing configured router-wide either
    CHECK(effective_mrai(r, nullptr, ConnType::Ebgp) == 30.0);
    CHECK(effective_mrai(r, nullptr, ConnType::Ibgp) == 5.0);
    CHECK(effective_mrai(r, nullptr, ConnType::ConfedEbgp) == 5.0);
    // BGPC_MRAI_TIMER_FOR_IBGP exists but is dead: the iBGP default stays 5 (5.5).
    CHECK(BGPC_MRAI_TIMER_FOR_IBGP == 30.0);

    // The router-wide value wins over the defaults.
    r.mrai = 45;
    CHECK(effective_mrai(r, nullptr, ConnType::Ibgp) == 45.0);
    // And the per-family value wins over the router-wide one.
    NeighborAfConfig af;
    af.mrai = 12;
    CHECK(effective_mrai(r, &af, ConnType::Ibgp) == 12.0);
    // A value <= 0 falls through.
    af.mrai = 0;
    CHECK(effective_mrai(r, &af, ConnType::Ibgp) == 45.0);
}

TEST_CASE("15.3 the per-neighbour timers fall back to the router-wide settings") {
    const RouterConfig r;
    NeighborConfig n;
    CHECK(effective_hold_timer(r, n) == 180.0);
    CHECK(effective_keepalive_timer(r, n) == 60.0);
    n.hold_timer = 90;
    n.keep_alive_timer = 30;
    CHECK(effective_hold_timer(r, n) == 90.0);
    CHECK(effective_keepalive_timer(r, n) == 30.0);
    // A value of 0 or less is "not configured", not "zero".
    n.hold_timer = 0;
    n.keep_alive_timer = -5;
    CHECK(effective_hold_timer(r, n) == 180.0);
    CHECK(effective_keepalive_timer(r, n) == 60.0);
}

TEST_CASE("15.4 the send-community symbol map sets the four flags") {
    CHECK(send_community_flags(SendCommunity::None) == 0u);
    CHECK(send_community_flags(SendCommunity::NotConfigured) == 0u);
    CHECK(send_community_flags(SendCommunity::Standard) ==
          (BGPC_CONN_AF_FLAG_SEND_COMM_EBGP | BGPC_CONN_AF_FLAG_SEND_COMM_IBGP));
    CHECK(send_community_flags(SendCommunity::Extended) ==
          (BGPC_CONN_AF_FLAG_SEND_EXTCOMM_EBGP | BGPC_CONN_AF_FLAG_SEND_EXTCOMM_IBGP));
    CHECK(send_community_flags(SendCommunity::Both) ==
          (BGPC_CONN_AF_FLAG_SEND_COMM_EBGP | BGPC_CONN_AF_FLAG_SEND_COMM_IBGP |
           BGPC_CONN_AF_FLAG_SEND_EXTCOMM_EBGP | BGPC_CONN_AF_FLAG_SEND_EXTCOMM_IBGP));
}

TEST_CASE("11.3 next-hop-self resolves per neighbour per family, never router-wide") {
    NeighborConfig nbr;
    NeighborAfConfig af;
    // Both levels `Not Configured`: off.
    CHECK_FALSE(next_hop_self_enabled(nbr, &af));
    CHECK_FALSE(next_hop_self_enabled(nbr, nullptr));

    // The per-family value decides whenever it resolves, and it is tested for being non-zero at
    // all -- so `Disable Inherited` turns next-hop-self ON. That is the reference's behaviour
    // (18.5), not a reading of the symbol's name.
    af.next_hop_self = BGPC_NEXT_HOP_SELF_ENABLED;
    CHECK(next_hop_self_enabled(nbr, &af));
    af.next_hop_self = BGPC_NEXT_HOP_SELF_DISABLE_INHERITED;
    CHECK(next_hop_self_enabled(nbr, &af));
    af.next_hop_self = BGPC_NEXT_HOP_SELF_DISABLED;
    CHECK_FALSE(next_hop_self_enabled(nbr, &af));

    // The neighbour-level value is the only fallback, and there only the exact `Enabled` counts.
    af.next_hop_self = BGPC_NEXT_HOP_SELF_NOT_CONFIGURED;
    nbr.next_hop_self = BGPC_NEXT_HOP_SELF_ENABLED;
    CHECK(next_hop_self_enabled(nbr, &af));
    CHECK(next_hop_self_enabled(nbr, nullptr));
    nbr.next_hop_self = BGPC_NEXT_HOP_SELF_DISABLE_INHERITED;
    CHECK_FALSE(next_hop_self_enabled(nbr, &af));
    nbr.next_hop_self = BGPC_NEXT_HOP_SELF_DISABLED;
    CHECK_FALSE(next_hop_self_enabled(nbr, &af));

    // A resolved per-family value overrides the neighbour-level one in both directions.
    nbr.next_hop_self = BGPC_NEXT_HOP_SELF_ENABLED;
    af.next_hop_self = BGPC_NEXT_HOP_SELF_DISABLED;
    CHECK_FALSE(next_hop_self_enabled(nbr, &af));

    // And the router-level attribute has no say: it is declared and never read (15.1.1).
    const std::vector<process::AttrDef> attrs = declare_attributes();
    const auto it = std::find_if(attrs.begin(), attrs.end(), [](const process::AttrDef& d) {
        return d.name == attr_name::next_hop_self;
    });
    REQUIRE(it != attrs.end());
    CHECK(std::get<double>(it->default_value) == BGPC_NEXT_HOP_SELF_DISABLED);
    REQUIRE(it->symbols.size() == 3);
    CHECK(it->symbols[0] == std::pair<std::string, double>{"Disabled", 0});
    CHECK(it->symbols[1] == std::pair<std::string, double>{"Enabled", 1});
    CHECK(it->symbols[2] == std::pair<std::string, double>{"Disable Inherited", 2});
}

TEST_CASE("14.1 a network statement's mask: the configured length or the classful default") {
    NetworkStatement n;
    n.address = a4("10.1.2.3");
    n.prefix_length = 24;
    CHECK(network_statement_prefix(n) == p4("10.1.2.0/24"));
    n.prefix_length.reset();  // `Auto Assigned`
    CHECK(network_statement_prefix(n) == p4("10.0.0.0/8"));
    n.address = a4("192.168.5.7");
    CHECK(network_statement_prefix(n) == p4("192.168.5.0/24"));
    n.address = a4("172.16.5.7");
    CHECK(network_statement_prefix(n) == p4("172.16.0.0/16"));
}

TEST_CASE("15.6 the simulation attributes, including the results-limit defect") {
    const SimConfig s;
    CHECK(s.config_log_limit == 25);
    CHECK(s.protocol_log_limit == 25);
    CHECK(s.results_log_limit == 25);
    // 18.5 row 51: the reference reads the results limit through the configuration limit's
    // attribute name, so our flag reproducing that is on by default.
    CHECK(s.results_limit_defect);
    CHECK_FALSE(s.import_rte_table);
    CHECK_FALSE(s.sim_efficiency_enabled);
}

TEST_CASE("15 the family lookups") {
    BgpConfig c;
    AddrFamilyConfig v4;
    v4.family = AddrFamily::Ipv4;
    AddrFamilyConfig v6;
    v6.family = AddrFamily::Ipv6;
    c.families = {v4, v6};
    REQUIRE(c.family_of(AddrFamily::Ipv6) != nullptr);
    CHECK(c.family_of(AddrFamily::Ipv6)->family == AddrFamily::Ipv6);
    CHECK(c.family_of(AddrFamily::Vpnv4) == nullptr);

    NeighborConfig n;
    NeighborAfConfig af;
    af.family = AddrFamily::Ipv4;
    af.weight = 7;
    n.families.push_back(af);
    REQUIRE(n.family_of(AddrFamily::Ipv4) != nullptr);
    CHECK(n.family_of(AddrFamily::Ipv4)->weight == 7);
    CHECK(n.family_of(AddrFamily::Ipv6) == nullptr);
}
