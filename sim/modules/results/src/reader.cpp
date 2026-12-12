#include "netlab/results/reader.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>

#include "netlab/results/series_bounds.hpp"

#include "bytes.hpp"

namespace netlab::results {
namespace fs = std::filesystem;
using namespace detail;

namespace {
std::unexpected<Error> err(Errc c, std::string m) { return std::unexpected(Error{c, std::move(m)}); }

bool magic_ok(std::span<const std::byte> b, const std::array<char, 8>& m) {
    return b.size() >= 8 && std::memcmp(b.data(), m.data(), 8) == 0;
}
}  // namespace

// ---- meta -----------------------------------------------------------------------------------

Result<RunMeta> read_meta(const fs::path& file) {
    auto mf = MappedFile::open(file);
    if (!mf) return std::unexpected(mf.error());
    auto b = mf->bytes();
    if (b.size() < fmt::kMetaSize) return err(Errc::truncated, "meta.bin truncated: " + file.string());
    if (!magic_ok(b, fmt::kMetaMagic)) return err(Errc::bad_magic, "meta.bin bad magic: " + file.string());
    if (get<std::uint32_t>(b.data() + 40) != crc32(b.first(40))) return err(Errc::corrupt, "meta.bin CRC mismatch: " + file.string());
    RunMeta m;
    m.schema_version = get<std::uint32_t>(b.data() + 8);
    if (m.schema_version != kSchemaVersion)
        return err(Errc::bad_version, "unsupported schema version " + std::to_string(m.schema_version));
    m.run_id = get<std::uint64_t>(b.data() + 16);
    m.seed = get<std::uint64_t>(b.data() + 24);
    m.config_hash = get<std::uint64_t>(b.data() + 32);
    return m;
}

// ---- scalars --------------------------------------------------------------------------------

namespace {
// Parses one record payload; returns false (with reason) on malformed content.
bool parse_scalar(std::span<const std::byte> p, ScalarRecord& r, std::string& why) {
    if (p.size() < 8) { why = "record too short"; return false; }
    auto kind = std::to_integer<std::uint8_t>(p[0]);
    std::size_t ol = get<std::uint16_t>(p.data() + 2), nl = get<std::uint16_t>(p.data() + 4);
    if (8 + ol + nl > p.size()) { why = "record string lengths exceed payload"; return false; }
    r.owner.assign(reinterpret_cast<const char*>(p.data() + 8), ol);
    r.name.assign(reinterpret_cast<const char*>(p.data() + 8 + ol), nl);
    auto blob = p.subspan(8 + ol + nl);
    constexpr double nan = std::numeric_limits<double>::quiet_NaN();
    switch (kind) {
        case 0:
            if (blob.size() != 8) { why = "bad f64 record"; return false; }
            r.kind = fmt::ScalarKind::f64;
            r.value = get<double>(blob.data());
            return true;
        case 1:
            if (blob.size() != 8) { why = "bad i64 record"; return false; }
            r.kind = fmt::ScalarKind::i64;
            r.int_value = get<std::int64_t>(blob.data());
            r.value = static_cast<double>(r.int_value);
            return true;
        case 2: {
            if (blob.size() != 48) { why = "bad summary record"; return false; }
            r.kind = fmt::ScalarKind::summary;
            auto n = get<std::uint64_t>(blob.data());
            r.stat = SampleStat::from_summary(n, get<double>(blob.data() + 8), get<double>(blob.data() + 16),
                                              get<double>(blob.data() + 24), get<double>(blob.data() + 32),
                                              get<double>(blob.data() + 40));
            r.value = n ? get<double>(blob.data() + 32) : nan;
            return true;
        }
        case 3: {
            if (blob.size() < 24) { why = "bad histogram record"; return false; }
            std::size_t nb = get<std::uint32_t>(blob.data());
            if (nb == 0 || blob.size() != 24 + (nb + 1) * 8 + nb * 8) { why = "bad histogram size"; return false; }
            std::vector<double> edges(nb + 1);
            std::vector<std::uint64_t> counts(nb);
            const std::byte* q = blob.data() + 24;
            for (auto& e : edges) { e = get<double>(q); q += 8; }
            for (auto& c : counts) { c = get<std::uint64_t>(q); q += 8; }
            r.kind = fmt::ScalarKind::histogram;
            r.histogram = Histogram::from_parts(std::move(edges), std::move(counts),
                                                get<std::uint64_t>(blob.data() + 8), get<std::uint64_t>(blob.data() + 16));
            r.value = nan;
            return true;
        }
        default: why = "unknown scalar kind " + std::to_string(kind); return false;
    }
}
}  // namespace

Result<ScalarReader> ScalarReader::open(const fs::path& file) {
    auto mf = MappedFile::open(file);
    if (!mf) return std::unexpected(mf.error());
    auto b = mf->bytes();
    if (b.size() < fmt::kScalarHeaderSize) return err(Errc::truncated, "scalars.bin header truncated: " + file.string());
    if (!magic_ok(b, fmt::kScalarMagic)) return err(Errc::bad_magic, "scalars.bin bad magic: " + file.string());
    if (get<std::uint32_t>(b.data() + 8) != kSchemaVersion) return err(Errc::bad_version, "unsupported scalars.bin version");

    ScalarReader r;
    std::size_t pos = fmt::kScalarHeaderSize;
    auto stop = [&](std::string why) {
        r.complete_ = false;
        r.problem_ = std::move(why) + " at offset " + std::to_string(pos);
    };
    while (pos < b.size()) {
        if (b.size() - pos < fmt::kScalarRecordHeader) { stop("truncated record header"); break; }
        std::size_t plen = get<std::uint32_t>(b.data() + pos);
        std::uint32_t crc = get<std::uint32_t>(b.data() + pos + 4);
        if (plen > b.size() - pos - fmt::kScalarRecordHeader) { stop("truncated record"); break; }
        auto payload = b.subspan(pos + fmt::kScalarRecordHeader, plen);
        if (crc32(payload) != crc) { stop("record CRC mismatch"); break; }
        ScalarRecord rec;
        std::string why;
        if (!parse_scalar(payload, rec, why)) { stop(why); break; }
        r.records_.push_back(std::move(rec));
        pos += fmt::kScalarRecordHeader + plen;
    }
    r.index_.resize(r.records_.size());
    for (std::size_t i = 0; i < r.index_.size(); ++i) r.index_[i] = i;
    std::sort(r.index_.begin(), r.index_.end(), [&](std::size_t a, std::size_t c) {
        const auto &x = r.records_[a], &y = r.records_[c];
        if (x.owner != y.owner) return x.owner < y.owner;
        if (x.name != y.name) return x.name < y.name;
        return a < c;
    });
    return r;
}

const ScalarRecord* ScalarReader::find(const std::string& owner, const std::string& name) const {
    auto cmp_less = [&](std::size_t i, const std::pair<const std::string&, const std::string&>& k) {
        const auto& x = records_[i];
        if (x.owner != k.first) return x.owner < k.first;
        return x.name < k.second;
    };
    std::pair<const std::string&, const std::string&> key{owner, name};
    auto it = std::lower_bound(index_.begin(), index_.end(), key, cmp_less);
    // advance to the last equal element (latest write wins)
    const ScalarRecord* found = nullptr;
    for (; it != index_.end() && records_[*it].owner == owner && records_[*it].name == name; ++it) found = &records_[*it];
    return found;
}

// ---- vectors --------------------------------------------------------------------------------

Result<VectorReader> VectorReader::open(const fs::path& file, OpenOptions opt) {
    auto mf = MappedFile::open(file);
    if (!mf) return std::unexpected(mf.error());
    VectorReader r;
    r.map_ = std::move(*mf);
    auto b = r.map_.bytes();
    if (b.size() < fmt::kVectorHeaderSize) return err(Errc::truncated, "vector header truncated: " + file.string());
    if (!magic_ok(b, fmt::kVectorMagic)) return err(Errc::bad_magic, "vector bad magic: " + file.string());
    if (get<std::uint32_t>(b.data() + 8) != kSchemaVersion) return err(Errc::bad_version, "unsupported vector version");
    if (get<std::uint32_t>(b.data() + fmt::kVectorHeaderSize - 4) != crc32(b.first(fmt::kVectorHeaderSize - 4)))
        return err(Errc::corrupt, "vector header CRC mismatch: " + file.string());
    std::uint32_t cap = get<std::uint32_t>(b.data() + 12);
    std::size_t ol = get<std::uint16_t>(b.data() + 16), nl = get<std::uint16_t>(b.data() + 18);
    if (cap == 0 || cap > fmt::kMaxChunkCapacity || ol + nl > fmt::kVectorNameArea)
        return err(Errc::corrupt, "vector header fields invalid: " + file.string());
    r.owner_.assign(reinterpret_cast<const char*>(b.data() + 24), ol);
    r.name_.assign(reinterpret_cast<const char*>(b.data() + 24 + ol), nl);

    std::size_t pos = fmt::kVectorHeaderSize;
    auto stop = [&](const char* why) {
        r.complete_ = false;
        r.problem_ = std::string(why) + " at offset " + std::to_string(pos);
    };
    while (pos < b.size()) {
        if (b.size() - pos < fmt::kChunkHeaderSize) { stop("truncated chunk header"); break; }
        if (get<std::uint32_t>(b.data() + pos) != fmt::kChunkMagic) { stop("bad chunk magic"); break; }
        std::uint32_t cnt = get<std::uint32_t>(b.data() + pos + 4);
        if (cnt == 0 || cnt > cap) { stop("bad chunk count"); break; }
        std::size_t need = fmt::kChunkHeaderSize + std::size_t{16} * cnt;
        if (b.size() - pos < need) { stop("truncated chunk"); break; }
        if (opt.verify_crc &&
            get<std::uint32_t>(b.data() + pos + 8) != crc32(b.subspan(pos + fmt::kChunkHeaderSize, std::size_t{16} * cnt))) {
            stop("chunk CRC mismatch");
            break;
        }
        r.chunks_.push_back(Chunk{pos, cnt, r.total_});
        r.total_ += cnt;
        pos += need;
    }
    return r;
}

std::span<const std::int64_t> VectorReader::chunk_times_ps(std::size_t i) const {
    const auto& c = chunks_.at(i);
    return {reinterpret_cast<const std::int64_t*>(map_.bytes().data() + c.offset + fmt::kChunkHeaderSize), c.count};
}

std::span<const double> VectorReader::chunk_values(std::size_t i) const {
    const auto& c = chunks_.at(i);
    return {reinterpret_cast<const double*>(map_.bytes().data() + c.offset + fmt::kChunkHeaderSize +
                                            std::size_t{8} * c.count),
            c.count};
}

std::pair<std::int64_t, double> VectorReader::at(std::uint64_t i) const {
    if (i >= total_) throw std::out_of_range("VectorReader::at: index out of range");
    auto it = std::upper_bound(chunks_.begin(), chunks_.end(), i, [](std::uint64_t v, const Chunk& c) { return v < c.first; });
    auto ci = static_cast<std::size_t>(it - chunks_.begin()) - 1;
    auto off = static_cast<std::size_t>(i - chunks_[ci].first);
    return {chunk_times_ps(ci)[off], chunk_values(ci)[off]};
}

void VectorReader::for_each(const std::function<void(std::int64_t, double)>& fn) const {
    for (std::size_t c = 0; c < chunks_.size(); ++c) {
        auto t = chunk_times_ps(c);
        auto v = chunk_values(c);
        for (std::size_t i = 0; i < t.size(); ++i) fn(t[i], v[i]);
    }
}

VectorSummary VectorReader::summary() const {
    VectorSummary s;
    s.count = total_;
    if (!total_) return s;
    SampleStat st;
    s.t_min_ps = std::numeric_limits<std::int64_t>::max();
    s.t_max_ps = std::numeric_limits<std::int64_t>::min();
    for (std::size_t c = 0; c < chunks_.size(); ++c) {
        for (auto t : chunk_times_ps(c)) {
            s.t_min_ps = std::min(s.t_min_ps, t);
            s.t_max_ps = std::max(s.t_max_ps, t);
        }
        for (double v : chunk_values(c)) {
            // A row that carries no value is not a sample: folding it in would make min, max, mean
            // and the deviation NaN for the whole vector, and a never-written statistic is now
            // exactly one such row (netlab/results/series_bounds.hpp).
            if (is_no_value(v)) {
                ++s.no_value;
                continue;
            }
            st.add(v);
        }
    }
    if (st.count() == 0) return s;
    s.v_min = st.min();
    s.v_max = st.max();
    s.mean = st.mean();
    s.stddev = st.stddev();
    return s;
}

Result<void> VectorReader::verify() const {
    auto b = map_.bytes();
    for (std::size_t i = 0; i < chunks_.size(); ++i) {
        const auto& c = chunks_[i];
        auto data = b.subspan(c.offset + fmt::kChunkHeaderSize, std::size_t{16} * c.count);
        if (get<std::uint32_t>(b.data() + c.offset + 8) != crc32(data))
            return err(Errc::corrupt, "chunk " + std::to_string(i) + " CRC mismatch");
    }
    if (!complete_) return err(Errc::truncated, problem_);
    return {};
}

// ---- run ------------------------------------------------------------------------------------

Result<RunReader> RunReader::open(const fs::path& dir) {
    RunReader r;
    r.dir_ = dir;
    auto m = read_meta(dir / "meta.bin");
    if (!m) return std::unexpected(m.error());
    r.meta_ = *m;
    auto s = ScalarReader::open(dir / "scalars.bin");
    if (!s) return std::unexpected(s.error());
    r.scalars_ = std::move(*s);

    std::error_code ec;
    if (fs::is_directory(dir / "vectors", ec)) {
        std::vector<fs::path> files;
        for (const auto& e : fs::directory_iterator(dir / "vectors", ec))
            if (e.is_regular_file() && e.path().extension() == ".bin") files.push_back(e.path());
        std::sort(files.begin(), files.end());
        for (const auto& f : files) {
            auto v = VectorReader::open(f);
            if (!v) {  // unreadable header: keep the run usable, report the file as incomplete
                r.vectors_.push_back(VectorInfo{"", f.stem().string(), f, 0, false});
                continue;
            }
            r.vectors_.push_back(VectorInfo{v->owner(), v->name(), f, v->size(), v->complete()});
        }
        std::sort(r.vectors_.begin(), r.vectors_.end(), [](const VectorInfo& a, const VectorInfo& b) {
            return a.owner != b.owner ? a.owner < b.owner : a.name < b.name;
        });
    }
    return r;
}

Result<VectorReader> RunReader::open_vector(const std::string& owner, const std::string& name, OpenOptions opt) const {
    auto p = dir_ / "vectors" / (escape_file_name(owner, name) + ".bin");
    return VectorReader::open(p, opt);
}

}  // namespace netlab::results
