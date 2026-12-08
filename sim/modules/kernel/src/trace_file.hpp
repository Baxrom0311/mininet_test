#pragma once
// Internal: append-only writer for the NLETRC event-trace file (format in trace.hpp).
#include <cstdint>
#include <cstdio>
#include <expected>
#include <filesystem>
#include <memory>
#include <span>

#include "netlab/kernel/trace.hpp"

namespace netlab::kernel {

std::uint32_t trace_crc32(const std::uint8_t* data, std::size_t n, std::uint32_t crc) noexcept;

class TraceFile {
public:
    TraceFile() = default;
    ~TraceFile();
    TraceFile(const TraceFile&) = delete;
    TraceFile& operator=(const TraceFile&) = delete;

    std::expected<void, Error> open(const std::filesystem::path& file);
    void write(std::span<const TraceRecord> recs);  // errors are sticky, reported by close()
    std::expected<void, Error> close();             // writes footer + count; idempotent
    bool is_open() const { return f_ != nullptr; }
    std::uint64_t count() const { return count_; }

private:
    struct Closer {
        void operator()(std::FILE* f) const noexcept {
            if (f) std::fclose(f);
        }
    };
    std::unique_ptr<std::FILE, Closer> f_;
    std::uint64_t count_ = 0;
    std::uint32_t crc_ = 0;
    bool failed_ = false;
};

}  // namespace netlab::kernel
