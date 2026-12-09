// Model loading for every subcommand and the deterministic configuration hash.
#include <fstream>
#include <iterator>
#include <string>

#include "json_codec.hpp"  // netlab_model_json (the codec behind nlmdump/nlmpack)
#include "netlab/cli/format.hpp"
#include "netlab/cli/run.hpp"
#include "netlab/model/io.hpp"

namespace netlab::cli {
namespace {

constexpr std::uint64_t kFnvOffset = 1469598103934665603ull;
constexpr std::uint64_t kFnvPrime = 1099511628211ull;

std::uint64_t fnv1a(std::uint64_t h, const void* data, std::size_t size) {
    const auto* p = static_cast<const unsigned char*>(data);
    for (std::size_t i = 0; i < size; ++i) {
        h ^= p[i];
        h *= kFnvPrime;
    }
    return h;
}

std::uint64_t fnv1a(std::uint64_t h, std::string_view s) { return fnv1a(h, s.data(), s.size()); }

}  // namespace

bool has_json_extension(const std::string& path) {
    return path.size() >= 5 && path.compare(path.size() - 5, 5, ".json") == 0;
}

Result<model::Model> load_model_path(const std::string& path) {
    if (path.empty()) return fail(ExitCode::Usage, "no model file given");
    if (has_json_extension(path)) {
        std::ifstream f(path, std::ios::binary);
        if (!f) return fail(ExitCode::BadModel, path + ": cannot read file");
        const std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        if (!f.eof() && f.fail()) return fail(ExitCode::BadModel, path + ": read error");
        auto m = model::json::from_json(text);
        if (!m) return fail(ExitCode::BadModel, path + ": " + m.error().to_string());
        if (auto v = model::validate(*m); !v) return fail(ExitCode::BadModel, path + ": " + v.error().to_string());
        return *std::move(m);
    }
    auto m = model::load_file(path);
    if (!m) return fail(ExitCode::BadModel, path + ": " + m.error().to_string());
    return *std::move(m);
}

Result<std::uint64_t> config_hash(const model::Model& m, const RunOptions& opt, std::string_view scenario,
                                  std::uint64_t seed, SimTime duration) {
    auto bytes = model::write(m);
    if (!bytes) return fail(ExitCode::BadModel, std::string("cannot serialise model: ") + bytes.error().to_string());
    std::uint64_t h = fnv1a(kFnvOffset, bytes->data(), bytes->size());
    h = fnv1a(h, "|scenario=");
    h = fnv1a(h, scenario);
    h = fnv1a(h, "|seed=");
    h = fnv1a(h, fmt_u64(seed));
    h = fnv1a(h, "|duration_ps=");
    h = fnv1a(h, fmt_i64(duration.ps()));
    // Deliberately NOT part of the hash: --partitions and --threads. By the kernel's contract
    // they cannot change a single result, so they are not part of the identity of a result; the
    // hash is what tells two *different* experiments apart. Leaving them out makes meta.bin, and
    // with it the whole run directory bar the manifest, independent of how the run was scheduled.
    for (const auto& s : opt.stats) {
        h = fnv1a(h, "|stat=");
        h = fnv1a(h, s.to_string());
    }
    return h;
}

}  // namespace netlab::cli
