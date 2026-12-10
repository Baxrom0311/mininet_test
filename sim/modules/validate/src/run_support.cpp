#include "run_support.hpp"

#include <cstdio>
#include <filesystem>
#include <set>
#include <string>
#include <system_error>
#include <utility>

namespace netlab::validate {

namespace fs = std::filesystem;

std::uint32_t distinct_partitions(std::span<const kernel::PartitionId> assignment) {
    const std::set<kernel::PartitionId> ids(assignment.begin(), assignment.end());
    return ids.empty() ? 1u : static_cast<std::uint32_t>(ids.size());
}

std::uint64_t config_hash(const ValidationCase& c, const RunRequest& rq) {
    std::string s = c.id + "|" + std::to_string(c.duration_s) + "|" + std::to_string(c.warmup_s) + "|" +
                    std::to_string(rq.seed) + "|" + std::to_string(rq.partitions) + "|" + std::to_string(rq.threads);
    for (const auto& [k, v] : c.model.params) {
        char buf[48];
        std::snprintf(buf, sizeof buf, "%.17g", v);
        s += "|" + k + "=" + buf;
    }
    std::uint64_t h = 1469598103934665603ull;
    for (char ch : s) {
        h ^= static_cast<std::uint64_t>(static_cast<unsigned char>(ch));
        h *= 1099511628211ull;
    }
    return h;
}

Result<results::RunWriter> make_writer(const RunRequest& rq) {
    std::error_code ec;
    fs::create_directories(rq.out_dir, ec);
    if (ec) return fail(Errc::Io, "cannot create " + rq.out_dir.string() + ": " + ec.message());
    results::RunMeta meta;
    meta.run_id = rq.seed;
    meta.seed = rq.seed;
    meta.config_hash = config_hash(*rq.kase, rq);
    auto w = results::RunWriter::create(rq.out_dir, meta);
    if (!w) return fail(Errc::Io, "cannot create run directory " + rq.out_dir.string() + ": " + w.error().message);
    return std::move(*w);
}

}  // namespace netlab::validate
