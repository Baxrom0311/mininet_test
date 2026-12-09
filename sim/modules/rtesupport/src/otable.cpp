#include "netlab/rtesupport/otable.hpp"

#include <charconv>
#include <cmath>
#include <format>

namespace netlab::rtesupport {

namespace {

constexpr std::string_view kGolrPrefix = "Gateway of last resort is";

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

std::optional<std::int64_t> to_int(std::string_view s) {
    s = trim(s);
    if (s.empty()) return std::nullopt;
    std::int64_t v = 0;
    const auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    if (r.ec != std::errc{} || r.ptr != s.data() + s.size()) return std::nullopt;
    return v;
}

std::string iface_name_of(const ip::IfaceTable* ifaces, std::int32_t index) {
    if (index == kIfaceNull0) return "Null0";
    if (index == kIfaceInvalid) return "Unresolved";
    if (index == kIfaceLsp) return "LSP";
    if (ifaces != nullptr && ifaces->valid(index)) return ifaces->at(index).name;
    return std::format("IF{}", index);
}

}  // namespace

const std::array<std::string_view, kOtColumns>& ot_column_tags() {
    static const std::array<std::string_view, kOtColumns> v = {"DestAddr",    "SrcProto",    "AdminDist",
                                                               "RouteMetric", "NextHopAddr", "NextHopNode",
                                                               "OutgoingIfc", "NextHopLsp",  "InsertTime"};
    return v;
}

const std::array<std::string_view, kOtColumns>& ot_column_titles() {
    static const std::array<std::string_view, kOtColumns> v = {
        "Destination", "Source Protocol", "Route Preference",   "Metric",                 "Next Hop Address",
        "Next Hop Node", "Outgoing Interface", "Outgoing LSP", "Insertion Time (secs)"};
    return v;
}

std::string ot_table_name(Family f, std::optional<double> at_seconds) {
    if (f == Family::Ipv6) {
        // The IPv6 table has no end-of-simulation form.
        return std::format("Performance.IPv6 Forwarding Table at {} seconds",
                           static_cast<long long>(std::floor(at_seconds.value_or(0))));
    }
    if (!at_seconds.has_value()) return "Performance.IP Forwarding Table at End of Simulation";
    return std::format("Performance.IP Forwarding Table at {} seconds",
                       static_cast<long long>(std::floor(*at_seconds)));
}

std::string ot_flow_analysis_table_name() { return "Performance.IPv4 Forwarding Table"; }

OtTable export_forwarding_table(const CommonRouteTable& table, Family f, std::optional<double> at_seconds,
                                const ip::IfaceTable* ifaces) {
    OtTable out;
    out.name = ot_table_name(f, at_seconds);
    for (const RouteEntry* e : table.entries()) {
        if (e->dest_prefix.family != f) continue;
        if (e->flag(entry_flag::kDontDisplay)) continue;
        bool first = true;
        for (const NextHop& h : e->hops()) {
            OtRow row;
            if (first) row.cells[0] = e->dest_prefix.to_string();
            row.cells[1] = std::string(proto_name(protocol_of(e->route_src_proto)));
            if (as_of(e->route_src_proto) != 0) {
                row.cells[1] += std::format(" {}", as_of(e->route_src_proto));
            }
            row.cells[2] = std::to_string(e->admin_distance);
            row.cells[3] = std::format("{}", static_cast<std::int64_t>(h.route_metric));
            if (h.port.iface == kIfaceLsp) {
                row.cells[4] = "LSP";
            } else if (!h.next_hop.valid()) {
                row.cells[4] = "N/A";
            } else {
                row.cells[4] = h.next_hop.to_string();
            }
            row.cells[5] = "N/A";  // the next-hop node column is ignored on import
            row.cells[6] = iface_name_of(ifaces, h.port.iface);
            row.cells[7] = h.port.iface == kIfaceLsp ? std::format("LSP{}", h.port.minor_port) : std::string{};
            row.cells[8] = std::format("{:.6f}", h.insert_time.seconds());
            out.rows.push_back(row);
            first = false;
        }
    }
    // The two gateway-of-last-resort shapes (spec 16.3).
    OtRow golr;
    golr.cells[0] = std::string(kGolrPrefix);
    if (const RouteEntry* g = table.gateway_of_last_resort(); g != nullptr) {
        const auto& hops = g->hops();
        const std::string via = hops.empty() ? std::string("N/A") : hops.front().next_hop.to_string();
        golr.cells[1] = std::format("{} to network {}", via, g->dest_prefix.a4.to_string());
    } else {
        golr.cells[1] = "not set";
    }
    out.rows.push_back(golr);
    return out;
}

std::string to_text(const OtTable& t) {
    std::string s;
    s += t.name;
    s += '\n';
    for (std::size_t i = 0; i < kOtColumns; ++i) {
        if (i != 0) s += '\t';
        s += ot_column_tags()[i];
    }
    s += '\n';
    for (std::size_t i = 0; i < kOtColumns; ++i) {
        if (i != 0) s += '\t';
        s += ot_column_titles()[i];
    }
    s += '\n';
    for (const OtRow& r : t.rows) {
        for (std::size_t i = 0; i < kOtColumns; ++i) {
            if (i != 0) s += '\t';
            s += r.cells[i];
        }
        s += '\n';
    }
    return s;
}

std::optional<OtTable> parse_text(std::string_view text) {
    OtTable out;
    std::size_t line_no = 0;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        const std::size_t nl = text.find('\n', pos);
        std::string_view line = text.substr(pos, nl == std::string_view::npos ? std::string_view::npos : nl - pos);
        pos = nl == std::string_view::npos ? text.size() + 1 : nl + 1;
        if (line_no == 0) {
            out.name = std::string(trim(line));
            ++line_no;
            continue;
        }
        ++line_no;
        if (line_no <= 3) continue;  // the two header lines
        if (trim(line).empty()) continue;
        OtRow row;
        std::size_t col = 0;
        std::size_t p = 0;
        while (col < kOtColumns) {
            const std::size_t tab = line.find('\t', p);
            std::string_view cell =
                line.substr(p, tab == std::string_view::npos ? std::string_view::npos : tab - p);
            row.cells[col] = std::string(trim(cell));
            ++col;
            if (tab == std::string_view::npos) break;
            p = tab + 1;
        }
        out.rows.push_back(row);
    }
    if (out.name.empty()) return std::nullopt;
    return out;
}

std::optional<RouteProcId> routeproc_from_name(std::string_view text) {
    text = trim(text);
    if (text.empty()) return std::nullopt;
    // `EBGP` maps to BGP: the Flow Analysis engine writes EBGP where DES writes BGP (spec 16.6).
    if (text == "EBGP") return routeproc_id(RouteProto::Bgp);
    for (std::int32_t code = 0; code < kProtoCount; ++code) {
        if (proto_name(code) == text) return routeproc_id(code, 0);
    }
    const std::size_t sp = text.rfind(' ');
    if (sp == std::string_view::npos) return std::nullopt;
    const std::string_view head = text.substr(0, sp);
    const auto n = to_int(text.substr(sp + 1));
    if (!n.has_value()) return std::nullopt;
    for (std::int32_t code = 0; code < kProtoCount; ++code) {
        if (proto_name(code) == head) return routeproc_id(code, static_cast<std::uint32_t>(*n));
    }
    return std::nullopt;
}

ImportResult import_forwarding_table(CommonRouteTable& table, const OtTable& t, const ip::IfaceTable* ifaces) {
    ImportResult out;
    out.ok = true;
    Prefix prefix{};
    bool prefix_valid = false;
    bool saw_default = false;
    for (const OtRow& r : t.rows) {
        // col 0: the destination must contain "/"; a trailing "*" marker on the length is cut.
        std::string dest = r.cells[0];
        if (dest == kGolrPrefix) {
            // The gateway-of-last-resort row: unless a 0/0 route was already seen, the text
            // after the last space of the protocol cell is a default network (spec 16.5).
            const std::string& proto_cell = r.cells[1];
            if (proto_cell.find("to network") != std::string::npos && !saw_default) {
                const std::size_t sp = proto_cell.rfind(' ');
                if (sp != std::string::npos) {
                    if (auto a = netaddr::Ipv4Address::parse(proto_cell.substr(sp + 1))) {
                        (void)table.default_network_add(*a);
                    }
                }
            }
            continue;
        }
        const std::size_t slash = dest.find('/');
        if (slash != std::string::npos) {
            std::string len_text = dest.substr(slash + 1);
            if (!len_text.empty() && len_text.back() == '*') len_text.pop_back();
            auto addr = netaddr::Ipv4Address::parse(dest.substr(0, slash));
            auto len = to_int(len_text);
            if (!addr || !len.has_value() || *len < 0 || *len > 32) {
                prefix_valid = false;
            } else {
                prefix = Prefix::v4(netaddr::Ipv4Prefix{*addr, static_cast<unsigned>(*len)});
                prefix_valid = true;
                if (addr->is_unspecified() && *len == 0) saw_default = true;
            }
        }
        // col 1: the source protocol.
        auto proto = routeproc_from_name(r.cells[1]);
        // col 2: the route preference, an integer in [0, 65535].
        auto pref = to_int(r.cells[2]);
        if (!prefix_valid || !proto.has_value() || !pref.has_value() || *pref < 0 || *pref > 65535) {
            ++out.rows_skipped;
            continue;
        }
        // col 3: the metric.
        const auto metric = to_int(r.cells[3]).value_or(0);
        // col 4 / col 6: the next hop and the outgoing interface.
        AddRequest req;
        req.prefix = prefix;
        req.proto = *proto;
        req.admin_distance = *pref;
        req.metric = static_cast<double>(metric);
        req.opt.indirect_next_hop = true;
        const std::string& iface_cell = r.cells[6];
        if (iface_cell == "Unresolved") {
            req.port = PortInfo{kIfaceInvalid, 0};
        } else if (iface_cell == "Null0") {
            req.port = PortInfo{kIfaceNull0, 0};
        } else if (r.cells[4] == "LSP") {
            req.port = PortInfo{kIfaceLsp, 0};
        } else {
            std::int32_t index = kIfaceInvalid;
            if (ifaces != nullptr) {
                for (std::size_t k = 0; k < ifaces->size(); ++k) {
                    if (ifaces->at(static_cast<std::int32_t>(k)).name == iface_cell) {
                        index = static_cast<std::int32_t>(k);
                        break;
                    }
                }
            }
            if (index == kIfaceInvalid && iface_cell.rfind("IF", 0) == 0) {
                if (auto n = to_int(std::string_view(iface_cell).substr(2)); n.has_value()) {
                    index = static_cast<std::int32_t>(*n);
                }
            }
            if (index != kIfaceInvalid && ifaces != nullptr && !ifaces->valid(index)) {
                ++out.rows_skipped;
                continue;
            }
            req.port = PortInfo{index, 0};
        }
        if (r.cells[4] != "N/A" && r.cells[4] != "LSP") {
            if (auto a = netaddr::Ipv4Address::parse(r.cells[4])) req.next_hop = Address::v4(*a);
        }
        if (req.port.iface == kIfaceInvalid && !req.next_hop.valid()) req.opt.indirect_next_hop = false;
        if (req.port.iface == kIfaceInvalid) {
            // An indirect add refuses an undefined interface index, so an unresolved row goes in
            // through the ordinary path and keeps its undefined port info.
            req.opt.indirect_next_hop = false;
        }
        if (table.add(req).ok) {
            ++out.rows_added;
        } else {
            ++out.rows_skipped;
        }
    }
    return out;
}

}  // namespace netlab::rtesupport
