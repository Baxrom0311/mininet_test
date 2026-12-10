#include <algorithm>
#include <cmath>
#include <charconv>
#include <format>

#include "netlab/eigrp/metric.hpp"

namespace netlab::eigrp {

KValues reduce_mod_256(KValues k) {
    // spec 3.2 step 6: Cisco accepts 0..65535 and stores the value modulo 256; the reference
    // reproduces that with K - 256*floor(K/256), which is what this is.
    auto fold = [](double v) { return v - 256.0 * std::floor(v / 256.0); };
    k.k1 = fold(k.k1);
    k.k2 = fold(k.k2);
    k.k3 = fold(k.k3);
    k.k4 = fold(k.k4);
    k.k5 = fold(k.k5);
    return k;
}

double inverse_bandwidth_from_kbps(double kbps) {
    if (kbps <= 0) return kInfiniteMetric;
    return kBwNormalizationKbps / kbps;
}

double inverse_bandwidth_from_bps(double bps) { return inverse_bandwidth_from_kbps(bps / 1000.0); }

double metric_compute(const MetricComponents& c, const KValues& k, const Deviations& dev) {
    // spec 7.1, first line: a route whose four components are all "no metric configured"
    // propagates as invalid rather than as a number.
    if (c.delay == kInvalidMetric && c.bandwidth == kInvalidMetric && c.reliability == kInvalidMetric &&
        c.load == kInvalidMetric) {
        return kInvalidMetric;
    }
    const double bw = std::floor(c.bandwidth);  // Cisco uses integer arithmetic
    double metric = 0;
    if (c.load >= kLoadInfinite) {
        metric = kInfiniteMetric;
    } else if (k.k5 == 0) {
        metric = k.k1 * bw + (k.k2 * bw) / (256.0 - c.load) + k.k3 * c.delay;
        // The "every K is zero => the metric is 1" special case. The reference omits K1 from
        // the test and returns from inside this branch, so neither the x256 scaling nor the
        // clamp runs and the value that reaches the route is 1, not 256 (19.2, test 21.35).
        const bool others_zero = k.k2 == 0 && k.k3 == 0 && k.k4 == 0 && k.k5 == 0;
        if (others_zero && (dev.opnet_all_zero_k_test || k.k1 == 0)) return 1.0;
    } else if (c.reliability == 0) {
        metric = kInfiniteMetric;
    } else if (dev.opnet_k5_formula) {
        // 19.1: the reference puts K3*delay inside the denominator of the K2 term.
        metric = (k.k1 * bw + (k.k2 * bw) / ((256.0 - c.load) + k.k3 * c.delay)) *
                 (k.k5 / (c.reliability + k.k4));
    } else {
        metric = (k.k1 * bw + (k.k2 * bw) / (256.0 - c.load) + k.k3 * c.delay) *
                 (k.k5 / (c.reliability + k.k4));
    }
    metric = std::floor(metric * kMetricCoefficient);
    return std::min(metric, kInfiniteMetric);
}

double igrp_metric_compute(const MetricComponents& c, const KValues& k, const Deviations& dev) {
    // spec 7.7: IGRP's own expression, which is NOT EIGRP's divided by 256. `igrp_metric_compute`
    // differs from `eigrp_metric_compute` in five ways, so none of EIGRP's deviation switches
    // applies here: IGRP's infinity is 0x7FFFFFFF, it has an extra "inverse bandwidth at or above
    // infinity" branch, it has no "all Ks are zero => 1" case, its K5 branch is parenthesised the
    // way the textbook states it (19.1 is an EIGRP-only defect), and it neither scales by 256 nor
    // clamps, so it returns a raw double.
    (void)dev;
    if (c.delay == kInvalidMetric && c.bandwidth == kInvalidMetric && c.reliability == kInvalidMetric &&
        c.load == kInvalidMetric) {
        return kInvalidMetric;
    }
    const double bw = std::floor(c.bandwidth);
    if (c.load >= kLoadInfinite) return kIgrpInfiniteMetric;
    if (bw >= kIgrpInfiniteMetric) return kIgrpInfiniteMetric;
    if (k.k5 == 0) return k.k1 * bw + (k.k2 * bw) / (256.0 - c.load) + k.k3 * c.delay;
    if (c.reliability == 0) return kIgrpInfiniteMetric;
    return (k.k1 * bw + (k.k2 * bw) / (256.0 - c.load) + k.k3 * c.delay) *
           (k.k5 / (c.reliability + k.k4));
}

MetricComponents route_fields_fill(const MetricComponents& tlv, const MetricComponents& iface) {
    // spec 7.2: delay accumulates, the inverse bandwidth takes the maximum (the minimum real
    // bandwidth), reliability and MTU the minimum, load the maximum.
    MetricComponents out;
    out.delay = tlv.delay + iface.delay;
    out.bandwidth = std::max(tlv.bandwidth, iface.bandwidth);
    out.reliability = std::min(tlv.reliability, iface.reliability);
    out.mtu = std::min(tlv.mtu, iface.mtu);
    out.load = std::max(tlv.load, iface.load);
    return out;
}

void MetricComponentTable::add(double media_speed, double delay) {
    MetricComponentRow r;
    r.media_speed = media_speed;
    r.delay = delay;
    // The reference precomputes this and never reads it (spec 7.5).
    r.bandwidth = media_speed > 0 ? (1.0 / media_speed) * 1.0e7 * 1000.0 : 0.0;
    rows_.push_back(r);
}

void MetricComponentTable::sort() {
    // `eigrp_metric_component_compare_proc`: descending data rate, stable so equal rates keep
    // the file's order.
    std::stable_sort(rows_.begin(), rows_.end(),
                     [](const MetricComponentRow& a, const MetricComponentRow& b) {
                         return a.media_speed > b.media_speed;
                     });
}

double MetricComponentTable::delay_from_iface_speed(double iface_speed) const {
    // spec 7.5, including the detail that the last row is not visited by the loop: it is only
    // reachable through the "<= the slowest row" early return.
    if (rows_.empty()) return -1;
    if (iface_speed >= rows_.front().media_speed) return rows_.front().delay;
    if (iface_speed <= rows_.back().media_speed) return rows_.back().delay;
    for (std::size_t i = 1; i + 1 < rows_.size(); ++i) {
        if (iface_speed >= rows_[i].media_speed) return rows_[i].delay;
    }
    return -1;
}

const MetricComponentTable& MetricComponentTable::shipped() {
    static const MetricComponentTable t = [] {
        MetricComponentTable table;
        table.add(100'000'000.0, 10);
        table.add(16'000'000.0, 63);
        table.add(10'000'000.0, 100);
        table.add(1'544'000.0, 2000);
        table.add(64'000.0, 2000);
        table.add(56'000.0, 2000);
        table.add(10'000.0, 2000);
        table.sort();
        return table;
    }();
    return t;
}

std::expected<MetricComponentTable, std::string> MetricComponentTable::parse(std::string_view text) {
    MetricComponentTable table;
    std::size_t line_no = 0;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        const std::size_t nl = text.find('\n', pos);
        std::string_view line = text.substr(pos, nl == std::string_view::npos ? std::string_view::npos : nl - pos);
        pos = nl == std::string_view::npos ? text.size() + 1 : nl + 1;
        ++line_no;
        if (const std::size_t hash = line.find('#'); hash != std::string_view::npos) line = line.substr(0, hash);
        // Trim.
        while (!line.empty() && (line.front() == ' ' || line.front() == '\t' || line.front() == '\r')) {
            line.remove_prefix(1);
        }
        while (!line.empty() && (line.back() == ' ' || line.back() == '\t' || line.back() == '\r')) {
            line.remove_suffix(1);
        }
        if (line.empty()) continue;
        double values[2] = {0, 0};
        std::size_t count = 0;
        std::size_t p = 0;
        while (p < line.size() && count < 2) {
            while (p < line.size() && (line[p] == ' ' || line[p] == '\t')) ++p;
            const std::size_t start = p;
            while (p < line.size() && line[p] != ' ' && line[p] != '\t') ++p;
            if (start == p) break;
            const std::string token{line.substr(start, p - start)};
            double v = 0;
            const auto* first = token.data();
            const auto* last = token.data() + token.size();
            const auto r = std::from_chars(first, last, v);
            if (r.ec != std::errc{} || r.ptr != last) {
                return std::unexpected(std::format("line {}: '{}' is not a number", line_no, token));
            }
            values[count++] = v;
        }
        if (count != 2) {
            return std::unexpected(std::format("line {}: expected two columns", line_no));
        }
        table.add(values[0], values[1]);
    }
    if (table.empty()) return std::unexpected(std::string("the metric component file is empty"));
    table.sort();
    return table;
}

}  // namespace netlab::eigrp
