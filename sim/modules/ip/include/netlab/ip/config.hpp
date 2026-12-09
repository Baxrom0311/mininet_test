#pragma once
// The attribute tree an `ip` module reads at initialisation (spec 16), with a writer and a
// reader so that a configuration round-trips through the attribute store exactly as the model
// sees it. The process model itself only ever reads attributes.
//
// Deviations from OPNET's attribute layout, recorded in sim/docs/spec-ip-icmp.md 20.32:
//  * the QoS columns live in the `Interface Information` rows instead of a separate
//    `ip qos parameters` compound (both are per interface, so the information is the same);
//  * an interface's input/output stream is given explicitly ("in stream" / "out stream")
//    instead of being discovered from the node topology, which a process cannot query yet;
//  * a queue's classification criteria and RED rows are compact strings in one column instead
//    of further nested compounds;
//  * ping demands are rows of a module attribute `Ping Traffic` instead of demand-flow objects,
//    for which our process engine has no API.
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "netlab/process/module.hpp"
#include "netlab/ip/module_data.hpp"
#include "netlab/ip/qos.hpp"
#include "netlab/ip/types.hpp"

namespace netlab::ip {

struct IfaceConfig {
    std::string name = "IF0";
    std::string address = "No IP Address";    // dotted, "No IP Address" or "Auto Assigned"
    std::string subnet_mask = "Class Based";  // dotted or "Class Based"
    std::uint32_t mtu = 1500;                 // bytes
    std::string status = "Active";            // Active | Shutdown | Loopback | Unconnected
    LowerLayer lower = LowerLayer::Unspecified;
    IfaceType type = IfaceType::Dumb;
    std::int32_t in_stream = kPortNumInvalid;
    std::int32_t out_stream = kPortNumInvalid;
    double speed = 0;  // bps (`Interface Speed`)
    std::uint32_t routing_protocols = 0;
    // QoS (`QoS Information`, spec 16.5)
    QueueScheme qos_scheme = QueueScheme::None;
    std::string qos_profile;
    std::uint64_t buffer_size = 1000000;   // bytes
    std::int64_t hold_queue_capacity = -1;  // packets; negative = use the profile's limit
    BandwidthType reserved_bandwidth_type = BandwidthType::Relative;
    double max_reserved_bandwidth = -1.0;  // percentage (Relative) or bits/s (Absolute); <=0 = N/A
    std::string car_inbound;   // CAR profile name, empty = none
    std::string car_outbound;
};

struct StaticRouteConfig {
    std::string destination;
    std::string subnet_mask = "Class Based";
    std::string next_hop;  // dotted address, or "Null0"
    std::uint32_t admin_weight = 1;
};

struct PingDemandConfig {
    std::string pattern = "Default";
    double start_time = 1.0;
    std::uint32_t tos = 0;
    std::string destination;  // dotted
    std::string source;       // dotted, empty = let IP choose
    std::int32_t max_repetitions = 1;
    double inter_repetition_time = 0;
    std::string destination_node;
};

struct PingPatternConfig {
    std::string name = "Default";
    double interval = 1.0;
    std::uint32_t packet_size = 64;
    std::int32_t count = 5;
    double timeout = 20.0;
    bool record_route = false;
};

struct NodeIpConfig {
    bool gateway = true;
    bool passive_rip = false;
    bool lan_node = false;
    std::vector<IfaceConfig> interfaces;
    std::vector<IfaceConfig> loopbacks;
    std::vector<StaticRouteConfig> static_routes;
    std::string default_route = "Auto Assigned";  // host attribute `Default Route`
    std::int32_t multipath_threshold = -1;
    int load_balancing = 1;  // 0 packet-based, 1 destination-based
    // `IP Routing Table Export/Import` = Import: the routing protocols are woken with the
    // "stall, the table will be imported" code instead of "operate" (spec 6.5).
    bool import_routing_table = false;
    ProcessingInfo processing{};
    std::vector<PingDemandConfig> ping_demands;
    std::vector<PingPatternConfig> ping_patterns;
    std::vector<QueueProfile> qos_profiles;  // named profiles an interface may use
    std::vector<CarProfile> car_profiles;
    Compatibility compat{};
};

// A loopback row as every router and host carries it (spec 16.2/16.3).
IfaceConfig default_loopback();

// ---- the compact string encodings used in the attribute columns -------------------------------
// "any" | "tos=N" | "precedence=N" | "dscp=N" | "protocol=N" | "srcport=N" | "destport=N" |
// "anyport=N" | "size>=N" | "iface=N" | "srcprefix=a.b.c.d/len" | "destprefix=..." , comma
// separated for several rules.
std::string encode_match(const std::vector<MatchRule>& rules);
std::vector<MatchRule> decode_match(std::string_view s);
// "match:min:max:denominator" rows, semicolon separated.
std::string encode_red_rows(const std::vector<RedParams::Row>& rows);
std::vector<RedParams::Row> decode_red_rows(std::string_view s);

// ---- writer / reader ---------------------------------------------------------------------------
// Writes `cfg` into `net`'s attribute store for the `ip` module `ip_module`. Call before the run.
void apply_config(process::Network& net, process::ObjId ip_module, const NodeIpConfig& cfg);
// Reads the configuration back the way `ip_dispatch` does (op_ima_obj_attr_get). Must run inside
// a process invocation of that module.
NodeIpConfig read_config(process::ObjId ip_module);

}  // namespace netlab::ip
