#pragma once
// Run-directory writer: meta.bin, scalars.bin, vectors/<owner>@<name>.bin
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/results/common.hpp"
#include "netlab/results/format.hpp"
#include "netlab/results/stats.hpp"

namespace netlab::results {

struct RunMeta {
    std::uint64_t run_id = 0;
    std::uint64_t seed = 0;
    std::uint64_t config_hash = 0;
    std::uint32_t schema_version = kSchemaVersion;
};

struct FileCloser {
    void operator()(std::FILE* f) const noexcept {
        if (f) std::fclose(f);
    }
};
using FilePtr = std::unique_ptr<std::FILE, FileCloser>;

// Append-only chunked columnar (time[int64 ps], value[float64]) series.
// record() is the hot path: it only appends to in-memory columns and writes one chunk per
// `chunk_capacity` samples. I/O errors are sticky and reported by flush()/close().
class VectorWriter {
public:
    static Result<std::unique_ptr<VectorWriter>> create(const std::filesystem::path& file, const std::string& owner,
                                                        const std::string& name,
                                                        std::uint32_t chunk_capacity = fmt::kDefaultChunkCapacity);
    ~VectorWriter();
    VectorWriter(const VectorWriter&) = delete;
    VectorWriter& operator=(const VectorWriter&) = delete;

    void record(SimTime t, double value) {
        times_[fill_] = t.ps();
        values_[fill_] = value;
        ++count_;
        if (++fill_ == capacity_) write_chunk();
    }
    std::uint64_t count() const noexcept { return count_; }
    // Writes any buffered samples as a (possibly short) chunk and flushes the stream.
    Result<void> flush();
    Result<void> close();

private:
    VectorWriter() = default;
    void write_chunk();
    FilePtr file_;
    std::uint32_t capacity_ = 0;
    std::uint64_t count_ = 0;
    std::uint32_t fill_ = 0;  // samples buffered in the current chunk
    std::vector<std::int64_t> times_;
    std::vector<double> values_;
    bool failed_ = false;
};

class RunWriter {
public:
    // Creates <dir>/{meta.bin,scalars.bin,vectors/}. meta.bin is written immediately.
    static Result<RunWriter> create(const std::filesystem::path& dir, const RunMeta& meta);

    RunWriter(RunWriter&&) noexcept = default;
    RunWriter& operator=(RunWriter&&) noexcept = default;
    ~RunWriter();

    Result<void> write_scalar(const std::string& owner, const std::string& name, double v);
    Result<void> write_int(const std::string& owner, const std::string& name, std::int64_t v);
    Result<void> write_stat(const std::string& owner, const std::string& name, const SampleStat& s);
    Result<void> write_histogram(const std::string& owner, const std::string& name, const Histogram& h);

    // Opens (or returns the already open) vector; the pointer stays valid until close().
    Result<VectorWriter*> open_vector(const std::string& owner, const std::string& name,
                                      std::uint32_t chunk_capacity = fmt::kDefaultChunkCapacity);

    Result<void> flush();
    Result<void> close();  // idempotent
    const std::filesystem::path& dir() const noexcept { return dir_; }

private:
    RunWriter() = default;
    Result<void> append_record(fmt::ScalarKind kind, const std::string& owner, const std::string& name,
                               const std::vector<std::byte>& blob);
    std::filesystem::path dir_;
    FilePtr scalars_;
    std::map<std::string, std::unique_ptr<VectorWriter>> vectors_;  // ordered: deterministic
    bool closed_ = false;
};

}  // namespace netlab::results
