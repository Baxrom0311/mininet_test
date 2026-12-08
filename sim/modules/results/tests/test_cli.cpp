#include <catch2/catch_test_macros.hpp>
#include <cstdio>
#include <string>

#include "netlab/results/writer.hpp"
#include "testutil.hpp"

using namespace netlab;
using namespace netlab::results;

namespace {
std::string run_cmd(const std::string& cmd, int* rc = nullptr) {
    std::string out;
    FILE* p = ::popen((cmd + " 2>&1").c_str(), "r");
    char buf[512];
    while (p && std::fgets(buf, sizeof buf, p)) out += buf;
    int st = p ? ::pclose(p) : -1;
    if (rc) *rc = st;
    return out;
}
bool has(const std::string& s, const std::string& sub) { return s.find(sub) != std::string::npos; }
}  // namespace

TEST_CASE("results_dump prints text and JSON") {
    TempDir td;
    for (int i = 0; i < 3; ++i) {
        auto w = RunWriter::create(td / ("r" + std::to_string(i)),
                                   RunMeta{.run_id = static_cast<std::uint64_t>(i), .seed = 7});
        (void)w->write_scalar("n\"q", "thr", 10.0 + i);
        auto v = w->open_vector("n", "q");
        for (int k = 0; k < 4; ++k) (*v)->record(SimTime::from_ms(k), k);
        (void)w->close();
    }
    std::string dump = RESULTS_DUMP_PATH;
    int rc = 0;
    auto txt = run_cmd(dump + " " + (td / "r0").string(), &rc);
    REQUIRE(rc == 0);
    REQUIRE(has(txt, "seed=7"));
    REQUIRE(has(txt, "thr"));
    REQUIRE(has(txt, "n=4"));

    auto js = run_cmd(dump + " --json --samples 2 " + (td / "r0").string(), &rc);
    REQUIRE(rc == 0);
    REQUIRE(has(js, "\"owner\":\"n\\\"q\""));
    REQUIRE(has(js, "\"count\":4"));
    REQUIRE(has(js, "\"samples\":[[0,0],[0.001,1]]"));

    auto agg = run_cmd(dump + " --json --aggregate " + (td / "r0").string() + " " + (td / "r1").string() + " " +
                           (td / "r2").string(),
                       &rc);
    REQUIRE(rc == 0);
    REQUIRE(has(agg, "\"mean\":11"));
    REQUIRE(has(agg, "\"n\":3"));

    run_cmd(dump + " " + (td / "missing").string(), &rc);
    REQUIRE(rc != 0);
}
