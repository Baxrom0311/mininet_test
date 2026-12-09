#include "netlab/tcp/params.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <string>
#include <utility>

namespace netlab::tcp {
namespace {

// A row's symbol map: display string -> number. Numeric labels map to their own value, which the
// loader needs because the stored base default of a plain numeric row is itself a symbol string.
using Symbols = std::vector<std::pair<std::string_view, double>>;

const Symbols& symbols_of(std::string_view row) {
    static const std::map<std::string_view, Symbols> kMap = {
        {"Maximum Segment Size",
         {{"Auto-Assigned", static_cast<double>(TCPC_MSS_AUTO_ASSIGNED)},
          {"536", 536},
          {"ATM", 4430},
          {"Ethernet", 1460},
          {"FDDI", 4430},
          {"Frame Relay", 3992},
          {"Token Ring (4Mbps)", 4424},
          {"Token Ring (16Mbps)", 16874},
          {"WLAN", 2264}}},
        {"Receive Buffer", {{"8760", 8760}, {"32768", 32768}, {"65535", 65535}, {"Default", -1}}},
        {"Receive Buffer Adjustment", {{"None", 0}, {"Windows Based", 1}, {"Solaris Based", 2}}},
        {"Receive Buffer Usage Threshold", {{"0.0", 0.0}, {"0.25", 0.25}, {"0.5", 0.5}, {"0.75", 0.75}, {"1.0", 1.0}}},
        {"Delayed ACK Mechanism", {{"Clock Based", 0}, {"Segment/Clock Based", 1}}},
        {"Maximum ACK Delay", {{"0.001", 0.001}, {"0.050", 0.05}, {"0.200", 0.2}}},
        {"Maximum ACK Segments", {{"1", 1}, {"2", 2}, {"3", 3}, {"4", 4}, {"5", 5}}},
        {"Slow-Start Initial Count", {{"1", 1}, {"2", 2}, {"4", 4}, {"As defined in RFC-2414", -1}}},
        {"Fast Retransmit", {{"Enabled", 1}, {"Disabled", 0}}},
        {"Duplicate ACK Threshold", {{"1", 1}, {"2", 2}, {"3", 3}}},
        {"Fast Recovery", {{"Disabled", 0}, {"Reno", 1}, {"New Reno", 2}}},
        {"Window Scaling", {{"Enabled", 1}, {"Disabled", 0}, {"Passive", 2}}},
        {"Selective ACK (SACK)", {{"Enabled", 1}, {"Disabled", 0}, {"Passive", 2}}},
        {"ECN Capability", {{"Enabled", 1}, {"Disabled", 0}, {"Passive", 2}}},
        {"Segment Send Threshold", {{"Byte Boundary", 1}, {"MSS Boundary", 0}}},
        {"Active Connection Threshold", {{"Unlimited", -1}, {"8", 8}, {"16", 16}, {"32", 32}, {"64", 64}}},
        {"Nagle Algorithm", {{"Disabled", 0}, {"Enabled", 1}, {"Per-Send", 2}}},
        {"Karn's Algorithm", {{"Enabled", 1}, {"Disabled", 0}}},
        {"Timestamp.Status", {{"Enabled", 1}, {"Disabled", 0}, {"Passive", 2}}},
        {"Timestamp.Clock Tick (ms)", {{"1", 1}, {"10", 10}, {"200", 200}, {"500", 500}, {"1000", 1000}}},
        {"Initial Sequence Number", {{"Auto Compute", -1}, {"0", 0}}},
        {"Retransmission Thresholds.Mode", {{"Attempts Based", 0}, {"Time Based", 1}}},
        {"Retransmission Thresholds.Maximum Connect Attempts", {{"Not Applicable", -1}, {"3", 3}, {"5", 5}}},
        {"Retransmission Thresholds.Maximum Data Attempts",
         {{"Not Applicable", -1}, {"3", 3}, {"5", 5}, {"6", 6}}},
        {"Retransmission Thresholds.Maximum Connect Interval",
         {{"Not Applicable", -1}, {"75", 75}, {"180", 180}, {"240", 240}, {"300", 300}, {"480", 480}}},
        {"Retransmission Thresholds.Maximum Data Interval",
         {{"Not Applicable", -1}, {"300", 300}, {"480", 480}, {"600", 600}}},
        {"Initial RTO", {{"0.5", 0.5}, {"1.0", 1.0}, {"2.0", 2.0}, {"3.0", 3.0}}},
        {"Minimum RTO", {{"0.25", 0.25}, {"0.5", 0.5}, {"1.0", 1.0}, {"1.5", 1.5}}},
        {"Maximum RTO", {{"30", 30}, {"64", 64}, {"120", 120}, {"240", 240}}},
        {"RTT Gain", {{"0.1", 0.1}, {"0.125", 0.125}, {"0.15", 0.15}, {"0.2", 0.2}}},
        {"Deviation Gain", {{"0.1", 0.1}, {"0.25", 0.25}, {"0.4", 0.4}}},
        {"RTT Deviation Coefficient", {{"2.0", 2.0}, {"4.0", 4.0}, {"6.0", 6.0}}},
        {"Timer Granularity", {{"Not Used", -1}, {"0.2", 0.2}, {"0.5", 0.5}, {"1.0", 1.0}}},
        {"Persistence Timeout", {{"0.5", 0.5}, {"1.0", 1.0}, {"5.0", 5.0}, {"60.0", 60.0}}},
        {"Connection Information", {{"Print", 1}, {"Do Not Print", 0}}},
        {"Acceleration.Accelerated Open", {{"Disabled", 0}, {"Enabled", 1}}},
        {"Acceleration.Send FIN with Data", {{"Disabled", 0}, {"Enabled", 1}}},
    };
    static const Symbols kEmpty{};
    auto it = kMap.find(row);
    return it == kMap.end() ? kEmpty : it->second;
}

// Numeric value of an attribute value. Strings are resolved through the row's symbol map first
// and then parsed as a plain number ("8,760" and "8760" both parse).
std::optional<double> numeric(std::string_view row, const process::AttrValue& v, bool& symbolic_unknown) {
    symbolic_unknown = false;
    if (const auto* i = std::get_if<std::int64_t>(&v)) return static_cast<double>(*i);
    if (const auto* d = std::get_if<double>(&v)) return *d;
    if (const auto* s = std::get_if<std::string>(&v)) {
        for (const auto& [name, value] : symbols_of(row))
            if (name == *s) return value;
        std::string digits;
        digits.reserve(s->size());
        for (char c : *s)
            if (c != ',' && c != ' ') digits.push_back(c);
        double out = 0;
        const char* begin = digits.data();
        const char* end = begin + digits.size();
        auto r = std::from_chars(begin, end, out);
        if (r.ec == std::errc{} && r.ptr == end) return out;
        symbolic_unknown = true;
        return std::nullopt;
    }
    return std::nullopt;
}

std::int64_t to_int(double d) { return static_cast<std::int64_t>(std::llround(d)); }

OptStatus to_opt(double d) {
    const std::int64_t i = to_int(d);
    return i == 1 ? OptStatus::enabled : (i == 2 ? OptStatus::passive : OptStatus::disabled);
}

// One preset row: the attribute row name and the value it stores (number or symbol).
struct Override {
    std::string_view row;
    process::AttrValue value;
};

Override ov(std::string_view row, double d) { return {row, process::AttrValue{d}}; }
Override ovi(std::string_view row, std::int64_t i) { return {row, process::AttrValue{i}}; }
Override ovs(std::string_view row, std::string_view s) { return {row, process::AttrValue{std::string(s)}}; }

// The compound's own presets for the `Retransmission Thresholds` row (section 7.1).
std::vector<Override> retrans_preset(std::string_view name) {
    if (name == "Attempts Based")
        return {ovs("Retransmission Thresholds.Maximum Connect Interval", "Not Applicable"),
                ovs("Retransmission Thresholds.Maximum Data Interval", "Not Applicable")};
    if (name == "Time Based")
        return {ovs("Retransmission Thresholds.Mode", "Time Based"),
                ovs("Retransmission Thresholds.Maximum Connect Attempts", "Not Applicable"),
                ovs("Retransmission Thresholds.Maximum Data Attempts", "Not Applicable")};
    if (name == "Windows 2000")
        return {ovi("Retransmission Thresholds.Maximum Connect Attempts", 2),
                ovi("Retransmission Thresholds.Maximum Data Attempts", 5),
                ovs("Retransmission Thresholds.Maximum Connect Interval", "Not Applicable"),
                ovs("Retransmission Thresholds.Maximum Data Interval", "Not Applicable")};
    if (name == "HP-UX 10.x/11.x")
        return {ovs("Retransmission Thresholds.Mode", "Time Based"),
                ovs("Retransmission Thresholds.Maximum Connect Attempts", "Not Applicable"),
                ovs("Retransmission Thresholds.Maximum Data Attempts", "Not Applicable"),
                ov("Retransmission Thresholds.Maximum Connect Interval", 75),
                ov("Retransmission Thresholds.Maximum Data Interval", 600)};
    return {};
}

struct Preset {
    std::string_view name;
    int rows = 0;  // the override count the file stores (section 7.2)
    std::vector<Override> overrides;
    std::string_view retrans_row;  // preset of the Retransmission Thresholds compound, "" = none
};

const std::vector<Preset>& presets() {
    static const std::vector<Preset> kPresets = [] {
        std::vector<Preset> p;
        p.push_back({"Default",
                     6,
                     {ovi("Receive Buffer", 8760), ovs("Receive Buffer Adjustment", "None"),
                      ovs("Fast Retransmit", "Enabled"), ovs("Fast Recovery", "Reno"),
                      ovs("Selective ACK (SACK)", "Disabled")},
                     "Attempts Based"});
        p.push_back({"Tahoe", 3, {ovs("Version/Flavor", "Tahoe"), ovs("Fast Retransmit", "Enabled")}, "Attempts Based"});
        p.push_back({"Reno",
                     4,
                     {ovs("Version/Flavor", "Reno"), ovs("Fast Retransmit", "Enabled"), ovs("Fast Recovery", "Reno")},
                     "Attempts Based"});
        p.push_back({"New Reno",
                     3,
                     {ovs("Version/Flavor", "New Reno"), ovs("Fast Retransmit", "Enabled"),
                      ovs("Fast Recovery", "New Reno")},
                     ""});
        p.push_back({"SACK",
                     4,
                     {ovs("Version/Flavor", "SACK"), ovs("Fast Retransmit", "Enabled"), ovs("Fast Recovery", "Reno"),
                      ovs("Selective ACK (SACK)", "Enabled")},
                     ""});
        p.push_back({"NT (3.5/4.0)",
                     7,
                     {ovs("Version/Flavor", "NT (3.5/4.0)"), ovs("Receive Buffer Adjustment", "Windows Based"),
                      ovi("Slow-Start Initial Count", 2), ovs("Nagle Algorithm", "Enabled"),
                      ovs("Karn's Algorithm", "Enabled"), ov("Initial RTO", 3.0), ov("Minimum RTO", 0.5)},
                     ""});
        p.push_back({"Windows 98",
                     9,
                     {ovs("Version/Flavor", "Windows 98"), ovs("Receive Buffer Adjustment", "Windows Based"),
                      ovi("Slow-Start Initial Count", 1), ovs("Fast Retransmit", "Enabled"),
                      ovs("Fast Recovery", "Reno"), ovs("Window Scaling", "Enabled"),
                      ovs("Selective ACK (SACK)", "Enabled"), ov("Initial RTO", 3.0), ov("Minimum RTO", 0.5)},
                     ""});
        p.push_back({"Windows 2000",
                     11,
                     {ovs("Version/Flavor", "Windows 2000"), ovi("Receive Buffer", 16384),
                      ovs("Receive Buffer Adjustment", "Windows Based"), ovi("Slow-Start Initial Count", 2),
                      ovs("Fast Retransmit", "Enabled"), ovi("Duplicate ACK Threshold", 2),
                      ovs("Fast Recovery", "Reno"), ovs("Selective ACK (SACK)", "Enabled"),
                      ovs("Timestamp.Status", "Disabled"), ov("Minimum RTO", 0.5)},
                     "Windows 2000"});
        p.push_back({"Windows XP",
                     8,
                     {ovs("Version/Flavor", "Windows XP"), ovi("Receive Buffer", 16384),
                      ovs("Receive Buffer Adjustment", "Windows Based"), ovi("Slow-Start Initial Count", 1),
                      ovs("Fast Retransmit", "Enabled"), ovi("Duplicate ACK Threshold", 2),
                      ovs("Fast Recovery", "Reno"), ovs("Selective ACK (SACK)", "Enabled")},
                     ""});
        // The Solaris rows store Maximum ACK Delay as the raw double 0.1, which is outside the
        // row's symbol map {0.001, 0.050, 0.200}: the loader must accept a raw value.
        p.push_back({"Solaris 2.6",
                     12,
                     {ovs("Version/Flavor", "Solaris 2.6"), ovi("Receive Buffer", 8192),
                      ovs("Receive Buffer Adjustment", "Solaris Based"), ov("Maximum ACK Delay", 0.1),
                      ovs("Fast Retransmit", "Enabled"), ovs("Fast Recovery", "Reno"),
                      ovs("Window Scaling", "Passive"), ovs("Timestamp.Status", "Passive"), ov("Initial RTO", 0.5),
                      ov("Minimum RTO", 0.2), ov("Maximum RTO", 240),
                      ov("Retransmission Thresholds.Maximum Connect Interval", 240)},
                     "Time Based"});
        p.push_back({"Solaris 2.7",
                     13,
                     {ovs("Version/Flavor", "Solaris 2.7"), ovi("Receive Buffer", 8192),
                      ovs("Receive Buffer Adjustment", "Solaris Based"), ovs("Maximum ACK Delay", "0.050"),
                      ovs("Fast Retransmit", "Enabled"), ovs("Fast Recovery", "Reno"),
                      ovs("Window Scaling", "Passive"), ovs("Selective ACK (SACK)", "Passive"),
                      ovs("Timestamp.Status", "Passive"), ov("Initial RTO", 0.5), ov("Minimum RTO", 0.2),
                      ov("Maximum RTO", 240), ov("Retransmission Thresholds.Maximum Connect Interval", 240)},
                     "Time Based"});
        p.push_back({"Solaris 2.8",
                     13,
                     {ovs("Version/Flavor", "Solaris 2.8"), ovi("Receive Buffer", 24576),
                      ovs("Receive Buffer Adjustment", "Solaris Based"), ov("Maximum ACK Delay", 0.1),
                      ovi("Slow-Start Initial Count", 4), ovs("Fast Retransmit", "Enabled"),
                      ovs("Fast Recovery", "Reno"), ovs("Window Scaling", "Passive"),
                      ovs("Selective ACK (SACK)", "Enabled"), ovs("Timestamp.Status", "Passive"),
                      ov("Minimum RTO", 0.4), ov("Maximum RTO", 60),
                      ov("Retransmission Thresholds.Maximum Connect Interval", 240)},
                     "Time Based"});
        p.push_back({"Solaris 2.9",
                     14,
                     {ovs("Version/Flavor", "Solaris 2.9"), ovi("Receive Buffer", 49152),
                      ovs("Receive Buffer Adjustment", "Solaris Based"), ov("Maximum ACK Delay", 0.1),
                      ovi("Slow-Start Initial Count", 4), ovs("Fast Retransmit", "Enabled"),
                      ovs("Fast Recovery", "Reno"), ovs("Window Scaling", "Passive"),
                      ovs("Selective ACK (SACK)", "Enabled"), ovs("ECN Capability", "Passive"),
                      ovs("Timestamp.Status", "Passive"), ov("Minimum RTO", 0.4), ov("Maximum RTO", 60),
                      ov("Retransmission Thresholds.Maximum Connect Interval", 480)},
                     "Time Based"});
        p.push_back({"HP-UX 10.x/11.x",
                     12,
                     {ovs("Version/Flavor", "HP-UX 10.x.11.x"), ovi("Receive Buffer", 32768),
                      ov("Maximum ACK Delay", 0.05), ovs("Slow-Start Initial Count", "As defined in RFC-2414"),
                      ovs("Fast Retransmit", "Enabled"), ovs("Fast Recovery", "Reno"),
                      ovs("Selective ACK (SACK)", "Passive"), ovs("Timestamp.Status", "Passive"),
                      ov("Initial RTO", 0.5), ov("Minimum RTO", 0.5), ov("Maximum RTO", 60)},
                     "HP-UX 10.x/11.x"});
        // "As Specified" is a label outside the Receive Buffer Adjustment enumeration; the loader
        // keeps the base default and logs it (sim/docs/spec-tcp.md section 15 open point 3).
        p.push_back({"Full-Featured",
                     12,
                     {ovs("Receive Buffer Adjustment", "As Specified"),
                      ovs("Slow-Start Initial Count", "As defined in RFC-2414"), ovs("Fast Retransmit", "Enabled"),
                      ovs("Fast Recovery", "Reno"), ovs("Window Scaling", "Enabled"),
                      ovs("Selective ACK (SACK)", "Enabled"), ovs("ECN Capability", "Enabled"),
                      ovs("Nagle Algorithm", "Enabled"), ovs("Timestamp.Status", "Enabled"), ov("Initial RTO", 1.0),
                      ov("Minimum RTO", 0.5)},
                     "Attempts Based"});
        return p;
    }();
    return kPresets;
}

}  // namespace

SimTime TcpParams::granularity() const {
    if (timer_granularity <= 0) return SimTime{};
    return SimTime::from_seconds(timer_granularity);
}

Flavour TcpParams::flavour(bool sack_negotiated, std::vector<std::string>* log) const {
    Flavour f = Flavour::basic;
    if (fast_retransmit) {
        switch (fast_recovery) {
            case FastRecovery::reno: f = Flavour::reno; break;
            case FastRecovery::new_reno: f = Flavour::new_reno; break;
            case FastRecovery::none: f = Flavour::tahoe; break;
        }
    } else if (fast_recovery != FastRecovery::none) {
        f = Flavour::reno;
        if (log) log->emplace_back("fast recovery requires fast retransmit (Reno requires Tahoe): using Reno");
    }
    if (sack_negotiated && (f == Flavour::basic || f == Flavour::tahoe)) {
        if (log) log->emplace_back("SACK requires at least Reno: using Reno");
        f = Flavour::reno;
    }
    return f;
}

std::vector<std::string_view> tcp_attr_rows() {
    return {"Maximum Segment Size",
            "Receive Buffer",
            "Receive Buffer Adjustment",
            "Receive Buffer Usage Threshold",
            "Delayed ACK Mechanism",
            "Maximum ACK Delay",
            "Maximum ACK Segments",
            "Slow-Start Initial Count",
            "Fast Retransmit",
            "Duplicate ACK Threshold",
            "Fast Recovery",
            "Window Scaling",
            "Selective ACK (SACK)",
            "ECN Capability",
            "Segment Send Threshold",
            "Active Connection Threshold",
            "Nagle Algorithm",
            "Karn's Algorithm",
            "Timestamp.Status",
            "Timestamp.Clock Tick (ms)",
            "Initial Sequence Number",
            "Retransmission Thresholds.Mode",
            "Retransmission Thresholds.Maximum Connect Attempts",
            "Retransmission Thresholds.Maximum Data Attempts",
            "Retransmission Thresholds.Maximum Connect Interval",
            "Retransmission Thresholds.Maximum Data Interval",
            "Initial RTO",
            "Minimum RTO",
            "Maximum RTO",
            "RTT Gain",
            "Deviation Gain",
            "RTT Deviation Coefficient",
            "Timer Granularity",
            "Persistence Timeout",
            "Connection Information",
            "Acceleration.Accelerated Open",
            "Acceleration.Send FIN with Data",
            "Version/Flavor"};
}

std::optional<std::string> apply_tcp_attr(TcpParams& p, std::string_view row, const process::AttrValue& v) {
    if (row == "Version/Flavor") {
        if (const auto* s = std::get_if<std::string>(&v)) {
            p.version_flavor = *s;
            return std::nullopt;
        }
        return std::string("Version/Flavor must be a string");
    }
    if (row == "Retransmission Thresholds") {
        if (const auto* s = std::get_if<std::string>(&v)) {
            auto rows = retrans_preset(*s);
            if (rows.empty()) return "unknown Retransmission Thresholds preset '" + *s + "'";
            // A compound attribute's value is a complete row set: the preset starts from the
            // base defaults of its rows, it does not merge with what was there before.
            p.retrans = RetransThresholds{};
            for (const auto& o : rows)
                if (auto e = apply_tcp_attr(p, o.row, o.value)) return e;
            return std::nullopt;
        }
        return std::string("Retransmission Thresholds takes a preset name");
    }
    bool unknown_symbol = false;
    auto num = numeric(row, v, unknown_symbol);
    if (!num) {
        std::string text = std::get_if<std::string>(&v) ? *std::get_if<std::string>(&v) : std::string("<non-string>");
        if (unknown_symbol)
            return "value '" + text + "' of '" + std::string(row) + "' is not in the attribute's symbol map";
        return "value of '" + std::string(row) + "' is not a number";
    }
    const double d = *num;
    if (row == "Maximum Segment Size") {
        p.mss = to_int(d);
    } else if (row == "Receive Buffer") {
        p.recv_buffer = to_int(d);
    } else if (row == "Receive Buffer Adjustment") {
        const std::int64_t i = to_int(d);
        if (i < 0 || i > 2) return "Receive Buffer Adjustment out of range";
        p.recv_buffer_adjust = static_cast<BufferAdjust>(i);
    } else if (row == "Receive Buffer Usage Threshold") {
        p.recv_buffer_threshold = d;
    } else if (row == "Delayed ACK Mechanism") {
        p.delayed_ack = to_int(d) == 0 ? DelayedAckMode::clock_based : DelayedAckMode::segment_and_clock;
    } else if (row == "Maximum ACK Delay") {
        p.max_ack_delay = d;
    } else if (row == "Maximum ACK Segments") {
        p.max_ack_segments = to_int(d);
    } else if (row == "Slow-Start Initial Count") {
        p.slow_start_initial_count = to_int(d);
    } else if (row == "Fast Retransmit") {
        p.fast_retransmit = to_int(d) != 0;
    } else if (row == "Duplicate ACK Threshold") {
        p.dup_ack_threshold = to_int(d);
    } else if (row == "Fast Recovery") {
        const std::int64_t i = to_int(d);
        if (i < 0 || i > 2) return "Fast Recovery out of range";
        p.fast_recovery = static_cast<FastRecovery>(i);
    } else if (row == "Window Scaling") {
        p.window_scaling = to_opt(d);
    } else if (row == "Selective ACK (SACK)") {
        p.sack = to_opt(d);
    } else if (row == "ECN Capability") {
        p.ecn = to_opt(d);
    } else if (row == "Segment Send Threshold") {
        p.segment_send_threshold = to_int(d) != 0 ? SendThreshold::byte_boundary : SendThreshold::mss_boundary;
    } else if (row == "Active Connection Threshold") {
        p.active_conn_threshold = to_int(d);
    } else if (row == "Nagle Algorithm") {
        const std::int64_t i = to_int(d);
        if (i < 0 || i > 2) return "Nagle Algorithm out of range";
        p.nagle = static_cast<NagleMode>(i);
    } else if (row == "Karn's Algorithm") {
        p.karn = to_int(d) != 0;
    } else if (row == "Timestamp.Status") {
        p.timestamp = to_opt(d);
    } else if (row == "Timestamp.Clock Tick (ms)") {
        p.timestamp_clock_tick_ms = d;
    } else if (row == "Initial Sequence Number") {
        p.initial_seq_num = to_int(d);
    } else if (row == "Retransmission Thresholds.Mode") {
        p.retrans.mode = to_int(d) != 0 ? RetransLimitMode::time_based : RetransLimitMode::attempts_based;
    } else if (row == "Retransmission Thresholds.Maximum Connect Attempts") {
        p.retrans.connect_attempts = to_int(d);
    } else if (row == "Retransmission Thresholds.Maximum Data Attempts") {
        p.retrans.data_attempts = to_int(d);
    } else if (row == "Retransmission Thresholds.Maximum Connect Interval") {
        p.retrans.connect_interval = d;
    } else if (row == "Retransmission Thresholds.Maximum Data Interval") {
        p.retrans.data_interval = d;
    } else if (row == "Initial RTO") {
        p.initial_rto = d;
    } else if (row == "Minimum RTO") {
        p.rto_min = d;
    } else if (row == "Maximum RTO") {
        p.rto_max = d;
    } else if (row == "RTT Gain") {
        p.rtt_gain = d;
    } else if (row == "Deviation Gain") {
        p.deviation_gain = d;
    } else if (row == "RTT Deviation Coefficient") {
        p.deviation_coefficient = d;
    } else if (row == "Timer Granularity") {
        p.timer_granularity = d;
    } else if (row == "Persistence Timeout") {
        p.persistence_timeout = d;
    } else if (row == "Connection Information") {
        p.print_connection_info = to_int(d) != 0;
    } else if (row == "Acceleration.Accelerated Open") {
        p.accelerated_open = to_int(d) != 0;
    } else if (row == "Acceleration.Send FIN with Data") {
        p.send_fin_with_data = to_int(d) != 0;
    } else {
        return "unknown TCP Parameters row '" + std::string(row) + "'";
    }
    return std::nullopt;
}

std::optional<PresetResult> tcp_preset(std::string_view name) {
    for (const Preset& pr : presets()) {
        if (pr.name != name) continue;
        PresetResult out;
        out.overrides = pr.rows;
        if (!pr.retrans_row.empty())
            for (const auto& o : retrans_preset(pr.retrans_row))
                if (auto e = apply_tcp_attr(out.params, o.row, o.value)) out.warnings.push_back(*e);
        for (const auto& o : pr.overrides)
            if (auto e = apply_tcp_attr(out.params, o.row, o.value)) out.warnings.push_back(*e);
        return out;
    }
    return std::nullopt;
}

std::vector<std::string_view> tcp_preset_names() {
    std::vector<std::string_view> names;
    names.reserve(presets().size());
    for (const Preset& p : presets()) names.push_back(p.name);
    return names;
}

}  // namespace netlab::tcp
