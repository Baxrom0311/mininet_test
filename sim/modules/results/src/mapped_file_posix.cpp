#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

#include "netlab/results/mapped_file.hpp"

namespace netlab::results {

struct MappedFile::Impl {
    void* addr = nullptr;
    std::size_t len = 0;
    ~Impl() {
        if (addr) ::munmap(addr, len);
    }
};

MappedFile::MappedFile() noexcept = default;
MappedFile::MappedFile(MappedFile&& o) noexcept
    : data_(o.data_), size_(o.size_), impl_(std::move(o.impl_)) {
    o.data_ = nullptr;
    o.size_ = 0;
}
MappedFile& MappedFile::operator=(MappedFile&& o) noexcept {
    if (this != &o) {
        data_ = o.data_;
        size_ = o.size_;
        impl_ = std::move(o.impl_);
        o.data_ = nullptr;
        o.size_ = 0;
    }
    return *this;
}
MappedFile::~MappedFile() = default;

Result<MappedFile> MappedFile::open(const std::filesystem::path& path) {
    int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        Errc c = errno == ENOENT ? Errc::not_found : Errc::io;
        return std::unexpected(Error{c, "cannot open '" + path.string() + "': " + std::strerror(errno)});
    }
    struct stat st{};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        ::close(fd);
        return std::unexpected(Error{Errc::io, "not a regular file: '" + path.string() + "'"});
    }
    MappedFile mf;
    auto len = static_cast<std::size_t>(st.st_size);
    if (len > 0) {
        void* a = ::mmap(nullptr, len, PROT_READ, MAP_PRIVATE, fd, 0);
        if (a == MAP_FAILED) {
            int e = errno;
            ::close(fd);
            return std::unexpected(Error{Errc::io, "mmap failed for '" + path.string() + "': " + std::strerror(e)});
        }
        mf.impl_ = std::make_unique<Impl>();
        mf.impl_->addr = a;
        mf.impl_->len = len;
        mf.data_ = static_cast<const std::byte*>(a);
        mf.size_ = len;
    }
    ::close(fd);
    return mf;
}

}  // namespace netlab::results
