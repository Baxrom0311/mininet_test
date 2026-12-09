#pragma once
// Route redistribution: the matrix, the four redistribution types, the metric sentinels and the
// per-target-protocol translation switch (spec sections 13.1, 13.2, 14.3-14.5).
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

#include "netlab/rtesupport/ids.hpp"
#include "netlab/rtesupport/prefix.hpp"

namespace netlab::rtesupport {

// Spec 13.2. Note the value gap: 3 is unused.
enum class RedistType : std::uint8_t { Add = 0, Withdraw = 1, Update = 2, UpdateDirect = 4 };
std::string_view to_string(RedistType t);

// Spec 13.2: the BGP sub-selector of a matrix entry.
inline constexpr std::int8_t kBgpEbgpOnly = 0;
inline constexpr std::int8_t kBgpIbgpAndEbgp = 1;
inline constexpr std::int8_t kBgpNotBgp = -1;

// Spec 13.1: one target of one source routing process.
struct RedistInfoEntry {
    RouteProcId routeproc_id = kRouteProcInvalid;  // the TARGET process
    double redist_metric = 0;                      // the metric to stamp, or a sentinel (14.4)
    std::int8_t bgp_redist_type = kBgpNotBgp;
    std::uint8_t flags = 0;        // bit 0 = IPv4 requested, bit 1 = IPv6 requested
    const void* rte_map_entry = nullptr;  // the route map that filters this pair, or nil
};

constexpr std::uint8_t family_flag(Family f) { return static_cast<std::uint8_t>(1u << static_cast<unsigned>(f)); }
constexpr bool family_is_set(const RedistInfoEntry& e, Family f) { return (e.flags & family_flag(f)) != 0; }

// One row of the matrix: every target of one source routing process.
struct RedistMatrixRow {
    RouteProcId routeproc_id = kRouteProcInvalid;  // the SOURCE process
    std::vector<RedistInfoEntry> targets;          // insertion order, as the real list is
};

// The matrix: one row per routing process, kept in ascending source-id order so that the
// engine's walk is deterministic (spec 13.1, 3.4).
class RedistMatrix {
public:
    // Installs/updates the (target, source, family) cell. Returns false when the pair would be a
    // process redistributing into itself, which the configuration side never installs (14.2).
    bool install(RouteProcId target, RouteProcId source, double metric, std::int8_t bgp_redist_type, Family family,
                 const void* route_map);
    const RedistMatrixRow* row(RouteProcId source) const;
    std::optional<double> metric(RouteProcId target, RouteProcId source, Family family) const;
    const void* route_map(RouteProcId target, RouteProcId source, Family family) const;
    // "Does this process redistribute directly connected routes" (spec 13.1).
    bool redistributes_direct(RouteProcId target, Family family) const;
    const std::vector<RedistMatrixRow>& rows() const { return rows_; }
    std::size_t size() const { return rows_.size(); }
    void clear() { rows_.clear(); }

private:
    RedistMatrixRow& row_for(RouteProcId source);
    std::vector<RedistMatrixRow> rows_;  // sorted ascending by routeproc_id
};

// ---- metric sentinels ------------------------------------------------------------------------
// Spec 14.3/14.4: the configuration-side codes the vendor/OS matrix may return...
enum class DciMetricCode : std::int32_t {
    NoRedistribution = -1,
    UseIgpMetric = -2,
    NativeMetric = -3,
    UseRedistProtoMetric = -4,
    UseInterfaceInfo = -5,
    UseRouteMap = -6,
    Error = -7,
};
// ...and the route-table-side codes the protocols store, a different set with overlapping values.
enum class RteMetricCode : std::int32_t {
    Invalid = -7,
    NoDefaultMetric = -6,
    UseInterfaceInfo = -5,
    NativeMetric = -4,
    UseRedistProtoMetric = -3,
    UseIgpMetric = -2,
};
// Spec 14.3: the redistribution "infinity".
inline constexpr double kRedistInfinity = 1.0e20;

// Spec 14.4: translate a configuration-side code for one target protocol. `enabled` comes back
// false for "do not redistribute". Directly Connected and Static pass the code through.
struct MetricInterpretation {
    bool enabled = true;
    double metric = 0;  // a number, or an RteMetricCode value
};
MetricInterpretation interpret_metric(RouteProto target, DciMetricCode code);
// The same translation over the RAW cell value. A cell in [-7, -1] is one of the codes above; any
// other value is an ordinary metric and comes back enabled, unchanged -- which is the whole point
// of the matrix, and the arm the real switches reach through their `default: break` (spec 14.4).
MetricInterpretation interpret_metric_cell(RouteProto target, double cell);

// Spec 14.5: the five legacy per-protocol external-route metrics. They are declared in the real
// header and read by nothing, so they must not be implemented as live behaviour; they are here
// so a test can assert that no code path uses them.
namespace legacy_external_metric {
inline constexpr double rip = 0;
inline constexpr double igrp = 1'000'000'000.0;
inline constexpr double eigrp = 1'000'000'000.0;
inline constexpr double bgp = 0;
inline constexpr double ospf = 100;
}  // namespace legacy_external_metric

// Spec 14.5: OSPF external metric types.
inline constexpr std::int32_t kOspfExtMetricTypeUnused = -1;
inline constexpr std::int32_t kOspfExtMetricType1 = 1;
inline constexpr std::int32_t kOspfExtMetricType2 = 2;
inline constexpr std::int32_t kOspfExtMetricTypeDefault = kOspfExtMetricType2;

// Spec 14.3: the vendor/OS default-metric matrix. Its dimensions, its protocol enumeration and
// its sentinels are known; every actual cell lives in a data file that is not part of the
// studied library (26.1), so the table is empty until a caller loads one and the lookup then
// answers "no redistribution". A loaded cell is either one of the sentinels of [-7, -1] or a
// plain metric to redistribute with.
enum class DciProtocol : std::uint8_t { Bgp = 0, Eigrp = 1, Igrp = 2, Isis = 3, Ospf = 4, Rip = 5, Connected = 6, Static = 7 };
inline constexpr std::size_t kDciSourceProtocols = 8;
inline constexpr std::size_t kDciTargetProtocols = 6;
std::optional<DciProtocol> dci_protocol_of(RouteProto p);

class VendorMetricTable {
public:
    struct Range {
        std::string_view vendor;
        double min_os_version = 0;
        double max_os_version = 0;
        std::vector<double> cells;  // kDciSourceProtocols * kDciTargetProtocols, row-major
    };
    // Unknown vendors are treated as Cisco (spec 14.3).
    static constexpr std::string_view kDefaultVendor = "cisco";
    void add(Range r) { ranges_.push_back(std::move(r)); }
    // The cell as one of the sentinel codes: `NoRedistribution` when no data file has been loaded
    // for that vendor, and `Error` for a cell that is not a sentinel at all. A caller that wants
    // positive cells to mean "redistribute with this metric" must use `lookup` (or
    // `interpret_metric_cell`) instead; `configure_redistribution` does.
    DciMetricCode lookup_code(RouteProto source, RouteProto target, std::string_view vendor, double os_version) const;
    std::optional<double> lookup(RouteProto source, RouteProto target, std::string_view vendor,
                                 double os_version) const;
    bool empty() const { return ranges_.empty(); }

private:
    std::vector<Range> ranges_;
};

}  // namespace netlab::rtesupport
