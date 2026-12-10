// The real `netlab` executable: exit codes, stream separation and --help for every subcommand.
// Running the binary (and not only dispatch()) is what proves main(), the exit-code mapping and
// the stdout/stderr split.
#include <catch2/catch_test_macros.hpp>

#include <sys/wait.h>

#include <array>
#include <cstdio>
#include <cstdlib>
// GCC 15 raises -Wmaybe-uninitialized false positives from inside its own <regex> headers as
// soon as this translation unit is optimised: std::function's move constructor is inlined into
// std::__detail::_NFA<...>::_M_insert_subexpr_begin/_end, and the diagnostic points at
// std_function.h, not at any code here. The project sets no default CMAKE_BUILD_TYPE and is
// clean that way, but with -Werror the warnings make any optimised configuration (for instance
// -DCMAKE_BUILD_TYPE=RelWithDebInfo, which is -O2 -g -DNDEBUG on top of the project's
// ASan/UBSan flags) fail to build. Suppressed here rather than globally: it is this header's
// bug, and the suppression must not cover our own code.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
#include <regex>
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif
#include <sstream>
#include <string>
#include <vector>

#include "helpers.hpp"
#include "netlab/cli/commands.hpp"

using namespace netlab;
using namespace netlab::cli::test;

namespace {

struct Exec {
    int code = -1;
    std::string out;
    std::string err;
};

std::string shell_quote(const std::string& s) {
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') out += "'\\''";
        else out += c;
    }
    out += "'";
    return out;
}

// Runs the netlab binary with `args`, capturing stdout and stderr separately.
Exec exec_netlab(const std::vector<std::string>& args, const TempDir& tmp) {
    const auto out_file = (tmp / "stdout.txt").string();
    const auto err_file = (tmp / "stderr.txt").string();
    std::string cmd = shell_quote(NETLAB_CLI_EXE);
    for (const auto& a : args) cmd += " " + shell_quote(a);
    cmd += " >" + shell_quote(out_file) + " 2>" + shell_quote(err_file);
    Exec e;
    const int rc = std::system(cmd.c_str());
    e.code = (rc >= 0 && WIFEXITED(rc)) ? WEXITSTATUS(rc) : -1;
    e.out = read_text(out_file);
    e.err = read_text(err_file);
    return e;
}

}  // namespace

TEST_CASE("the binary runs a model and reports on stdout only") {
    TempDir tmp("e2e_run");
    const auto model_path = write_model(chain_model(0.01, 1024, 7, 0.3), tmp / "chain.nlm");
    const auto r = exec_netlab({"run", model_path, "--out", (tmp / "r").string()}, tmp);
    CAPTURE(r.out, r.err);
    CHECK(r.code == 0);
    CHECK(r.err.empty());
    CHECK(r.out.find("seed: 7") != std::string::npos);
    CHECK(std::filesystem::exists(tmp / "r" / "scalars.bin"));
}

TEST_CASE("progress goes to stderr, results to stdout") {
    TempDir tmp("e2e_streams");
    const auto model_path = write_model(chain_model(0.01, 1024, 7, 0.3), tmp / "chain.nlm");
    const auto r = exec_netlab({"run", model_path, "--out", (tmp / "r").string(), "--progress"}, tmp);
    CHECK(r.code == 0);
    CHECK(r.err.find("netlab: t=") != std::string::npos);
    CHECK(r.out.find("netlab: t=") == std::string::npos);
    CHECK(r.out.find("seed: 7") != std::string::npos);
}

TEST_CASE("exit codes of the binary match the documented table") {
    TempDir tmp("e2e_codes");
    const auto model_path = write_model(chain_model(0.1, 1024, 7, 0.1), tmp / "chain.nlm");
    CHECK(exec_netlab({"info"}, tmp).code == 0);
    CHECK(exec_netlab({}, tmp).code == 2);                       // no command
    CHECK(exec_netlab({"nosuchcommand"}, tmp).code == 2);
    CHECK(exec_netlab({"run"}, tmp).code == 2);                  // no model
    CHECK(exec_netlab({"run", "--nope", model_path}, tmp).code == 2);
    CHECK(exec_netlab({"run", (tmp / "missing.nlm").string()}, tmp).code == 3);
    CHECK(exec_netlab({"stats", (tmp / "missing").string()}, tmp).code == 5);
    // A run whose output directory cannot be created: 5 (results error).
    const auto blocked = (tmp / "chain.nlm").string();  // an existing *file* as --out
    CHECK(exec_netlab({"run", model_path, "--out", blocked}, tmp).code == 5);
}

TEST_CASE("every subcommand has --help and prints its usage line to stdout") {
    TempDir tmp("e2e_help");
    for (const auto& sub : cli::subcommands()) {
        const auto r = exec_netlab({std::string(sub.name), "--help"}, tmp);
        CAPTURE(sub.name, r.out, r.err);
        CHECK(r.code == 0);
        CHECK(r.err.empty());
        CHECK(r.out.find(std::string("usage: netlab ") + std::string(sub.name)) != std::string::npos);
        CHECK(r.out.find("exit codes:") != std::string::npos);
        // -h is the short form of --help everywhere.
        CHECK(exec_netlab({std::string(sub.name), "-h"}, tmp).out == r.out);
    }
}

TEST_CASE("the top-level help lists every subcommand and the exit codes") {
    TempDir tmp("e2e_tophelp");
    const auto r = exec_netlab({"--help"}, tmp);
    CHECK(r.code == 0);
    for (const auto& sub : cli::subcommands()) CHECK(r.out.find(std::string(sub.name)) != std::string::npos);
    CHECK(r.out.find("exit codes:") != std::string::npos);
    CHECK(exec_netlab({"help"}, tmp).out == r.out);
    // Without arguments the usage goes to stderr and the exit code is a usage error.
    const auto none = exec_netlab({}, tmp);
    CHECK(none.out.empty());
    CHECK(none.err.find("usage: netlab") != std::string::npos);
}

TEST_CASE("version") {
    TempDir tmp("e2e_version");
    const auto r = exec_netlab({"version"}, tmp);
    CHECK(r.code == 0);
    CHECK(r.out == std::string("netlab ") + std::string(cli::kVersion) + "\n");
    CHECK(exec_netlab({"--version"}, tmp).out == r.out);
}

TEST_CASE("a full workflow through the binary: pack, verify, batch, stats") {
    TempDir tmp("e2e_flow");
    const auto json_path = (tmp / "chain.json").string();
    write_model(chain_model(0.01, 1024, 7, 0.4, 1e-4), json_path);
    const auto nlm = (tmp / "chain.nlm").string();
    REQUIRE(exec_netlab({"pack", json_path, "--out", nlm}, tmp).code == 0);
    REQUIRE(exec_netlab({"verify", nlm}, tmp).code == 0);
    const auto sweep = (tmp / "sweep").string();
    REQUIRE(exec_netlab({"batch", nlm, "--out", sweep, "--seed-count", "4", "--jobs", "2"}, tmp).code == 0);
    const auto stats = exec_netlab({"stats", "--aggregate", "--filter", "n1.proc:*", "--format", "json",
                                    (tmp / "sweep" / "seed-1").string(), (tmp / "sweep" / "seed-2").string(),
                                    (tmp / "sweep" / "seed-3").string(), (tmp / "sweep" / "seed-4").string()},
                                   tmp);
    CAPTURE(stats.out, stats.err);
    CHECK(stats.code == 0);
    CHECK(stats.out.find("\"runs\": 4") != std::string::npos);
    CHECK(stats.out.find("End-to-End Delay") != std::string::npos);
}

// Four children share one stderr. Each progress line is composed in full and written with a
// single insertion, so it reaches the terminal as one write(2) and cannot be cut in half by a
// sibling - which is what the seed tag is for in the first place.
TEST_CASE("progress lines of a parallel sweep are whole lines") {
    TempDir tmp("e2e_progress_par");
    const auto model_path = write_model(chain_model(0.005, 1024, 7, 0.2), tmp / "chain.nlm");
    const auto r = exec_netlab({"batch", model_path, "--out", (tmp / "s").string(), "--seed-count", "4",
                                "--jobs", "4", "--progress"},
                               tmp);
    CAPTURE(r.err.substr(0, 2000));
    REQUIRE(r.code == 0);
    const std::regex grammar(R"(^netlab: seed=[0-9]+ t=[0-9][0-9.eE+-]*s [0-9]+\.[0-9]% events=[0-9]+$)");
    std::size_t lines = 0, bad = 0;
    std::string first_bad;
    std::istringstream in(r.err);
    for (std::string line; std::getline(in, line);) {
        if (line.empty()) continue;
        ++lines;
        if (!std::regex_match(line, grammar)) {
            ++bad;
            if (first_bad.empty()) first_bad = line;
        }
    }
    CAPTURE(first_bad);
    CHECK(lines > 300);  // ~100 lines per seed
    CHECK(bad == 0);
}
