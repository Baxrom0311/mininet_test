// `netlab dump`, `netlab pack` and `netlab verify`.
#include <catch2/catch_test_macros.hpp>

#include <fstream>
#include <string>

#include "helpers.hpp"
#include "netlab/model/io.hpp"

using namespace netlab;
using namespace netlab::cli::test;

TEST_CASE("dump and pack round-trip to the same canonical bytes") {
    TempDir tmp("model_rt");
    const auto m = chain_model(0.01, 1024, 7, 1.0);
    const auto nlm = write_model(m, tmp / "chain.nlm");

    const auto dumped = run_cli({"dump", nlm});
    CAPTURE(dumped.err);
    REQUIRE(dumped.code == cli::ExitCode::Ok);
    CHECK(dumped.err.empty());
    CHECK(dumped.out.starts_with("{\n"));
    CHECK(dumped.out.ends_with("\n"));

    const auto json_path = (tmp / "chain.json").string();
    {
        std::ofstream f(json_path, std::ios::binary | std::ios::trunc);
        f << dumped.out;
    }
    const auto packed = (tmp / "again.nlm").string();
    REQUIRE(run_cli({"pack", json_path, "--out", packed}).code == cli::ExitCode::Ok);
    // The writer is canonical, so the round trip is byte-exact.
    CHECK(read_bytes(packed) == read_bytes(nlm));
    // ... and dumping the repacked file gives the same JSON again.
    CHECK(run_cli({"dump", packed}).out == dumped.out);
}

TEST_CASE("dump writes to a file and honours --indent") {
    TempDir tmp("model_dump");
    const auto nlm = write_model(chain_model(), tmp / "chain.nlm");
    const auto out = (tmp / "m.json").string();
    const auto r = run_cli({"dump", nlm, "--out", out});
    REQUIRE(r.code == cli::ExitCode::Ok);
    CHECK(r.out.empty());
    CHECK(read_text(out) == run_cli({"dump", nlm}).out);

    const auto flat = run_cli({"dump", nlm, "--indent", "0"});
    REQUIRE(flat.code == cli::ExitCode::Ok);
    CHECK(flat.out.size() < read_text(out).size());  // same content, no indentation
    CHECK(run_cli({"dump", nlm, "--indent", "9"}).code == cli::ExitCode::Usage);
    CHECK(run_cli({"dump", nlm, "--indent", "x"}).code == cli::ExitCode::Usage);
}

TEST_CASE("dump and pack error paths") {
    TempDir tmp("model_err");
    CHECK(run_cli({"dump"}).code == cli::ExitCode::Usage);
    CHECK(run_cli({"dump", (tmp / "nope.nlm").string()}).code == cli::ExitCode::BadModel);
    CHECK(run_cli({"pack", (tmp / "nope.json").string(), "--out", (tmp / "x.nlm").string()}).code ==
          cli::ExitCode::BadModel);
    CHECK(run_cli({"pack", (tmp / "nope.json").string()}).code == cli::ExitCode::Usage);
    // Not JSON at all.
    const auto bad = (tmp / "bad.json").string();
    {
        std::ofstream f(bad, std::ios::binary);
        f << "{ this is not json";
    }
    const auto r = run_cli({"pack", bad, "--out", (tmp / "y.nlm").string()});
    CHECK(r.code == cli::ExitCode::BadModel);
    CHECK_FALSE(r.err.empty());
    // A .nlm that is really a text file.
    const auto fake = (tmp / "fake.nlm").string();
    {
        std::ofstream f(fake, std::ios::binary);
        f << "not a flatbuffer at all";
    }
    CHECK(run_cli({"dump", fake}).code == cli::ExitCode::BadModel);
}

TEST_CASE("a write that cannot be done is exit code 1, not a model error") {
    TempDir tmp("model_write_fail");
    const auto nlm = write_model(chain_model(), tmp / "chain.nlm");
    const auto unwritable = (tmp / "no_such_dir" / "out.json").string();
    const auto d = run_cli({"dump", nlm, "--out", unwritable});
    CHECK(d.code == cli::ExitCode::Failed);
    CHECK(d.err.find("cannot open for writing") != std::string::npos);

    const auto json_path = (tmp / "chain.json").string();
    write_model(chain_model(), json_path);
    const auto p = run_cli({"pack", json_path, "--out", (tmp / "no_such_dir" / "out.nlm").string()});
    CHECK(p.code == cli::ExitCode::Failed);
    CHECK_FALSE(p.err.empty());
}

TEST_CASE("verify accepts a good model and reports counts") {
    TempDir tmp("verify_ok");
    const auto nlm = write_model(chain_model(), tmp / "chain.nlm");
    const auto r = run_cli({"verify", nlm});
    CAPTURE(r.out, r.err);
    REQUIRE(r.code == cli::ExitCode::Ok);
    CHECK(r.out.find("ok: ") != std::string::npos);
    CHECK(r.out.find("2 nodes") != std::string::npos);
    CHECK(r.out.find("1 links") != std::string::npos);
    CHECK(r.out.find("1 scenarios") != std::string::npos);
    CHECK(r.out.find("0 errors") != std::string::npos);
}

TEST_CASE("verify reports an unregistered process model with its path") {
    TempDir tmp("verify_proc");
    auto m = chain_model();
    for (auto& nm : m.node_models)
        for (auto& mod : nm.modules)
            if (mod.process_model == "builtin.sink") mod.process_model = "ethernet.mac";
    for (auto& pm : m.process_models)
        if (pm.name == "builtin.sink") pm.name = "ethernet.mac";
    const auto nlm = write_model(m, tmp / "chain.nlm");

    const auto r = run_cli({"verify", nlm});
    CHECK(r.code == cli::ExitCode::BadModel);
    CHECK(r.out.find("error: node_models[1].modules[0].process_model") != std::string::npos);
    CHECK(r.out.find("'ethernet.mac' is not registered") != std::string::npos);
    CHECK(r.out.find("invalid: ") != std::string::npos);

    const auto j = run_cli({"verify", nlm, "--format", "json"});
    CHECK(j.code == cli::ExitCode::BadModel);
    CHECK(j.out.find("\"valid\": false") != std::string::npos);
    CHECK(j.out.find("\"path\": \"node_models[1].modules[0].process_model\"") != std::string::npos);
    CHECK(j.out.find("\"errors\": 1") != std::string::npos);

    const auto c = run_cli({"verify", nlm, "--format", "csv"});
    CHECK(c.out.starts_with("severity,path,message\n"));
    CHECK(c.out.find("error,node_models[1].modules[0].process_model,") != std::string::npos);
}

TEST_CASE("verify warns about a model with no scenario and --strict makes it fatal") {
    TempDir tmp("verify_warn");
    auto m = chain_model();
    m.scenarios.clear();
    const auto nlm = write_model(m, tmp / "chain.nlm");
    const auto r = run_cli({"verify", nlm});
    CAPTURE(r.out);
    CHECK(r.code == cli::ExitCode::Ok);
    CHECK(r.out.find("warning: scenarios: the model has no scenario") != std::string::npos);
    CHECK(r.out.find("0 errors, 1 warnings") != std::string::npos);
    CHECK(run_cli({"verify", nlm, "--strict"}).code == cli::ExitCode::BadModel);
    // The format itself refuses a scenario without a duration, so a loaded model never has one.
    auto zero = chain_model();
    zero.scenarios.front().duration = SimTime{};
    const auto bad = write_model(zero, tmp / "zero.nlm");
    CHECK(read_bytes(bad).empty());  // the canonical writer validates and refuses to write it
}

TEST_CASE("verify reports a load failure with the model's own message") {
    TempDir tmp("verify_bad");
    const auto path = (tmp / "broken.nlm").string();
    {
        std::ofstream f(path, std::ios::binary);
        f << "NLM1garbage";
    }
    const auto r = run_cli({"verify", path});
    CHECK(r.code == cli::ExitCode::BadModel);
    CHECK(r.out.starts_with("error: "));
    const auto j = run_cli({"verify", path, "--format", "json"});
    CHECK(j.out.find("\"valid\": false") != std::string::npos);
    CHECK(run_cli({"verify"}).code == cli::ExitCode::Usage);
}

TEST_CASE("verify also works on a JSON model and reports validator paths") {
    TempDir tmp("verify_json");
    auto m = chain_model();
    m.nodes.front().node_model = "no_such_node_model";
    const auto path = (tmp / "chain.json").string();
    write_model(m, path);
    const auto r = run_cli({"verify", path});
    CHECK(r.code == cli::ExitCode::BadModel);
    // The model validator refuses it before the registry checks run, with its own path.
    CHECK(r.out.find("nodes[0]") != std::string::npos);
}
