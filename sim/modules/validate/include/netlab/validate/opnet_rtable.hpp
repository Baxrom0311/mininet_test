#pragma once
// A second capture channel for the reference simulator: its OBJECT TABLE (OT) report.
//
// Why there has to be one. The comparison harness is built on *vector* statistics - a series of
// (time, value) samples that a probe collects and `op_cvov` converts to text. A routing table is
// not a statistic: nothing about it is a series, and no probe can collect it. The reference
// simulator publishes it somewhere else entirely - every `ip` module writes its forwarding table
// into the run's OT report file when the simulation attribute `IP Routing Table Export/Import` is
// 1, and the installation ships `op_res_to_xml`, which converts that file to XML. MEASURED
// 2026-12-10: the rows carry `DestAddr`, `RouteMetric`, `NextHopAddr`, `NextHopNode`,
// `OutgoingIfc`, `SrcProto`, `AdminDist` and `InsertTime`, which is the whole of what a routing
// protocol's correctness is about, including WHEN each route was installed.
//
// So `rip-convergence` compares the final routing tables by turning that XML into ordinary
// reference samples. The staging convention is the one `opnet_export.hpp` already uses - the
// converter's own output behind a provenance block of ours - and parsing is a separate offline
// step, so a parser fix can be re-applied to an old capture without touching the VM:
//
//   #!netlab-opnet-rtable 1
//   #@tool      op_res_to_xml
//   #@case      rip-convergence
//   #@snapshot  pre-break
//   #@net_name  NLRIP5
//   #@seed      1001
//   #@duration  50
//   #@date      2026-12-10T05:12:00Z
//   #@command   <the converter command line, verbatim>
//   <the XML exactly as op_res_to_xml printed it>
//
// `#@snapshot` is the case's own tag for *which* table this is (this case captures two: the one
// the routers had converged to before the link broke, and the one at the end of the run). It has
// to be in the file, because the two look identical otherwise and reducing the wrong one would be
// a silent mis-comparison rather than an error.
//
// Clean-room rule, as everywhere: the staging files live outside this repository. What comes in is
// the numbers they yield, with this provenance in the reference file's `meta` lines.
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "netlab/validate/case.hpp"
#include "netlab/validate/error.hpp"
#include "netlab/validate/reference.hpp"

namespace netlab::validate {

inline constexpr int kRtableFormatVersion = 1;

struct RtableHeader {
    int version = kRtableFormatVersion;
    std::string tool;
    std::string case_id;
    std::string snapshot;  // which table of the case this file holds
    std::string net_name;
    std::string command;
    std::string date;
    std::uint64_t seed = 0;
    bool has_seed = false;
    double duration = 0;  // the run length this table was taken at the end of, in seconds
    bool has_duration = false;
    std::vector<std::pair<std::string, std::string>> extra;
};

// One row of one table: the named cells, in the order the converter printed them.
struct RtableRow {
    std::vector<std::pair<std::string, std::string>> cells;
    const std::string* cell(std::string_view key) const;
};

// One table of one object. `node` is the converter's own object path with the subnet hierarchy in
// it, dot separated (e.g. "top.net.r0"); `category` and `name` are the table's own two levels
// ("Performance" and, say, "IP Forwarding Table at End of Simulation").
struct RtableTable {
    std::string node, category, name;
    std::vector<RtableRow> rows;
    // True when `node` is `name` itself or ends with "." + name, which is how a case names a node
    // without having to know the subnet it was put in.
    bool is_node(std::string_view short_name) const;
};

struct RtableReport {
    RtableHeader header;
    std::vector<RtableTable> tables;
    // The single table of node `short_name` whose name contains `name_part`. Errc::NotFound when
    // there is none and Errc::InvalidArgument when there is more than one, because a table chosen
    // by luck out of two is exactly the silent mis-comparison this module must not make.
    Result<const RtableTable*> table_of(std::string_view short_name, std::string_view name_part) const;
};

// Parses a staging file: the provenance block, then the XML. Never throws and never
// half-succeeds; on the first malformed line or tag it reports Errc::Parse with the line number.
Result<RtableReport> parse_rtable_export(std::string_view text);
Result<RtableReport> load_rtable_export(const std::filesystem::path& file);

// How a case's derived routing-table statistics map onto the rows of a table.
struct RtableMapping {
    // The statistic owner of node `r0` is "r0" + owner_suffix.
    std::string owner_suffix = ".ip";
    // A statistic this mapping understands is named "<name_prefix><prefix> (<snapshot>)".
    std::string name_prefix = "Harness.FIB metric ";
    // Which table of the object to read, by substring of its name.
    std::string table_name_part = "IP Forwarding Table";
    // The two columns the mapping needs.
    std::string prefix_column = "DestAddr";
    std::string metric_column = "RouteMetric";
    // What a prefix with no row in the table becomes.
    double absent = -1.0;
};

// Adds one sample per matching derived statistic of `c` to `out`, for the seed and the snapshot
// the report's header declares. Returns how many samples were added.
//
// What it refuses rather than guesses:
//  * a report whose `#@case` is not `c.id`, or that carries no seed or no snapshot tag;
//  * a statistic whose node has no table in the report (the capture missed a router);
//  * a row whose metric column is absent or is not a number;
//  * a snapshot tag no statistic of the case mentions - that is a staging file captured for a
//    case or a tag that no longer exists, and silently adding nothing would look like success.
Result<std::size_t> add_rtable_samples(const ValidationCase& c, const RtableReport& r,
                                       const RtableMapping& m, ReferenceSet& out);

}  // namespace netlab::validate
