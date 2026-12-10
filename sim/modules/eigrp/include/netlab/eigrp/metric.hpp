#pragma once
// The composite metric of sim/docs/spec-eigrp.md section 7: K1..K5, the inverse-bandwidth
// normalisation, the accumulation rules along a path, the data-rate -> delay table read from the
// GDF file, and the metric offset lists.
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/eigrp/constants.hpp"
#include "netlab/eigrp/deviations.hpp"

namespace netlab::eigrp {

// `K1`..`K5` of `Metric Parameters`. Cisco accepts 0..65535 and stores the values modulo 256,
// which the reference reproduces with K = K - 256*floor(K/256) (spec 3.2 step 6).
struct KValues {
    double k1 = 1;
    double k2 = 0;
    double k3 = 1;
    double k4 = 0;
    double k5 = 0;
    bool operator==(const KValues&) const = default;
};
KValues reduce_mod_256(KValues k);

// The five metric components. `bandwidth` is the INVERSE, normalised bandwidth
// (1e7 / kbit_per_s), so the minimum bandwidth of a path is the maximum of this; `delay` is in
// units of 10 us; `reliability` and `load` are 0..255 and a `load` of 256 means infinity.
struct MetricComponents {
    double delay = 0;
    double bandwidth = 0;
    double reliability = 0;
    double load = 0;
    double mtu = 0;
    bool operator==(const MetricComponents&) const = default;
};

// spec 7.1. Returns `kInvalidMetric` when delay, bandwidth, reliability and load are all
// `kInvalidMetric`, `kInfiniteMetric` for an infinite load or (with K5 != 0) zero reliability,
// and otherwise floor(metric * 256) clamped to `kInfiniteMetric`.
double metric_compute(const MetricComponents& c, const KValues& k, const Deviations& dev = {});

// spec 7.7: the IGRP metric. IGRP and EIGRP share the five components and the accumulation rules
// but NOT the expression: IGRP's infinity is `kIgrpInfiniteMetric` (0x7FFFFFFF), it also answers
// infinity for an inverse bandwidth at or above that, it has no "all Ks are zero => 1" case, its
// K5 != 0 branch keeps `K3*delay` out of the K2 denominator, and it neither scales by 256 nor
// clamps. `dev` is accepted for signature stability and ignored: none of EIGRP's deviation
// switches describes a defect IGRP's own function has.
double igrp_metric_compute(const MetricComponents& c, const KValues& k, const Deviations& dev = {});

// spec 7.2: how a received TLV's components combine with the receiving interface's.
MetricComponents route_fields_fill(const MetricComponents& tlv, const MetricComponents& iface);

// Inverse, normalised bandwidth from a bandwidth in kbit/s (spec 7.2). A non-positive bandwidth
// has no inverse; the reference would divide by zero, so we answer the infinity marker instead.
double inverse_bandwidth_from_kbps(double kbps);
// The same from a data rate in bit/s, which is what an interface record carries.
double inverse_bandwidth_from_bps(double bps);

// ---- the data-rate -> delay table of spec 7.5 ------------------------------------------------
struct MetricComponentRow {
    double media_speed = 0;  // bit/s
    double delay = 0;        // units of 10 us
    // The reference precomputes this and never reads it; it is kept so that a test can assert
    // the value and that nothing consumes it.
    double bandwidth = 0;
    bool operator==(const MetricComponentRow&) const = default;
};

class MetricComponentTable {
public:
    // The table the shipped `eigrp_metric_compute_support.gdf` contains (spec 7.5), already
    // sorted by descending data rate.
    static const MetricComponentTable& shipped();
    // Parses a GDF body: one row per non-empty, non-comment line, two numeric columns
    // (data rate in bit/s, delay in units of 10 us). `#` starts a comment.
    static std::expected<MetricComponentTable, std::string> parse(std::string_view text);

    void add(double media_speed, double delay);
    // Sorts by descending media speed, as `eigrp_metric_component_compare_proc` does.
    void sort();
    bool empty() const { return rows_.empty(); }
    std::size_t size() const { return rows_.size(); }
    const std::vector<MetricComponentRow>& rows() const { return rows_; }

    // spec 7.5: the lookup `eigrp_metric_delay_bw_from_iface_speed_compute` performs. Returns
    // -1 for an empty table, which is the reference's unreachable fall-through value.
    double delay_from_iface_speed(double iface_speed) const;

private:
    std::vector<MetricComponentRow> rows_;
};

// ---- metric offset lists (spec 7.6) ----------------------------------------------------------
// One row of `Offset Lists`. `access_list` is the name of the prefix filter the row matches on;
// an empty name matches every prefix, which is how a row with no access list behaves.
struct MetricOffset {
    std::string access_list;
    MetricOffsetDir direction = MetricOffsetDir::In;
    double offset = 0;
};

struct OffsetTable {
    std::vector<MetricOffset> offsets;  // configured row order
    bool empty() const { return offsets.empty(); }
};

}  // namespace netlab::eigrp
