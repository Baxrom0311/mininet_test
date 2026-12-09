#include "netlab/ip/config.hpp"

#include <charconv>
#include <format>

#include "netlab/process/kp.hpp"

namespace netlab::ip {

using namespace netlab::process;
using namespace netlab::process::kp;

namespace {

std::int64_t to_i(bool b) { return b ? 1 : 0; }

std::string scheme_name(QueueScheme s) { return std::string(to_string(s)); }

QueueScheme scheme_from(std::string_view s) {
    if (s == "FIFO") return QueueScheme::Fifo;
    if (s == "PQ") return QueueScheme::PriorityQueuing;
    if (s == "CQ") return QueueScheme::CustomQueuing;
    if (s == "WFQ") return QueueScheme::Wfq;
    if (s == "RR") return QueueScheme::Rr;
    if (s == "WRR") return QueueScheme::Wrr;
    if (s == "MWRR") return QueueScheme::Mwrr;
    if (s == "DWRR") return QueueScheme::Dwrr;
    if (s == "MDRR") return QueueScheme::Mdrr;
    return QueueScheme::None;
}

std::string_view red_name(RedMode m) {
    switch (m) {
        case RedMode::Red: return "RED";
        case RedMode::Wred: return "WRED";
        case RedMode::None: break;
    }
    return "None";
}
RedMode red_from(std::string_view s) {
    if (s == "RED") return RedMode::Red;
    if (s == "WRED") return RedMode::Wred;
    return RedMode::None;
}

std::string_view match_kind_name(MatchKind k) {
    switch (k) {
        case MatchKind::Any: return "any";
        case MatchKind::Tos: return "tos";
        case MatchKind::Precedence: return "precedence";
        case MatchKind::Dscp: return "dscp";
        case MatchKind::Protocol: return "protocol";
        case MatchKind::SourcePrefix: return "srcprefix";
        case MatchKind::DestPrefix: return "destprefix";
        case MatchKind::SourcePort: return "srcport";
        case MatchKind::DestPort: return "destport";
        case MatchKind::AnyPort: return "anyport";
        case MatchKind::PacketSizeAtLeast: return "size>=";
        case MatchKind::IncomingIface: return "iface";
    }
    return "any";
}

std::vector<std::string_view> split(std::string_view s, char sep) {
    std::vector<std::string_view> out;
    std::size_t start = 0;
    while (start <= s.size()) {
        const std::size_t end = s.find(sep, start);
        if (end == std::string_view::npos) {
            if (start < s.size()) out.push_back(s.substr(start));
            break;
        }
        if (end > start) out.push_back(s.substr(start, end - start));
        start = end + 1;
    }
    return out;
}

std::int64_t parse_int(std::string_view s, std::int64_t fallback = 0) {
    std::int64_t v = fallback;
    const auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    if (r.ec != std::errc{}) return fallback;
    return v;
}

double parse_dbl(std::string_view s, double fallback = 0) {
    double v = fallback;
    const auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    if (r.ec != std::errc{}) return fallback;
    return v;
}

}  // namespace

IfaceConfig default_loopback() {
    IfaceConfig f;
    f.name = "Loopback";
    f.address = "No IP Address";
    f.status = "Loopback";
    f.mtu = 1500;
    return f;
}

std::string encode_match(const std::vector<MatchRule>& rules) {
    std::string out;
    for (const MatchRule& r : rules) {
        if (!out.empty()) out += ',';
        out += match_kind_name(r.kind);
        if (r.kind == MatchKind::Any) continue;
        if (r.kind == MatchKind::SourcePrefix || r.kind == MatchKind::DestPrefix) {
            out += '=';
            out += r.prefix.to_string();
        } else if (r.kind == MatchKind::PacketSizeAtLeast) {
            out += std::to_string(r.value);
        } else {
            out += '=';
            out += std::to_string(r.value);
        }
    }
    return out;
}

std::vector<MatchRule> decode_match(std::string_view s) {
    std::vector<MatchRule> out;
    for (std::string_view part : split(s, ',')) {
        MatchRule r;
        if (part == "any") {
            out.push_back(r);
            continue;
        }
        if (part.starts_with("size>=")) {
            r.kind = MatchKind::PacketSizeAtLeast;
            r.value = parse_int(part.substr(6));
            out.push_back(r);
            continue;
        }
        const std::size_t eq = part.find('=');
        if (eq == std::string_view::npos) continue;
        const std::string_view key = part.substr(0, eq);
        const std::string_view val = part.substr(eq + 1);
        if (key == "tos") r.kind = MatchKind::Tos;
        else if (key == "precedence") r.kind = MatchKind::Precedence;
        else if (key == "dscp") r.kind = MatchKind::Dscp;
        else if (key == "protocol") r.kind = MatchKind::Protocol;
        else if (key == "srcport") r.kind = MatchKind::SourcePort;
        else if (key == "destport") r.kind = MatchKind::DestPort;
        else if (key == "anyport") r.kind = MatchKind::AnyPort;
        else if (key == "iface") r.kind = MatchKind::IncomingIface;
        else if (key == "srcprefix" || key == "destprefix") {
            r.kind = key == "srcprefix" ? MatchKind::SourcePrefix : MatchKind::DestPrefix;
            if (auto p = netaddr::Ipv4Prefix::parse(val)) r.prefix = *p;
            out.push_back(r);
            continue;
        } else {
            continue;
        }
        r.value = parse_int(val);
        out.push_back(r);
    }
    return out;
}

std::string encode_red_rows(const std::vector<RedParams::Row>& rows) {
    std::string out;
    for (const RedParams::Row& r : rows) {
        if (!out.empty()) out += ';';
        out += std::format("{}:{}:{}:{}", r.match_value, r.min_threshold, r.max_threshold,
                           r.mark_probability_denominator);
    }
    return out;
}

std::vector<RedParams::Row> decode_red_rows(std::string_view s) {
    std::vector<RedParams::Row> out;
    for (std::string_view part : split(s, ';')) {
        const auto f = split(part, ':');
        if (f.size() < 4) continue;
        RedParams::Row r;
        r.match_value = parse_int(f[0]);
        r.min_threshold = parse_dbl(f[1]);
        r.max_threshold = parse_dbl(f[2]);
        r.mark_probability_denominator = parse_dbl(f[3]);
        out.push_back(r);
    }
    return out;
}

// ---- writer -----------------------------------------------------------------------------------

namespace {

void write_iface_row(Network& net, ObjId row, const IfaceConfig& f) {
    net.set_attr(row, "Name", AttrValue{f.name});
    net.set_attr(row, "Status", AttrValue{f.status});
    net.set_attr(row, "Address", AttrValue{f.address});
    net.set_attr(row, "Subnet Mask", AttrValue{f.subnet_mask});
    net.set_attr(row, "MTU", AttrValue{static_cast<std::int64_t>(f.mtu)});
    net.set_attr(row, "lower layer", AttrValue{static_cast<std::int64_t>(f.lower)});
    net.set_attr(row, "interface type", AttrValue{static_cast<std::int64_t>(f.type)});
    net.set_attr(row, "in stream", AttrValue{static_cast<std::int64_t>(f.in_stream)});
    net.set_attr(row, "out stream", AttrValue{static_cast<std::int64_t>(f.out_stream)});
    net.set_attr(row, "Interface Speed", AttrValue{f.speed});
    net.set_attr(row, "Routing Protocol(s)", AttrValue{static_cast<std::int64_t>(f.routing_protocols)});
    net.set_attr(row, "QoS Scheme Type", AttrValue{scheme_name(f.qos_scheme)});
    net.set_attr(row, "QoS Scheme Name", AttrValue{f.qos_profile});
    net.set_attr(row, "Buffer Size", AttrValue{static_cast<std::int64_t>(f.buffer_size)});
    net.set_attr(row, "Hold Queue Capacity", AttrValue{f.hold_queue_capacity});
    net.set_attr(row, "Reserved Bandwidth Type",
                 AttrValue{static_cast<std::int64_t>(f.reserved_bandwidth_type)});
    net.set_attr(row, "Maximum Reserved Bandwidth", AttrValue{f.max_reserved_bandwidth});
    net.set_attr(row, "Inbound CAR Profile", AttrValue{f.car_inbound});
    net.set_attr(row, "Outbound CAR Profile", AttrValue{f.car_outbound});
}

void write_qos_profiles(Network& net, ObjId parent, const std::vector<QueueProfile>& profiles) {
    auto table = net.add_compound(parent, "QoS Profiles");
    if (!table) return;
    for (const QueueProfile& p : profiles) {
        auto row = net.add_row(*table);
        if (!row) continue;
        net.set_attr(*row, "Name", AttrValue{p.name});
        net.set_attr(*row, "Type", AttrValue{scheme_name(p.scheme)});
        net.set_attr(*row, "Default Queue", AttrValue{static_cast<std::int64_t>(p.default_queue)});
        net.set_attr(*row, "Aggregate Queue Limit", AttrValue{p.aggregate_limit});
        net.set_attr(*row, "LLQ Pool", AttrValue{to_i(p.llq_pool)});
        auto queues = net.add_compound(*row, "Queue Configuration");
        if (!queues) continue;
        for (const QueueConfig& q : p.queues) {
            auto qrow = net.add_row(*queues);
            if (!qrow) continue;
            net.set_attr(*qrow, "Queue Number", AttrValue{static_cast<std::int64_t>(q.label)});
            net.set_attr(*qrow, "Bandwidth Value", AttrValue{q.weight});
            net.set_attr(*qrow, "Bandwidth Type", AttrValue{static_cast<std::int64_t>(q.bandwidth_type)});
            net.set_attr(*qrow, "Number of Bytes Allowed", AttrValue{static_cast<std::int64_t>(q.byte_count)});
            net.set_attr(*qrow, "Queue Priority", AttrValue{static_cast<std::int64_t>(q.priority)});
            net.set_attr(*qrow, "Queue Limit", AttrValue{q.queue_limit});
            net.set_attr(*qrow, "Burst Size", AttrValue{static_cast<std::int64_t>(q.burst_size)});
            net.set_attr(*qrow, "Match Info", AttrValue{encode_match(q.match)});
            net.set_attr(*qrow, "RED Status", AttrValue{std::string(red_name(q.red))});
            net.set_attr(*qrow, "Exponential Weighting Constant",
                         AttrValue{static_cast<std::int64_t>(q.red_params.exponential_weight)});
            net.set_attr(*qrow, "RED Rows", AttrValue{encode_red_rows(q.red_params.rows)});
            net.set_attr(*qrow, "RED Match Property",
                         AttrValue{std::string(match_kind_name(q.red_params.match_property))});
            net.set_attr(*qrow, "CE Marking", AttrValue{to_i(q.red_params.ce_marking)});
            net.set_attr(*qrow, "Low Latency", AttrValue{to_i(q.low_latency)});
        }
    }
}

void write_car_profiles(Network& net, ObjId parent, const std::vector<CarProfile>& profiles) {
    auto table = net.add_compound(parent, "CAR Profiles");
    if (!table) return;
    for (const CarProfile& p : profiles) {
        auto row = net.add_row(*table);
        if (!row) continue;
        net.set_attr(*row, "Name", AttrValue{p.name});
        auto classes = net.add_compound(*row, "Class Configuration");
        if (!classes) continue;
        for (const CarClass& c : p.classes) {
            auto crow = net.add_row(*classes);
            if (!crow) continue;
            net.set_attr(*crow, "Match Info", AttrValue{encode_match(c.match)});
            net.set_attr(*crow, "Average Rate", AttrValue{c.average_rate});
            net.set_attr(*crow, "Conform Burst Size", AttrValue{c.conform_burst});
            net.set_attr(*crow, "Excess Burst Size", AttrValue{c.excess_burst});
            net.set_attr(*crow, "Conform Action", AttrValue{static_cast<std::int64_t>(c.conform_action)});
            net.set_attr(*crow, "Exceed Action", AttrValue{static_cast<std::int64_t>(c.exceed_action)});
            net.set_attr(*crow, "Conform Set DSCP", AttrValue{static_cast<std::int64_t>(c.conform_set_dscp)});
            net.set_attr(*crow, "Conform Set Precedence",
                         AttrValue{static_cast<std::int64_t>(c.conform_set_precedence)});
            net.set_attr(*crow, "Exceed Set DSCP", AttrValue{static_cast<std::int64_t>(c.exceed_set_dscp)});
            net.set_attr(*crow, "Exceed Set Precedence",
                         AttrValue{static_cast<std::int64_t>(c.exceed_set_precedence)});
        }
    }
}

}  // namespace

void apply_config(Network& net, ObjId ip_module, const NodeIpConfig& cfg) {
    net.set_attr(ip_module, "gateway", AttrValue{to_i(cfg.gateway)});
    net.set_attr(ip_module, "lan node", AttrValue{to_i(cfg.lan_node)});
    net.set_attr(ip_module, "strict ping pattern key", AttrValue{to_i(cfg.compat.strict_ping_pattern_key)});
    net.set_attr(ip_module, "IP Routing Table Export/Import",
                 AttrValue{std::string(cfg.import_routing_table ? "Import" : "Not Used")});
    net.set_attr(ip_module, "rfc icmp errors", AttrValue{to_i(cfg.compat.rfc_icmp_errors)});

    const char* params_name = cfg.gateway ? "ip router parameters" : "ip host parameters";
    auto params = net.add_compound(ip_module, params_name);
    if (!params) return;
    net.set_attr(*params, "Passive RIP Routing", AttrValue{to_i(cfg.passive_rip)});
    net.set_attr(*params, "Default Route", AttrValue{cfg.default_route});
    net.set_attr(*params, "Multipath Routes Threshold", AttrValue{static_cast<std::int64_t>(cfg.multipath_threshold)});
    net.set_attr(*params, "Load Balancing Options", AttrValue{static_cast<std::int64_t>(cfg.load_balancing)});

    if (auto ii = net.add_compound(*params, "Interface Information")) {
        for (const IfaceConfig& f : cfg.interfaces) {
            if (auto row = net.add_row(*ii)) write_iface_row(net, *row, f);
        }
    }
    if (auto lb = net.add_compound(*params, "Loopback Interfaces")) {
        for (const IfaceConfig& f : cfg.loopbacks) {
            if (auto row = net.add_row(*lb)) write_iface_row(net, *row, f);
        }
    }
    if (auto sr = net.add_compound(*params, "Static Routing Table")) {
        for (const StaticRouteConfig& s : cfg.static_routes) {
            if (auto row = net.add_row(*sr)) {
                net.set_attr(*row, "Destination Address", AttrValue{s.destination});
                net.set_attr(*row, "Subnet Mask", AttrValue{s.subnet_mask});
                net.set_attr(*row, "Next Hop", AttrValue{s.next_hop});
                net.set_attr(*row, "Administrative Weight", AttrValue{static_cast<std::int64_t>(s.admin_weight)});
            }
        }
    }

    if (auto pi = net.add_compound(ip_module, "ip processing information")) {
        if (auto row = net.add_row(*pi)) {
            net.set_attr(*row, "Processing Scheme", AttrValue{static_cast<std::int64_t>(cfg.processing.scheme)});
            net.set_attr(*row, "Datagram Forwarding Rate", AttrValue{cfg.processing.forwarding_rate});
            net.set_attr(*row, "Forwarding Rate Units", AttrValue{to_i(cfg.processing.rate_in_packets)});
            net.set_attr(*row, "Datagram Switching Rate", AttrValue{cfg.processing.switching_rate});
            net.set_attr(*row, "Memory Size", AttrValue{static_cast<std::int64_t>(cfg.processing.memory_size)});
        }
    }

    if (auto pt = net.add_compound(ip_module, "Ping Traffic")) {
        for (const PingDemandConfig& p : cfg.ping_demands) {
            if (auto row = net.add_row(*pt)) {
                net.set_attr(*row, "Ping Pattern", AttrValue{p.pattern});
                net.set_attr(*row, "Start Time", AttrValue{p.start_time});
                net.set_attr(*row, "Type of Service", AttrValue{static_cast<std::int64_t>(p.tos)});
                net.set_attr(*row, "Destination IP Address", AttrValue{p.destination});
                net.set_attr(*row, "Source IP Address", AttrValue{p.source});
                net.set_attr(*row, "Maximum Repetition Count",
                             AttrValue{static_cast<std::int64_t>(p.max_repetitions)});
                net.set_attr(*row, "Inter-repetition Time", AttrValue{p.inter_repetition_time});
                net.set_attr(*row, "Destination Node", AttrValue{p.destination_node});
            }
        }
    }
    if (auto pp = net.add_compound(ip_module, "IP Ping Parameters")) {
        for (const PingPatternConfig& p : cfg.ping_patterns) {
            if (auto row = net.add_row(*pp)) {
                net.set_attr(*row, "Name", AttrValue{p.name});
                net.set_attr(*row, "Interval", AttrValue{p.interval});
                net.set_attr(*row, "Packet Size", AttrValue{static_cast<std::int64_t>(p.packet_size)});
                net.set_attr(*row, "Count", AttrValue{static_cast<std::int64_t>(p.count)});
                net.set_attr(*row, "Timeout", AttrValue{p.timeout});
                net.set_attr(*row, "Record Route", AttrValue{to_i(p.record_route)});
            }
        }
    }
    write_qos_profiles(net, ip_module, cfg.qos_profiles);
    write_car_profiles(net, ip_module, cfg.car_profiles);
}

// ---- reader -----------------------------------------------------------------------------------

namespace {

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

IfaceConfig read_iface_row(ObjId row) {
    IfaceConfig f;
    f.name = get_str(row, "Name", "IF0");
    f.status = get_str(row, "Status", "Active");
    f.address = get_str(row, "Address", "No IP Address");
    f.subnet_mask = get_str(row, "Subnet Mask", "Class Based");
    f.mtu = static_cast<std::uint32_t>(get_int(row, "MTU", 1500));
    f.lower = static_cast<LowerLayer>(get_int(row, "lower layer", 0));
    f.type = static_cast<IfaceType>(get_int(row, "interface type", 1));
    f.in_stream = static_cast<std::int32_t>(get_int(row, "in stream", kPortNumInvalid));
    f.out_stream = static_cast<std::int32_t>(get_int(row, "out stream", kPortNumInvalid));
    f.speed = get_dbl(row, "Interface Speed", 0);
    f.routing_protocols = static_cast<std::uint32_t>(get_int(row, "Routing Protocol(s)", 0));
    f.qos_scheme = scheme_from(get_str(row, "QoS Scheme Type", "None"));
    f.qos_profile = get_str(row, "QoS Scheme Name");
    f.buffer_size = static_cast<std::uint64_t>(get_int(row, "Buffer Size", 1000000));
    f.hold_queue_capacity = get_int(row, "Hold Queue Capacity", -1);
    f.reserved_bandwidth_type = static_cast<BandwidthType>(get_int(row, "Reserved Bandwidth Type", 0));
    f.max_reserved_bandwidth = get_dbl(row, "Maximum Reserved Bandwidth", -1.0);
    f.car_inbound = get_str(row, "Inbound CAR Profile");
    f.car_outbound = get_str(row, "Outbound CAR Profile");
    return f;
}

}  // namespace

NodeIpConfig read_config(ObjId ip_module) {
    NodeIpConfig cfg;
    cfg.gateway = get_int(ip_module, "gateway", 0) != 0;
    cfg.lan_node = get_int(ip_module, "lan node", 0) != 0;
    cfg.compat.strict_ping_pattern_key = get_int(ip_module, "strict ping pattern key", 0) != 0;
    cfg.import_routing_table = get_str(ip_module, "IP Routing Table Export/Import", "Not Used") == "Import";
    cfg.compat.rfc_icmp_errors = get_int(ip_module, "rfc icmp errors", 0) != 0;
    cfg.loopbacks.clear();

    const char* params_name = cfg.gateway ? "ip router parameters" : "ip host parameters";
    auto params = op_ima_obj_attr_get_objid(ip_module, params_name);
    if (params) {
        cfg.passive_rip = get_int(*params, "Passive RIP Routing", 0) != 0;
        cfg.default_route = get_str(*params, "Default Route", "Auto Assigned");
        cfg.multipath_threshold = static_cast<std::int32_t>(get_int(*params, "Multipath Routes Threshold", -1));
        cfg.load_balancing = static_cast<int>(get_int(*params, "Load Balancing Options", 1));
        for (ObjId row : rows_of(*params, "Interface Information")) cfg.interfaces.push_back(read_iface_row(row));
        for (ObjId row : rows_of(*params, "Loopback Interfaces")) cfg.loopbacks.push_back(read_iface_row(row));
        for (ObjId row : rows_of(*params, "Static Routing Table")) {
            StaticRouteConfig s;
            s.destination = get_str(row, "Destination Address");
            s.subnet_mask = get_str(row, "Subnet Mask", "Class Based");
            s.next_hop = get_str(row, "Next Hop");
            s.admin_weight = static_cast<std::uint32_t>(get_int(row, "Administrative Weight", 1));
            cfg.static_routes.push_back(s);
        }
    }

    const auto pi_rows = rows_of(ip_module, "ip processing information");
    if (!pi_rows.empty()) {
        const ObjId row = pi_rows.front();
        cfg.processing.scheme = static_cast<ProcessingScheme>(get_int(row, "Processing Scheme", 0));
        cfg.processing.forwarding_rate = get_dbl(row, "Datagram Forwarding Rate", 100000);
        cfg.processing.rate_in_packets = get_int(row, "Forwarding Rate Units", 1) != 0;
        cfg.processing.switching_rate = get_dbl(row, "Datagram Switching Rate", 500000);
        cfg.processing.memory_size = static_cast<std::uint64_t>(get_int(row, "Memory Size", 16777216));
    }

    for (ObjId row : rows_of(ip_module, "Ping Traffic")) {
        PingDemandConfig p;
        p.pattern = get_str(row, "Ping Pattern", "Default");
        p.start_time = get_dbl(row, "Start Time", 1.0);
        p.tos = static_cast<std::uint32_t>(get_int(row, "Type of Service", 0));
        p.destination = get_str(row, "Destination IP Address");
        p.source = get_str(row, "Source IP Address");
        p.max_repetitions = static_cast<std::int32_t>(get_int(row, "Maximum Repetition Count", 1));
        p.inter_repetition_time = get_dbl(row, "Inter-repetition Time", 0);
        p.destination_node = get_str(row, "Destination Node");
        cfg.ping_demands.push_back(p);
    }
    for (ObjId row : rows_of(ip_module, "IP Ping Parameters")) {
        PingPatternConfig p;
        p.name = get_str(row, "Name", "Default");
        p.interval = get_dbl(row, "Interval", 1.0);
        p.packet_size = static_cast<std::uint32_t>(get_int(row, "Packet Size", 64));
        p.count = static_cast<std::int32_t>(get_int(row, "Count", 5));
        p.timeout = get_dbl(row, "Timeout", 20.0);
        p.record_route = get_int(row, "Record Route", 0) != 0;
        cfg.ping_patterns.push_back(p);
    }

    for (ObjId row : rows_of(ip_module, "QoS Profiles")) {
        QueueProfile p;
        p.name = get_str(row, "Name");
        p.scheme = scheme_from(get_str(row, "Type", "FIFO"));
        p.default_queue = static_cast<std::int32_t>(get_int(row, "Default Queue", 0));
        p.aggregate_limit = get_int(row, "Aggregate Queue Limit", 500);
        p.llq_pool = get_int(row, "LLQ Pool", 0) != 0;
        for (ObjId qrow : rows_of(row, "Queue Configuration")) {
            QueueConfig q;
            q.label = static_cast<std::int32_t>(get_int(qrow, "Queue Number", 0));
            q.weight = get_dbl(qrow, "Bandwidth Value", 0);
            q.bandwidth_type = static_cast<BandwidthType>(get_int(qrow, "Bandwidth Type", 0));
            q.byte_count = static_cast<std::uint64_t>(get_int(qrow, "Number of Bytes Allowed", 5000));
            q.priority = static_cast<std::int32_t>(get_int(qrow, "Queue Priority", 0));
            q.queue_limit = get_int(qrow, "Queue Limit", 500);
            q.burst_size = static_cast<std::uint64_t>(get_int(qrow, "Burst Size", 0));
            q.match = decode_match(get_str(qrow, "Match Info", "any"));
            q.red = red_from(get_str(qrow, "RED Status", "None"));
            q.red_params.exponential_weight =
                static_cast<std::uint32_t>(get_int(qrow, "Exponential Weighting Constant", 9));
            q.red_params.rows = decode_red_rows(get_str(qrow, "RED Rows"));
            const auto prop = decode_match(get_str(qrow, "RED Match Property", "precedence") + "=0");
            q.red_params.match_property = prop.empty() ? MatchKind::Precedence : prop.front().kind;
            q.red_params.ce_marking = get_int(qrow, "CE Marking", 0) != 0;
            q.low_latency = get_int(qrow, "Low Latency", 0) != 0;
            p.queues.push_back(q);
        }
        cfg.qos_profiles.push_back(p);
    }
    for (ObjId row : rows_of(ip_module, "CAR Profiles")) {
        CarProfile p;
        p.name = get_str(row, "Name");
        for (ObjId crow : rows_of(row, "Class Configuration")) {
            CarClass c;
            c.match = decode_match(get_str(crow, "Match Info", "any"));
            c.average_rate = get_dbl(crow, "Average Rate", 0);
            c.conform_burst = get_dbl(crow, "Conform Burst Size", 0);
            c.excess_burst = get_dbl(crow, "Excess Burst Size", 0);
            c.conform_action = static_cast<CarAction>(get_int(crow, "Conform Action", 0));
            c.exceed_action = static_cast<CarAction>(get_int(crow, "Exceed Action", 1));
            c.conform_set_dscp = static_cast<std::int32_t>(get_int(crow, "Conform Set DSCP", -1));
            c.conform_set_precedence = static_cast<std::int32_t>(get_int(crow, "Conform Set Precedence", -1));
            c.exceed_set_dscp = static_cast<std::int32_t>(get_int(crow, "Exceed Set DSCP", -1));
            c.exceed_set_precedence = static_cast<std::int32_t>(get_int(crow, "Exceed Set Precedence", -1));
            p.classes.push_back(c);
        }
        cfg.car_profiles.push_back(p);
    }
    return cfg;
}

}  // namespace netlab::ip
