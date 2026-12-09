#pragma once
// Checked-in reference numbers.
//
// Clean-room rule: the repository must never contain a file of the reference simulator - no model,
// no project, no binary result container. What it does contain is *numbers we measured*, in our own
// line-oriented text format, each file carrying a provenance header that says where its numbers
// come from and how to reproduce them. The format is line-oriented on purpose: it diffs cleanly,
// it needs no third-party parser and a human can audit a reference update in a code review.
//
//   # anything after a '#' that starts a line is a comment
//   version 1
//   case     <case id>
//   source   analytic | opnet
//   meta     <key> <free text to end of line>
//   value    "<owner>|<name>|<reduction>" <number>
//   sample   "<owner>|<name>|<reduction>" <seed> <number>
//
// `value` carries a single reference number (a closed-form result, or an aggregate when per-seed
// numbers are not available). `sample` carries one number per seed, which is what allows the
// two-sample test; a file may hold both for the same statistic, in which case `value` is only
// used for reporting and the samples drive the test.
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "netlab/validate/error.hpp"
#include "netlab/validate/stats.hpp"

namespace netlab::validate {

inline constexpr int kReferenceFormatVersion = 1;

struct ReferenceEntry {
    std::optional<double> value;
    std::vector<std::pair<std::uint64_t, double>> samples;  // (seed, number), in file order
};

struct ReferenceSet {
    int version = kReferenceFormatVersion;
    std::string case_id;
    ReferenceKind kind = ReferenceKind::None;
    std::vector<std::pair<std::string, std::string>> meta;  // provenance, in file order
    std::map<std::string, ReferenceEntry> entries;          // keyed by StatKey::to_string()

    const ReferenceEntry* find(const std::string& stat) const;
    void set_value(const std::string& stat, double v);
    void add_sample(const std::string& stat, std::uint64_t seed, double v);
    std::string meta_value(std::string_view key) const;
};

// Parsing never throws and never half-succeeds: on the first malformed line it reports
// Errc::Parse with the line number and what was expected.
Result<ReferenceSet> parse_reference(std::string_view text);
Result<ReferenceSet> load_reference(const std::filesystem::path& file);

// Writes the canonical form: header comment, version/case/source, meta in order, then the
// statistics sorted by key, `value` before `sample`, samples in seed order. Byte-stable, so a
// regenerated file diffs to nothing when the numbers have not changed.
std::string write_reference(const ReferenceSet& r);
Result<void> save_reference(const ReferenceSet& r, const std::filesystem::path& file);

// Turns the per-seed samples of one entry into a comparable sample. Errc::NotFound when the entry
// has no samples.
Result<SeriesSummary> reference_summary(const ReferenceEntry& e, double level = 0.95);

// Layout of the checked-in reference tree: <root>/<case id>/{analytic,opnet}.ref
std::filesystem::path reference_file(const std::filesystem::path& root, const std::string& case_id, ReferenceKind kind);

// Loads the reference sets available for a case. Missing files are not an error (a case may have
// only an analytic reference, or none at all yet); an unreadable or malformed file is.
struct ReferenceBundle {
    std::optional<ReferenceSet> opnet;
    std::optional<ReferenceSet> analytic;
    // opnet wins when it has an entry for `stat`, else analytic; nullptr when neither has one.
    const ReferenceSet* best_for(const std::string& stat) const;
};
Result<ReferenceBundle> load_reference_bundle(const std::filesystem::path& root, const std::string& case_id);

}  // namespace netlab::validate
