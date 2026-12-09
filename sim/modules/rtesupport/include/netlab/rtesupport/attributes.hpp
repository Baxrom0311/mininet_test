#pragma once
// The attribute trees of the routing core, with the exact names, symbol maps and defaults the
// model files record (spec section 18), plus the per-protocol administrative-distance defaults
// (18.4) and the simulation attributes of 18.7.
//
// These are data, deliberately: a node's configuration parser reads them, and a test asserts
// each default against the spec so that a wrong default cannot slip in unnoticed.
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

#include "netlab/rtesupport/ids.hpp"

namespace netlab::rtesupport {

struct SymbolValue {
    std::string_view label;
    double value;
};

struct AttrSpec {
    std::string_view name;
    std::string_view default_label;  // the label the model file records
    double default_value;            // the number behind it (NaN-free: see `has_number`)
    bool has_number = true;
    std::vector<SymbolValue> symbols;
};

// 18.1 `ip router parameters`, the control-plane subset.
const std::vector<AttrSpec>& ip_router_parameters();
// 18.3 the `Static Routing Table` columns of `ip router parameters` (seven) and of
// `ip host parameters` (five), and the IPv6 host table (four).
const std::vector<AttrSpec>& static_routing_table_columns_router();
const std::vector<AttrSpec>& static_routing_table_columns_host();
const std::vector<AttrSpec>& v6_static_routing_table_columns_host();
// 18.5 the routing-relevant columns of `Interface Information`.
const std::vector<AttrSpec>& interface_routing_attributes();
// 18.6 the host-side attributes.
const std::vector<AttrSpec>& ip_host_parameters();
// 17.2 `ip processing information`, row 0.
const std::vector<AttrSpec>& ip_processing_information();
// 18.7 the simulation attributes the routing core reads.
const std::vector<AttrSpec>& simulation_attributes();
// 14.1 the `Redistribution` sub-tree every protocol shares, and the per-pair compound.
const std::vector<AttrSpec>& redistribution_attributes();
const std::vector<AttrSpec>& redistribution_pair_attributes();

const AttrSpec* find_attr(const std::vector<AttrSpec>& list, std::string_view name);
std::optional<double> symbol_value(const AttrSpec& a, std::string_view label);

// 18.4: the administrative distance of a route is not a constant of the route table -- every
// protocol reads its own attribute and passes the value in. These are the recorded defaults.
struct AdminWeightDefault {
    std::string_view protocol;   // how the spec names the row
    std::string_view attribute;  // the attribute the protocol reads, or "" for a header constant
    std::int64_t value;
};
const std::vector<AdminWeightDefault>& administrative_weight_defaults();
// The default administrative distance of a route source, as the owning protocol's attribute
// default says. OSPF, EIGRP and BGP have several, so the generic form returns the one the spec
// lists first (intra-area / internal / EBGP).
std::int64_t default_admin_distance(RouteProto p);
// The symbol map offered on the OSPF and EIGRP administrative-weight attributes.
const std::vector<double>& administrative_weight_symbols();

// 17.2: `Datagram Forwarding Rate` = `Infinity` is Efficiency Mode, and the CPU compares the
// attribute (read as a double) against this literal.
inline constexpr double kEfficiencyModeRate = -1.0;
// 17.5: `Backplane Transfer Rate` = `Not Used` makes the inter-slot hand-off free and
// synchronous; any configured rate makes it a separate event size/rate seconds later.
inline constexpr double kBackplaneNotUsed = -1.0;

// 17.4: the seven CPU buffer statistics, in the order of the nine-slot name array; the two empty
// slots are the ones the real model deliberately leaves unused.
const std::vector<std::string_view>& cpu_statistic_names();

}  // namespace netlab::rtesupport
