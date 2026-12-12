#pragma once
// Readers for the run-directory format (see sim/docs/results.md).
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "netlab/results/common.hpp"
#include "netlab/results/format.hpp"
#include "netlab/results/mapped_file.hpp"
#include "netlab/results/stats.hpp"
#include "netlab/results/writer.hpp"

namespace netlab::results {

Result<RunMeta> read_meta(const std::filesystem::path& meta_file);

struct ScalarRecord {
    fmt::ScalarKind kind = fmt::ScalarKind::f64;
    std::string owner, name;
    double value = 0;            // f64 value; i64 converted; summary -> mean; histogram -> mean of nothing (NaN)
    std::int64_t int_value = 0;  // i64 only
    std::optional<SampleStat> stat;
    std::optional<Histogram> histogram;
};

// Scalars are parsed eagerly (they are small). A damaged or truncated tail does not fail the open:
// all records before it are returned and complete() is false.
class ScalarReader {
public:
    static Result<ScalarReader> open(const std::filesystem::path& file);

    const std::vector<ScalarRecord>& records() const noexcept { return records_; }
    // Last record written for (owner, name), or nullptr. O(log n).
    const ScalarRecord* find(const std::string& owner, const std::string& name) const;
    bool complete() const noexcept { return complete_; }
    const std::string& problem() const noexcept { return problem_; }

private:
    std::vector<ScalarRecord> records_;
    std::vector<std::size_t> index_;  // sorted by (owner, name, file order)
    bool complete_ = true;
    std::string problem_;
};

struct VectorSummary {
    std::uint64_t count = 0;  // ROWS in the file, `no_value` ones included
    // Rows that carry no value (`results::is_no_value`, a quiet NaN): the opening row of an
    // object-attached statistic that has none at the run's start, which is not a sample. The four
    // value fields below are over the `count - no_value` rows that do carry one, so a statistic
    // that was registered and never written reports count=1, no_value=1 and zeros rather than a
    // row of NaNs. See netlab/results/series_bounds.hpp.
    std::uint64_t no_value = 0;
    std::int64_t t_min_ps = 0, t_max_ps = 0;
    double v_min = 0, v_max = 0, mean = 0, stddev = 0;
};

struct OpenOptions {
    bool verify_crc = false;  // check chunk CRCs while indexing (reads all data once)
};

// Zero-copy reader: columns are spans straight into the mapping. Valid while the reader lives.
class VectorReader {
public:
    static Result<VectorReader> open(const std::filesystem::path& file, OpenOptions opt = {});

    const std::string& owner() const noexcept { return owner_; }
    const std::string& name() const noexcept { return name_; }
    std::uint64_t size() const noexcept { return total_; }
    std::size_t chunk_count() const noexcept { return chunks_.size(); }
    std::span<const std::int64_t> chunk_times_ps(std::size_t chunk) const;
    std::span<const double> chunk_values(std::size_t chunk) const;
    // Sample i (0 <= i < size()): O(log chunks).
    std::pair<std::int64_t, double> at(std::uint64_t i) const;
    void for_each(const std::function<void(std::int64_t, double)>& fn) const;
    VectorSummary summary() const;
    // Recompute and check every chunk CRC.
    Result<void> verify() const;

    // False if a torn/corrupt/truncated tail was dropped while indexing.
    bool complete() const noexcept { return complete_; }
    const std::string& problem() const noexcept { return problem_; }

private:
    struct Chunk {
        std::size_t offset;  // of chunk header
        std::uint32_t count;
        std::uint64_t first;
    };
    MappedFile map_;
    std::string owner_, name_, problem_;
    std::vector<Chunk> chunks_;
    std::uint64_t total_ = 0;
    bool complete_ = true;
};

struct VectorInfo {
    std::string owner, name;
    std::filesystem::path path;
    std::uint64_t count = 0;
    bool complete = true;
};

class RunReader {
public:
    static Result<RunReader> open(const std::filesystem::path& dir);

    const RunMeta& meta() const noexcept { return meta_; }
    const ScalarReader& scalars() const noexcept { return scalars_; }
    // Sorted by (owner, name).
    const std::vector<VectorInfo>& vectors() const noexcept { return vectors_; }
    Result<VectorReader> open_vector(const std::string& owner, const std::string& name,
                                     OpenOptions opt = {}) const;
    const std::filesystem::path& dir() const noexcept { return dir_; }

private:
    std::filesystem::path dir_;
    RunMeta meta_;
    ScalarReader scalars_;
    std::vector<VectorInfo> vectors_;
};

}  // namespace netlab::results
