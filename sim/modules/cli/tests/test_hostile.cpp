// Hostile and degenerate input: nothing may crash, hang, or silently do the wrong thing.
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "helpers.hpp"

using namespace netlab;
using namespace netlab::cli::test;

TEST_CASE("absurd option values are refused, not clamped") {
    TempDir tmp("hostile_opts");
    const auto model_path = write_model(chain_model(0.1, 1024, 7, 0.1), tmp / "chain.nlm");
    const std::vector<std::vector<std::string>> bad{
        {"run", model_path, "--seed", "-1"},
        {"run", model_path, "--seed", "99999999999999999999999"},
        {"run", model_path, "--seed", "0x10"},
        {"run", model_path, "--duration", "-1"},
        {"run", model_path, "--duration", "1e300"},
        {"run", model_path, "--duration", "nan"},
        {"run", model_path, "--duration", "inf"},
        {"run", model_path, "--partitions", "0"},
        {"run", model_path, "--partitions", "100000"},
        {"run", model_path, "--threads", "0"},
        {"run", model_path, "--threads", "99999"},
        {"run", model_path, "--seeds", "1,1"},
        {"run", model_path, "--format", ""},
        {"run", model_path, "--duration"},
    };
    for (const auto& args : bad) {
        const auto r = run_cli(args);
        CAPTURE(args.back(), r.err);
        CHECK(r.code == cli::ExitCode::Usage);
        CHECK(r.out.empty());
        CHECK_FALSE(r.err.empty());
    }
}

TEST_CASE("very long and strange arguments are handled without crashing") {
    TempDir tmp("hostile_long");
    const auto model_path = write_model(chain_model(0.1, 1024, 7, 0.1), tmp / "chain.nlm");
    const std::string long_name(100000, 'x');
    CHECK(run_cli({"run", model_path, "--scenario", long_name}).code == cli::ExitCode::Usage);
    CHECK(run_cli({"run", "--" + long_name}).code == cli::ExitCode::Usage);
    // A pattern of nothing but wildcards must not blow up the matcher.
    const std::string stars(2000, '*');
    const auto r = run_cli({"run", model_path, "--out", (tmp / "r").string(), "--stats", stars + ":" + stars});
    CAPTURE(r.err);
    CHECK(r.code == cli::ExitCode::Ok);
    // Empty values where a name is expected.
    CHECK(run_cli({"run", model_path, "--out", ""}).code == cli::ExitCode::Ok);  // "" = no results
    CHECK(run_cli({"verify", ""}).code == cli::ExitCode::Usage);
}

TEST_CASE("directories, devices and unreadable paths instead of model files") {
    TempDir tmp("hostile_paths");
    std::filesystem::create_directories(tmp / "a_directory.nlm");
    CHECK(run_cli({"run", (tmp / "a_directory.nlm").string()}).code == cli::ExitCode::BadModel);
    CHECK(run_cli({"dump", (tmp / "a_directory.nlm").string()}).code == cli::ExitCode::BadModel);
    CHECK(run_cli({"verify", "/dev/null"}).code == cli::ExitCode::BadModel);
    CHECK(run_cli({"dump", "/dev/null"}).code == cli::ExitCode::BadModel);
    // An empty file is not a model.
    const auto empty = (tmp / "empty.nlm").string();
    { std::ofstream f(empty, std::ios::binary); }
    CHECK(run_cli({"run", empty}).code == cli::ExitCode::BadModel);
    const auto empty_json = (tmp / "empty.json").string();
    { std::ofstream f(empty_json, std::ios::binary); }
    CHECK(run_cli({"run", empty_json}).code == cli::ExitCode::BadModel);
}

TEST_CASE("a truncated model file is rejected at every entry point") {
    TempDir tmp("hostile_trunc");
    const auto good = write_model(chain_model(), tmp / "chain.nlm");
    const auto bytes = read_bytes(good);
    REQUIRE(bytes.size() > 32);
    const auto cut = (tmp / "cut.nlm").string();
    {
        std::ofstream f(cut, std::ios::binary);
        f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size() / 2));
    }
    for (const char* cmd : {"run", "dump", "verify"}) {
        const auto r = run_cli({cmd, cut});
        CAPTURE(cmd, r.err);
        CHECK(r.code == cli::ExitCode::BadModel);
    }
}

TEST_CASE("a corrupted results directory is reported, not trusted") {
    TempDir tmp("hostile_results");
    const auto model_path = write_model(chain_model(0.1, 1024, 7, 0.2), tmp / "chain.nlm");
    const auto dir = tmp / "r";
    REQUIRE(run_cli({"run", model_path, "--out", dir.string()}).code == cli::ExitCode::Ok);
    // Clobber meta.bin.
    {
        std::ofstream f(dir / "meta.bin", std::ios::binary | std::ios::trunc);
        f << "junk";
    }
    CHECK(run_cli({"stats", dir.string(), "--meta"}).code == cli::ExitCode::ResultsError);
    // Remove scalars.bin entirely.
    std::filesystem::remove(dir / "scalars.bin");
    CHECK(run_cli({"stats", dir.string()}).code == cli::ExitCode::ResultsError);
}

TEST_CASE("the output directory is never confused with something else") {
    TempDir tmp("hostile_out");
    const auto model_path = write_model(chain_model(0.1, 1024, 7, 0.2), tmp / "chain.nlm");
    // --out pointing at an existing file.
    const auto r = run_cli({"run", model_path, "--out", model_path});
    CHECK(r.code == cli::ExitCode::ResultsError);
    CHECK(r.err.find("not a directory") != std::string::npos);
    // --out into a deep path that does not exist yet is created.
    const auto deep = (tmp / "a" / "b" / "c").string();
    CHECK(run_cli({"run", model_path, "--out", deep}).code == cli::ExitCode::Ok);
    CHECK(std::filesystem::exists(std::filesystem::path(deep) / "meta.bin"));
    // --force on a directory holding unrelated files replaces it wholesale.
    {
        std::ofstream f(std::filesystem::path(deep) / "stale.txt", std::ios::binary);
        f << "left over from an earlier format";
    }
    CHECK(run_cli({"run", model_path, "--out", deep, "--force"}).code == cli::ExitCode::Ok);
    CHECK_FALSE(std::filesystem::exists(std::filesystem::path(deep) / "stale.txt"));
}

TEST_CASE("a model that is valid but has nothing to simulate still runs") {
    TempDir tmp("hostile_empty_model");
    model::ModelBuilder b("empty");
    model::Scenario sc;
    sc.name = "base";
    sc.duration = SimTime::from_seconds(1.0);
    b.scenario(sc);
    auto m = b.build();
    REQUIRE(m.has_value());
    const auto path = write_model(*m, tmp / "empty.nlm");
    const auto r = run_cli({"run", path, "--out", (tmp / "r").string()});
    CAPTURE(r.out, r.err);
    CHECK(r.code == cli::ExitCode::Ok);
    CHECK(r.out.find("nodes: 0") != std::string::npos);
    CHECK(r.out.find("events: 0") != std::string::npos);
    // An empty run directory is still a well-formed one.
    CHECK(run_cli({"stats", (tmp / "r").string(), "--format", "csv"}).out ==
          "owner,name,kind,value,count,min,max,mean,stddev\n");
}

TEST_CASE("a duration of zero is refused rather than producing an empty run") {
    TempDir tmp("hostile_zero");
    const auto model_path = write_model(chain_model(), tmp / "chain.nlm");
    const auto r = run_cli({"run", model_path, "--duration", "0"});
    CHECK(r.code == cli::ExitCode::Usage);
    CHECK(r.err.find("no simulation duration") != std::string::npos);
}

TEST_CASE("repeated and conflicting options take the last value") {
    TempDir tmp("hostile_repeat");
    const auto model_path = write_model(chain_model(0.1, 1024, 7, 0.2), tmp / "chain.nlm");
    const auto r = run_cli({"run", model_path, "--seed", "1", "--seed", "2", "--out", (tmp / "r").string()});
    REQUIRE(r.code == cli::ExitCode::Ok);
    CHECK(r.out.find("seed: 2\n") != std::string::npos);
}

TEST_CASE("a sweep with many seeds does not explode the layout") {
    TempDir tmp("hostile_sweep");
    const auto model_path = write_model(chain_model(1.0, 1024, 7, 0.01), tmp / "chain.nlm");
    const auto out = (tmp / "s").string();
    REQUIRE(run_cli({"batch", model_path, "--out", out, "--seed-count", "40", "--jobs", "4"}).code ==
            cli::ExitCode::Ok);
    std::size_t dirs = 0;
    for (const auto& e : std::filesystem::directory_iterator(out)) dirs += e.is_directory() ? 1 : 0;
    CHECK(dirs == 40);
    CHECK(run_cli({"batch", model_path, "--out", out, "--seed-count", "100001"}).code == cli::ExitCode::Usage);
}
