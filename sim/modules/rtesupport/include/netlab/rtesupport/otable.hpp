#pragma once
// Forwarding-table export and import (spec section 16): the nine-column output table, its three
// name forms, and the row/column parser that reads one back in.
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/ip/iface.hpp"
#include "netlab/rtesupport/table.hpp"

namespace netlab::rtesupport {

// 16.1: the two simulation attributes.
enum class ExportImportMode : std::int32_t { NotUsed = 0, Export = 1, Import = 2 };
enum class RoutingTableSource : std::int32_t { Des = 1, FlowAnalysis = 2 };

inline constexpr std::size_t kOtColumns = 9;
// 16.3: the column tags and titles, in this order.
const std::array<std::string_view, kOtColumns>& ot_column_tags();
const std::array<std::string_view, kOtColumns>& ot_column_titles();
// 16.4: the file the import looks for among the scenario's out-tables.
inline constexpr std::string_view kImportFileName = "ot_import_bk";
// 16.3: the exact cell texts the writer produces besides the data itself.
// A further next hop of the same prefix carries a single SPACE in the destination cell, which is
// what makes the import side's "does the cell contain a slash" test fail for it.
inline constexpr std::string_view kOtRepeatDest = " ";
// The legend row that follows the gateway row when a gateway of last resort is set.
inline constexpr std::string_view kOtCandidateDefaultLegend = "* - candidate default";
// The metric cell reads `Infinite` for this value. The real writer compares the metric against
// `(int) 0xFFFFFFFFU`, which is -1, and then against -1 again, so -1 is the only sentinel.
inline constexpr std::int64_t kOtInfiniteMetric = -1;

struct OtRow {
    std::array<std::string, kOtColumns> cells{};
};

struct OtTable {
    std::string name;
    std::vector<OtRow> rows;
};

// 16.3: `at_seconds` nullopt produces the "at End of Simulation" name (IPv4 only); otherwise the
// simulation time truncated to a whole second.
std::string ot_table_name(Family f, std::optional<double> at_seconds);
std::string ot_flow_analysis_table_name();  // the Flow Analysis producer's name, with no suffix

// Entries carrying the "don't display" flag (the `Local` /32 routes on a non-Juniper node) are
// left out; one row per next hop, the extra hops carrying `kOtRepeatDest` in the destination
// cell, and a candidate-default route's destination cell marked with a trailing `*`. The gateway
// of last resort adds a blank separator row, the gateway row itself (named or "not set"), and --
// only when a gateway is set -- the `kOtCandidateDefaultLegend` row: three rows with a gateway,
// two without (spec 16.3).
OtTable export_forwarding_table(const CommonRouteTable& table, Family f, std::optional<double> at_seconds,
                                const ip::IfaceTable* ifaces);
std::string to_text(const OtTable& t);
std::optional<OtTable> parse_text(std::string_view text);

struct ImportResult {
    bool ok = false;
    std::size_t rows_added = 0;
    std::size_t rows_skipped = 0;
    std::string warning;
};

// 16.5: parse one exported table back into `table`. A row with no "/" in the destination cell
// becomes a further next hop of the previous prefix.
ImportResult import_forwarding_table(CommonRouteTable& table, const OtTable& t, const ip::IfaceTable* ifaces);

// 16.6: the protocol column holds the protocol's printed name; on import the text is matched
// against the name array, `EBGP` maps to BGP (the Flow Analysis engine writes EBGP where DES
// writes BGP), and anything else is parsed as "<protocol> <process number>".
std::optional<RouteProcId> routeproc_from_name(std::string_view text);

}  // namespace netlab::rtesupport
