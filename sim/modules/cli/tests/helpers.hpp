#pragma once
// Test scaffolding: temporary directories, models built with the builder API, and in-process
// invocation of the CLI with captured streams.
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/cli/commands.hpp"
#include "netlab/cli/registry.hpp"
#include "netlab/model/io.hpp"

namespace netlab::cli::test {

// A directory under the build tree, unique per process and call, removed by the fixture's
// destructor. Only test scaffolding uses the pid: nothing a test asserts on depends on it.
class TempDir {
public:
    explicit TempDir(std::string_view tag);
    ~TempDir();
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    const std::filesystem::path& path() const { return path_; }
    std::filesystem::path operator/(std::string_view rel) const { return path_ / rel; }

private:
    std::filesystem::path path_;
};

struct CliResult {
    ExitCode code = ExitCode::Ok;
    std::string out;
    std::string err;
};

// Runs `netlab <args...>` in-process against `reg` (the built-in registry by default).
CliResult run_cli(std::vector<std::string> args);
CliResult run_cli(std::vector<std::string> args, const Registry& reg);

// Two stations connected by one point-to-point link: n0 runs builtin.source, n1 builtin.sink.
// `interarrival_s` and `size_bits` configure the source; the scenario is "base". A positive
// `ber` makes the link lose packets, which is the only source of randomness in these models and
// therefore what makes a seed sweep interesting.
// `packet_count` 0 (the default) means "until the end of the run"; a small positive count makes
// a model whose event sequence ends long before the scenario does, which is what a test of a
// very long duration needs.
model::Model chain_model(double interarrival_s = 0.01, std::int64_t size_bits = 1024,
                         std::uint64_t seed = 7, double duration_s = 1.0, double ber = 0.0,
                         std::int64_t packet_count = 0);
// A line of `nodes` stations: source, forwarders, sink. Useful for partitioning/thread tests.
// A positive `ber` gives every link a bit error rate, which is the only randomness in these
// models: without it the event sequence is the same whatever the per-module random streams do,
// so a determinism test over partitions and threads would prove nothing about them.
model::Model line_model(std::size_t nodes, double interarrival_s = 0.01, std::uint64_t seed = 7,
                        double duration_s = 1.0, double ber = 0.0);

// Writes a model as .nlm (or .json when the path ends in .json) and returns the path as string.
std::string write_model(const model::Model& m, const std::filesystem::path& path);

// Splits CSV output into rows of fields (RFC 4180 quoting, no embedded newlines).
std::vector<std::vector<std::string>> parse_csv(const std::string& text);

std::string read_text(const std::filesystem::path& p);
std::vector<std::uint8_t> read_bytes(const std::filesystem::path& p);
// Every regular file below `dir`, relative, sorted.
std::vector<std::string> list_files(const std::filesystem::path& dir);
// Compares two directories file by file; `diff` receives a description of the first difference.
bool dirs_identical(const std::filesystem::path& a, const std::filesystem::path& b, std::string& diff);

}  // namespace netlab::cli::test
