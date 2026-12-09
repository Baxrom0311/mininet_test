// `netlab info`: the listing of what this build can simulate.
#include <catch2/catch_test_macros.hpp>

#include <string>

#include "helpers.hpp"

using namespace netlab;
using namespace netlab::cli::test;

TEST_CASE("info lists every kind by default") {
    const auto r = run_cli({"info"});
    CAPTURE(r.err);
    REQUIRE(r.code == cli::ExitCode::Ok);
    CHECK(r.err.empty());
    for (const char* section :
         {"process_models:", "node_models:", "link_models:", "statistics:", "distributions:"})
        CHECK(r.out.find(section) != std::string::npos);
    CHECK(r.out.find("builtin.source") != std::string::npos);
    CHECK(r.out.find("exponential(mean)") != std::string::npos);
    CHECK(r.out.find("problem:") == std::string::npos);
}

// The distribution listing carries a fourth column naming the reference tool's parameter order
// where it differs from ours (see sim/docs/cli.md); it is the only on-the-spot warning a user
// gets before pasting an OPNET parameter order into a netlab model.
TEST_CASE("the distribution listing names the reference tool's divergent parameter orders") {
    const auto text = run_cli({"info", "--what", "distributions"});
    REQUIRE(text.code == cli::ExitCode::Ok);
    CHECK(text.out.find("opnet") != std::string::npos);
    CHECK(text.out.find("op_dist_load order: (scale, shape)") != std::string::npos);
    CHECK(text.out.find(" \n") == std::string::npos);  // no trailing spaces in the padded table
    const auto json = run_cli({"info", "--what", "distributions", "--format", "json"});
    REQUIRE(json.code == cli::ExitCode::Ok);
    CHECK(json.out.find("\"opnet\": \"op_dist_load takes (mean, variance)\"") != std::string::npos);
    const auto csv = run_cli({"info", "--what", "distributions", "--format", "csv"});
    REQUIRE(csv.code == cli::ExitCode::Ok);
    CHECK(csv.out.starts_with("section,name,signature,description,opnet\n"));
}

TEST_CASE("--what narrows the listing and drops the headings") {
    const auto r = run_cli({"info", "--what", "distributions"});
    REQUIRE(r.code == cli::ExitCode::Ok);
    CHECK(r.out.find("distributions:") == std::string::npos);
    CHECK(r.out.starts_with("name"));
    CHECK(r.out.find("builtin.source") == std::string::npos);
    for (const char* what : {"processes", "nodes", "links", "statistics", "all"})
        CHECK(run_cli({"info", "--what", what}).code == cli::ExitCode::Ok);
    const auto bad = run_cli({"info", "--what", "nonsense"});
    CHECK(bad.code == cli::ExitCode::Usage);
    CHECK(bad.err.find("--what must be one of") != std::string::npos);
}

TEST_CASE("listings are stable and sorted") {
    const auto a = run_cli({"info"});
    const auto b = run_cli({"info"});
    CHECK(a.out == b.out);
    const auto csv = run_cli({"info", "--what", "processes", "--format", "csv"});
    REQUIRE(csv.code == cli::ExitCode::Ok);
    CHECK(csv.out.starts_with("section,name,provider,runnable,attributes,statistics,description\n"));
    // Sorted by name: builtin.forwarder < builtin.sink < builtin.source < demo.counter.
    const auto fwd = csv.out.find("builtin.forwarder");
    const auto sink = csv.out.find("builtin.sink");
    const auto src = csv.out.find("builtin.source");
    const auto demo = csv.out.find("demo.counter");
    CHECK(fwd < sink);
    CHECK(sink < src);
    CHECK(src < demo);
}

TEST_CASE("the json listing has one array per kind") {
    const auto r = run_cli({"info", "--format", "json"});
    REQUIRE(r.code == cli::ExitCode::Ok);
    CHECK(r.out.starts_with("{\n"));
    for (const char* key : {"\"process_models\": [", "\"node_models\": [", "\"link_models\": [",
                            "\"statistics\": [", "\"distributions\": [", "\"problems\": ["})
        CHECK(r.out.find(key) != std::string::npos);
    CHECK(r.out.find("\"provider\": \"cli-demo-plugin\"") != std::string::npos);
}

TEST_CASE("--fsm prints the FSM table of a process model") {
    const auto r = run_cli({"info", "--fsm", "demo.counter"});
    REQUIRE(r.code == cli::ExitCode::Ok);
    CHECK(r.out.find("\"model\":\"demo.counter\"") != std::string::npos);
    const auto missing = run_cli({"info", "--fsm", "nope"});
    CHECK(missing.code == cli::ExitCode::BadModel);
    CHECK(missing.err.find("no process model 'nope'") != std::string::npos);
    // A model without an FSM table says so instead of printing nothing.
    const auto none = run_cli({"info", "--fsm", "builtin.sink"});
    CHECK(none.code == cli::ExitCode::BadModel);
    CHECK(none.err.find("has no FSM table") != std::string::npos);
}

TEST_CASE("info rejects stray arguments and bad formats") {
    CHECK(run_cli({"info", "extra"}).code == cli::ExitCode::Usage);
    CHECK(run_cli({"info", "--format", "yaml"}).code == cli::ExitCode::Usage);
    const auto help = run_cli({"info", "--help"});
    CHECK(help.code == cli::ExitCode::Ok);
    CHECK(help.out.find("usage: netlab info") != std::string::npos);
}

TEST_CASE("a registry with problems reports them in the listing") {
    cli::Registry reg;
    cli::register_builtins(reg);
    cli::register_builtins(reg);  // every name a second time
    REQUIRE_FALSE(reg.problems().empty());
    const auto r = run_cli({"info", "--what", "processes"}, reg);
    REQUIRE(r.code == cli::ExitCode::Ok);
    CHECK(r.out.find("problem: process model 'builtin.source' registered twice") != std::string::npos);
    const auto j = run_cli({"info", "--format", "json"}, reg);
    CHECK(j.out.find("registered twice") != std::string::npos);
}
