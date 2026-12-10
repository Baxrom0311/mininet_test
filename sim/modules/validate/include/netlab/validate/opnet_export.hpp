#pragma once
// Parsers for the text that the reference simulator's batch tools produce.
//
// The reference simulator writes its results into binary containers and ships converters that turn
// them into tab-separated text. We never read the binary containers (and never store them): the
// scripts under sim/tools/opnet/ run the converter inside the VM and write its *text* output into
// a staging file, prefixed with a provenance block of our own. That block records the exact
// converter invocation and - crucially - the column-format string the converter was told to use,
// so the parser never has to guess a column layout:
//
//   #!netlab-opnet-export 1
//   #@tool     op_cvov
//   #@mode     vector_header
//   #@format   HOSF#tT-vs
//   #@net_name <project>-<scenario>-DES-1
//   #@seed     128
//   #@date     2026-12-09T12:34:56Z
//   #@selection probe=C:\\...\\mm1.pb.m        (or: gstats)
//   #@window   200 2000
//   #@command  <the converter command line, verbatim>
//   <tab-separated rows exactly as the converter printed them>
//
// `#@selection` records how the run was told to record vectors at all (a probe file, or "record
// every global statistic"); `#@window` records the simulated interval the export was clipped to,
// in seconds, and is what lets a summary export stand for a measurement window.
//
// Column letters are the converter's own vocabulary (read off its built-in preference help on the
// real installation, see sim/docs/validation.md). The two format strings do *not* share a
// vocabulary, and the parser checks each against its own set:
//   * the data format accepts H hierarchical name, O object name, S statistic name, R report,
//     F file name, d date, h time of day, a annotation, # element count - one preamble line each;
//   * the header format accepts those plus the numeric columns t min time, T max time, m (also
//     printed as n) min value, M max value, [ first value, ] last value, e expected value,
//     - sample mean, v variance, s standard deviation, and a space meaning "one filler column".
//     The tool's help says F is required before any of the numeric columns is printed.
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/validate/error.hpp"
#include "netlab/validate/reduction.hpp"
#include "netlab/validate/reference.hpp"

namespace netlab::validate {

inline constexpr int kExportFormatVersion = 1;

enum class ExportMode : std::uint8_t {
    VectorHeader,  // one summary row per statistic (op_cvov -vector_header)
    VectorData,    // the sample series themselves (op_cvov -vector_data)
    ScalarText,    // the scalar container converted to text (op_cvos -to_text)
};

std::string_view to_string(ExportMode m);
Result<ExportMode> export_mode_from_string(std::string_view s);

struct ExportHeader {
    int version = kExportFormatVersion;
    std::string tool;
    ExportMode mode = ExportMode::VectorHeader;
    std::string format;  // column-format string the converter was given (VectorHeader only)
    std::string net_name;
    std::string command;
    std::string date;
    std::uint64_t seed = 0;
    bool has_seed = false;
    // How the run was told to record the statistics ("probe=<file>" or "gstats"): a batch run
    // records no vectors at all unless one of the two was asked for, so a staging file that does
    // not say which was used cannot be audited.
    std::string selection;
    // The simulated interval the export was clipped to, in seconds. A summary export (one row per
    // statistic) carries whole-*file* numbers, so it can only stand for a measurement window if
    // the export itself was clipped to that window; this is where that is recorded.
    double window_start = 0, window_end = 0;
    bool has_window = false;
    // The `-duration` the run that produced this export was given, in seconds. A run shorter than
    // the case's duration fills only part of the measurement window and nothing in the numbers
    // says so - the missing samples are simply absent - so this is the only place the shortfall
    // can be caught. Written by nl_stage_header; older staging files do not carry it.
    double duration = 0;
    bool has_duration = false;
    std::vector<std::pair<std::string, std::string>> extra;
};

// One summary row of a statistic.
struct VectorHeaderRow {
    std::string hierarchical, object, statistic, report, file, date, time_of_day, annotation;
    std::optional<double> count, t_min, t_max, v_min, v_max, first, last, expected, mean, variance, stddev;
};

// One sample series.
struct VectorSeries {
    std::string hierarchical, object, statistic;
    std::vector<Sample> samples;
    // A probe-collected (bucketed) vector is a grid of bucket times rather than a list of events.
    // MEASURED 2026-12-10: its last grid point carries the word `Vector end` instead of a value
    // (recorded here as the end of the series, never as a sample), and a bucket that received no
    // data carries `Undefined` (counted here, never reduced as a 0 - the converter's own summary
    // columns ignore those buckets too). The declared element count covers all three kinds of row.
    std::optional<SimTime> end_time;
    std::size_t undefined = 0;
};

struct ScalarRow {
    std::string name;
    double value = 0;
};

struct ExportDocument {
    ExportHeader header;
    std::vector<VectorHeaderRow> rows;     // VectorHeader
    std::vector<VectorSeries> series;      // VectorData
    std::vector<ScalarRow> scalars;        // ScalarText
};

// Parses the provenance block alone (used to validate a staging file before the heavy work).
Result<ExportHeader> parse_export_header(std::string_view text);

// Parses a complete staging file; the mode in the provenance block selects the body parser.
// Strict: a row whose column count differs from the declared format, a non-numeric value in a
// numeric column or a missing provenance field is Errc::Parse with the line number.
Result<ExportDocument> parse_export(std::string_view text);
Result<ExportDocument> load_export(const std::filesystem::path& file);

// Maps a statistic of the reference simulator onto one of our numbers.
struct StatMapping {
    std::string opnet_pattern;  // hierarchical pattern: '*' = any one item, '...' = any prefix/suffix
    StatKey key;
};

// True when `pattern` matches the dot-separated hierarchical `name`. '*' matches exactly one
// item, a leading or trailing '...' matches any number of items (this is the pattern language of
// the converter's own statistic filter, so a case can hand the same pattern to both sides).
bool hierarchical_match(std::string_view pattern, std::string_view name);

// True when `pattern` matches every statistic: after the optional leading and trailing '...',
// nothing but '*' items is left. `op_cvov -vector_data` was measured to abort ("Invalid Memory
// Access") when it is asked for every vector, so such a pattern may not reach it - a case
// declaring one is refused by ValidationCase::validate() and by the capture script.
bool pattern_selects_everything(std::string_view pattern);

// How far from a window edge a REFERENCE sample instant may be printed and still be reduced as if
// it sat exactly on that edge. The reference's sample times reach us as decimal renderings of its
// own double-precision clock: measured over a 100 s run, the printed instants of a periodic 10 ms
// source run from 4.2 ps early to 14.2 ps late, and 25.6 % of them are more than half a
// picosecond early - so rounding to our picosecond grid does NOT put them back, and a window edge
// placed on a write instant would keep or drop a whole sample on the sign of that drift. 1 ns is
// 70x that measured envelope and seven orders of magnitude below any sample spacing a case uses.
// Applied to reference series only; our own sample instants are exact and are taken literally.
// See sim/docs/validation.md section 6, "The window edge".
inline constexpr SimTime kReferenceEdgeTolerance = SimTime::from_ns(1);

// Whether a sequence of per-seed numbers, taken IN SEED-LIST ORDER, looks like a sweep rather
// than a sample. See the definition in opnet_export.cpp for the measurement that motivates it:
// the reference simulator's first random draw of a run is affine in the seed, so a seed list in
// arithmetic progression walks that draw on a lattice and the per-seed numbers are not
// independent replications - which makes every t-test and TOST over them nominal only.
// `build_reference` applies it to the first sample instant of each statistic's series and records
// the result in the reference file's provenance as `seed-order-warning`; it is never an error.
struct SeedOrderCheck {
    bool informative = false;     // false when the numbers cannot answer the question at all
    double spearman = 0;          // rank correlation with the position in the seed list
    std::size_t longest_run = 0;  // longest strictly monotone run, either direction
    // The probability that an independent sample of this size contains a monotone run that long,
    // (n - L + 1) / L! - an upper bound on the exact value, which is enough to flag with.
    double run_probability = 1.0;
    bool suspect = false;  // |spearman| >= kSeedOrderRho, or run_probability <= kSeedOrderRunP
};

// `in_seed_order` must be in the order the case lists its seeds. Not informative for fewer than
// four seeds, or when fewer than half the values are distinct (a source that starts at t = 0 in
// every run, for instance).
//
// Both criteria are needed, and the ospf-convergence capture is why: there ONE seed of ten sits
// off the affine line, which drags Spearman down to +0.455 while leaving a monotone run of 9
// (probability 5.5e-6). A single criterion would have missed it.
SeedOrderCheck seed_order_check(std::span<const double> in_seed_order);

// |spearman| at or above this is reported. For ten independent replications the two-sided
// probability of reaching it is about 5e-4; a lattice sweep reaches 1.0.
inline constexpr double kSeedOrderRho = 0.9;
// ... and so is a monotone run this improbable under independence.
inline constexpr double kSeedOrderRunP = 1e-3;

// Checks a staging file's declared run length against the case's own `duration_s`.
//
// This is the one audit the numbers themselves cannot carry. A reference run given a shorter
// `-duration` than the case's produces a staging file that parses, reduces and compares exactly
// like a good one: the samples past the run's end are missing, not marked, so every reduction and
// every statistical test is computed over a window that was only partly filled. A longer run is
// equally wrong for a case whose window closes at the run's end, because the extra samples are
// then inside the window. `has_duration` is false for staging files written before
// `nl_stage_header` recorded the duration; those are accepted and the caller says so, because the
// alternative is to refuse a capture that is already in use.
Result<void> check_export_run_duration(const ExportHeader& h, double case_duration_s);

// Folds a set of staging documents (one per seed) into a reference set.
//
// VectorData documents are reduced with our own reduce() over `w` (plus kReferenceEdgeTolerance),
// so the reference number and our number are produced by identical arithmetic. VectorHeader documents can only serve the
// reductions that the converter's summary columns express directly (Mean, Count, Min, Max, Last
// and Sum = mean * count); anything else is refused with a message naming the statistic, because
// the summary columns cover the whole file and not the measurement window.
Result<ReferenceSet> build_reference(const std::string& case_id, const std::vector<ExportDocument>& docs,
                                     const std::vector<StatMapping>& mappings, const Window& w);

}  // namespace netlab::validate
