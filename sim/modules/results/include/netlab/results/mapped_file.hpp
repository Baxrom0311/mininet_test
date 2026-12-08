#pragma once
// Read-only memory-mapped file. The POSIX implementation lives in src/mapped_file_posix.cpp;
// a Windows implementation (CreateFileMapping) can be added behind the same interface.
#include <cstddef>
#include <filesystem>
#include <memory>
#include <span>

#include "netlab/results/common.hpp"

namespace netlab::results {

class MappedFile {
public:
    static Result<MappedFile> open(const std::filesystem::path& path);

    MappedFile() noexcept;
    MappedFile(MappedFile&&) noexcept;
    MappedFile& operator=(MappedFile&&) noexcept;
    ~MappedFile();

    std::span<const std::byte> bytes() const noexcept { return {data_, size_}; }
    std::size_t size() const noexcept { return size_; }

private:
    const std::byte* data_ = nullptr;
    std::size_t size_ = 0;
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace netlab::results
