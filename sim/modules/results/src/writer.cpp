#include "netlab/results/writer.hpp"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <system_error>

#include "bytes.hpp"

namespace netlab::results {
namespace fs = std::filesystem;
using namespace detail;

namespace {
Error io_error(const std::string& what, const fs::path& p) {
    return Error{Errc::io, what + " '" + p.string() + "': " + std::strerror(errno)};
}
bool write_all(std::FILE* f, const void* p, std::size_t n) { return n == 0 || std::fwrite(p, 1, n, f) == n; }
}  // namespace

// ---- VectorWriter ---------------------------------------------------------------------------

Result<std::unique_ptr<VectorWriter>> VectorWriter::create(const fs::path& file, const std::string& owner,
                                                           const std::string& name, std::uint32_t chunk_capacity) {
    if (chunk_capacity == 0 || chunk_capacity > fmt::kMaxChunkCapacity)
        return std::unexpected(Error{Errc::invalid_argument, "chunk_capacity out of range"});
    if (owner.size() + name.size() > fmt::kVectorNameArea)
        return std::unexpected(Error{Errc::invalid_argument, "owner+name too long for vector header"});

    std::vector<std::byte> hdr(fmt::kVectorHeaderSize, std::byte{0});
    std::memcpy(hdr.data(), fmt::kVectorMagic.data(), 8);
    put<std::uint32_t>(hdr.data() + 8, kSchemaVersion);
    put<std::uint32_t>(hdr.data() + 12, chunk_capacity);
    put<std::uint16_t>(hdr.data() + 16, static_cast<std::uint16_t>(owner.size()));
    put<std::uint16_t>(hdr.data() + 18, static_cast<std::uint16_t>(name.size()));
    std::memcpy(hdr.data() + 24, owner.data(), owner.size());
    std::memcpy(hdr.data() + 24 + owner.size(), name.data(), name.size());
    put<std::uint32_t>(hdr.data() + fmt::kVectorHeaderSize - 4,
                       crc32(std::span<const std::byte>(hdr.data(), fmt::kVectorHeaderSize - 4)));

    FilePtr f(std::fopen(file.string().c_str(), "wb"));
    if (!f) return std::unexpected(io_error("cannot create", file));
    if (!write_all(f.get(), hdr.data(), hdr.size()) || std::fflush(f.get()) != 0)
        return std::unexpected(io_error("cannot write header", file));

    std::unique_ptr<VectorWriter> w(new VectorWriter());
    w->file_ = std::move(f);
    w->capacity_ = chunk_capacity;
    w->times_.resize(chunk_capacity);
    w->values_.resize(chunk_capacity);
    return w;
}

VectorWriter::~VectorWriter() { (void)close(); }

void VectorWriter::write_chunk() {
    if (fill_ == 0) return;
    if (file_ && !failed_) {
        auto tb = std::as_bytes(std::span<const std::int64_t>(times_.data(), fill_));
        auto vb = std::as_bytes(std::span<const double>(values_.data(), fill_));
        std::byte h[fmt::kChunkHeaderSize]{};
        put<std::uint32_t>(h, fmt::kChunkMagic);
        put<std::uint32_t>(h + 4, fill_);
        put<std::uint32_t>(h + 8, crc32(vb, crc32(tb)));
        put<std::uint32_t>(h + 12, 0);
        if (!write_all(file_.get(), h, sizeof h) || !write_all(file_.get(), tb.data(), tb.size()) ||
            !write_all(file_.get(), vb.data(), vb.size()) || std::fflush(file_.get()) != 0)
            failed_ = true;
    }
    fill_ = 0;
}

Result<void> VectorWriter::flush() {
    write_chunk();
    if (!file_) return std::unexpected(Error{Errc::io, "vector writer closed"});
    if (failed_) return std::unexpected(Error{Errc::io, "vector write failed"});
    return {};
}

Result<void> VectorWriter::close() {
    if (!file_) return {};
    write_chunk();
    bool ok = !failed_;
    if (std::fclose(file_.release()) != 0) ok = false;
    if (!ok) return std::unexpected(Error{Errc::io, "vector write failed"});
    return {};
}

// ---- RunWriter ------------------------------------------------------------------------------

Result<RunWriter> RunWriter::create(const fs::path& dir, const RunMeta& meta) {
    std::error_code ec;
    fs::create_directories(dir / "vectors", ec);
    if (ec) return std::unexpected(Error{Errc::io, "cannot create run dir '" + dir.string() + "': " + ec.message()});

    std::byte m[fmt::kMetaSize]{};
    std::memcpy(m, fmt::kMetaMagic.data(), 8);
    put<std::uint32_t>(m + 8, meta.schema_version);
    put<std::uint32_t>(m + 12, 0);
    put<std::uint64_t>(m + 16, meta.run_id);
    put<std::uint64_t>(m + 24, meta.seed);
    put<std::uint64_t>(m + 32, meta.config_hash);
    put<std::uint32_t>(m + 40, crc32(std::span<const std::byte>(m, 40)));
    {
        FilePtr f(std::fopen((dir / "meta.bin").string().c_str(), "wb"));
        if (!f) return std::unexpected(io_error("cannot create", dir / "meta.bin"));
        if (!write_all(f.get(), m, sizeof m) || std::fflush(f.get()) != 0)
            return std::unexpected(io_error("cannot write", dir / "meta.bin"));
    }

    RunWriter w;
    w.dir_ = dir;
    w.scalars_.reset(std::fopen((dir / "scalars.bin").string().c_str(), "wb"));
    if (!w.scalars_) return std::unexpected(io_error("cannot create", dir / "scalars.bin"));
    std::byte h[fmt::kScalarHeaderSize]{};
    std::memcpy(h, fmt::kScalarMagic.data(), 8);
    put<std::uint32_t>(h + 8, kSchemaVersion);
    if (!write_all(w.scalars_.get(), h, sizeof h) || std::fflush(w.scalars_.get()) != 0)
        return std::unexpected(io_error("cannot write", dir / "scalars.bin"));
    return w;
}

RunWriter::~RunWriter() { (void)close(); }

Result<void> RunWriter::append_record(fmt::ScalarKind kind, const std::string& owner, const std::string& name,
                                      const std::vector<std::byte>& blob) {
    if (closed_ || !scalars_) return std::unexpected(Error{Errc::io, "run writer closed"});
    if (owner.size() > 0xFFFF || name.size() > 0xFFFF)
        return std::unexpected(Error{Errc::invalid_argument, "owner/name too long"});
    std::vector<std::byte> rec(fmt::kScalarRecordHeader + 8 + owner.size() + name.size() + blob.size());
    std::byte* p = rec.data() + fmt::kScalarRecordHeader;
    p[0] = static_cast<std::byte>(kind);
    p[1] = std::byte{0};
    put<std::uint16_t>(p + 2, static_cast<std::uint16_t>(owner.size()));
    put<std::uint16_t>(p + 4, static_cast<std::uint16_t>(name.size()));
    put<std::uint16_t>(p + 6, 0);
    p += 8;
    std::memcpy(p, owner.data(), owner.size());
    p += owner.size();
    std::memcpy(p, name.data(), name.size());
    p += name.size();
    if (!blob.empty()) std::memcpy(p, blob.data(), blob.size());
    std::size_t plen = rec.size() - fmt::kScalarRecordHeader;
    put<std::uint32_t>(rec.data(), static_cast<std::uint32_t>(plen));
    put<std::uint32_t>(rec.data() + 4, crc32(std::span<const std::byte>(rec.data() + fmt::kScalarRecordHeader, plen)));
    if (!write_all(scalars_.get(), rec.data(), rec.size())) return std::unexpected(io_error("write failed", dir_ / "scalars.bin"));
    return {};
}

Result<void> RunWriter::write_scalar(const std::string& owner, const std::string& name, double v) {
    std::vector<std::byte> b(8);
    put<double>(b.data(), v);
    return append_record(fmt::ScalarKind::f64, owner, name, b);
}

Result<void> RunWriter::write_int(const std::string& owner, const std::string& name, std::int64_t v) {
    std::vector<std::byte> b(8);
    put<std::int64_t>(b.data(), v);
    return append_record(fmt::ScalarKind::i64, owner, name, b);
}

Result<void> RunWriter::write_stat(const std::string& owner, const std::string& name, const SampleStat& s) {
    std::vector<std::byte> b(48);
    put<std::uint64_t>(b.data(), s.count());
    put<double>(b.data() + 8, s.sum());
    put<double>(b.data() + 16, s.count() ? s.min() : 0.0);
    put<double>(b.data() + 24, s.count() ? s.max() : 0.0);
    put<double>(b.data() + 32, s.count() ? s.mean() : 0.0);
    put<double>(b.data() + 40, s.sum_sq_dev());
    return append_record(fmt::ScalarKind::summary, owner, name, b);
}

Result<void> RunWriter::write_histogram(const std::string& owner, const std::string& name, const Histogram& h) {
    std::size_t nb = h.bins();
    std::vector<std::byte> b(24 + (nb + 1) * 8 + nb * 8);
    put<std::uint32_t>(b.data(), static_cast<std::uint32_t>(nb));
    put<std::uint32_t>(b.data() + 4, 0);
    put<std::uint64_t>(b.data() + 8, h.underflow());
    put<std::uint64_t>(b.data() + 16, h.overflow());
    std::byte* p = b.data() + 24;
    for (double e : h.edges()) {
        put<double>(p, e);
        p += 8;
    }
    for (std::size_t i = 0; i < nb; ++i) {
        put<std::uint64_t>(p, h.count(i));
        p += 8;
    }
    return append_record(fmt::ScalarKind::histogram, owner, name, b);
}

Result<VectorWriter*> RunWriter::open_vector(const std::string& owner, const std::string& name,
                                             std::uint32_t chunk_capacity) {
    if (closed_) return std::unexpected(Error{Errc::io, "run writer closed"});
    std::string base = escape_file_name(owner, name);
    if (auto it = vectors_.find(base); it != vectors_.end()) return it->second.get();
    auto w = VectorWriter::create(dir_ / "vectors" / (base + ".bin"), owner, name, chunk_capacity);
    if (!w) return std::unexpected(w.error());
    VectorWriter* raw = w->get();
    vectors_.emplace(std::move(base), std::move(*w));
    return raw;
}

Result<void> RunWriter::flush() {
    Result<void> res;
    if (scalars_ && std::fflush(scalars_.get()) != 0) res = std::unexpected(io_error("flush failed", dir_ / "scalars.bin"));
    for (auto& [k, v] : vectors_)
        if (auto r = v->flush(); !r && res) res = r;
    return res;
}

Result<void> RunWriter::close() {
    if (closed_) return {};
    closed_ = true;
    Result<void> res;
    for (auto& [k, v] : vectors_)
        if (auto r = v->close(); !r && res) res = r;
    vectors_.clear();
    if (scalars_) {
        if (std::fclose(scalars_.release()) != 0) res = std::unexpected(io_error("close failed", dir_ / "scalars.bin"));
    }
    return res;
}

}  // namespace netlab::results
