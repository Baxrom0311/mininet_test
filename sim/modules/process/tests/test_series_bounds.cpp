// What a process model's statistic writes at the very start of a run - the E-V8 family.
//
// MEASURED on the reference install (sim/docs/validation.md section 22; independently re-verified
// over the 840 vectors of every series export this project has staged): a statistic a MODEL writes
// opens its series with exactly one row at the run's start carrying no value - `Undefined` on the
// reference's side, a quiet NaN on ours - whatever quantity it measures, and whether or not the
// model ever writes to it. A GLOBAL statistic opens with nothing. In all 740 attached vectors of
// that scan the opening row is there and in all 100 global ones it is absent.
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "netlab/results/reader.hpp"
#include "testnet.hpp"

using namespace netlab;
using namespace netlab::process;
using namespace netlab::process::kp;
using namespace netlab::process::testing;

namespace {

struct Row {
    SimTime t;
    double v;
};

std::vector<Row> rows_of(const results::RunReader& r, const std::string& owner, const std::string& name) {
    auto v = r.open_vector(owner, name);
    REQUIRE(v.has_value());
    std::vector<Row> out;
    v->for_each([&](std::int64_t t_ps, double value) { out.push_back(Row{SimTime::from_ps(t_ps), value}); });
    return out;
}

struct TempRun {
    std::filesystem::path dir;
    explicit TempRun(const std::string& tag)
        : dir(std::filesystem::temp_directory_path() / (tag + "_" + std::to_string(::getpid()))) {
        std::filesystem::remove_all(dir);
    }
    ~TempRun() { std::filesystem::remove_all(dir); }
    TempRun(const TempRun&) = delete;
    TempRun& operator=(const TempRun&) = delete;
};

void write_run(const Network& net, const std::filesystem::path& dir) {
    auto w = results::RunWriter::create(dir, results::RunMeta{.run_id = 1, .seed = 1});
    REQUIRE(w);
    REQUIRE(net.write_results(*w));
    REQUIRE(w->close());
}

}  // namespace

TEST_CASE("a model's local statistic opens with a no-value row and a global one does not",
          "[stats][series_bounds]") {
    Network net({.seed = 1});
    auto h = add_scripted(net, "s");
    const ObjId m = add_proc(net, "n1", "a", "s");
    Stathandle local{}, global{}, never{}, dim{};
    h->on_init = [&](Process&) {
        local = *op_stat_reg("G.Local", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
        global = *op_stat_reg("G.Shared", OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL);
        never = *op_stat_reg("G.Never", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
        dim = *op_stat_reg("G.Dim", 3, OPC_STAT_LOCAL);
        (void)never;
        (void)op_stat_write(local, 1.0);
        (void)op_stat_write(global, 10.0);
        (void)op_stat_write(dim, 4.0);
    };
    REQUIRE(net.run_until(sec(1.0)));
    REQUIRE(m != kInvalidObjId);

    TempRun run("netlab_proc_bounds");
    write_run(net, run.dir);
    auto rr = results::RunReader::open(run.dir);
    REQUIRE(rr.has_value());

    const auto loc = rows_of(*rr, "n1.a", "G.Local");
    REQUIRE(loc.size() == 2);
    CHECK(loc[0].t == SimTime{});
    CHECK(std::isnan(loc[0].v));
    CHECK(loc[1].t == SimTime{});
    CHECK(loc[1].v == 1.0);

    // A dimensioned statistic is one statistic per index and each index is attached: one opening
    // row each.
    const auto d = rows_of(*rr, "n1.a", "G.Dim [3]");
    REQUIRE(d.size() == 2);
    CHECK(std::isnan(d[0].v));
    CHECK(d[1].v == 4.0);

    // Registered and never written: exactly the opening row. Three reference vectors of exactly
    // this shape were measured (a counter, a rate and a filtered-frame count).
    const auto nv = rows_of(*rr, "n1.a", "G.Never");
    REQUIRE(nv.size() == 1);
    CHECK(nv[0].t == SimTime{});
    CHECK(std::isnan(nv[0].v));

    // The global one carries its sample and nothing else.
    const auto g = rows_of(*rr, std::string(Network::kGlobalOwner), "G.Shared");
    REQUIRE(g.size() == 1);
    CHECK(g[0].v == 10.0);

    // The opening row is not a sample: the model cannot read it back, no statwire fires for it and
    // it is not in the module's own sample vector.
    const auto* rec = net.module(m)->find_stat("G.Never");
    REQUIRE(rec != nullptr);
    CHECK(rec->samples.empty());
    CHECK_FALSE(rec->written);
    const auto* samples = net.local_stat(m, "G.Local");
    REQUIRE(samples != nullptr);
    CHECK(samples->size() == 1);
}

TEST_CASE("the opening row does not depend on the thread count or the partitioning",
          "[stats][series_bounds][determinism]") {
    // A row written outside the event loop must still be bit-identical across partitionings, which
    // is the project's standing promise. Two modules on two nodes, so there is something to
    // partition, and the whole run directory is compared rather than the one row.
    auto series_of = [](std::uint32_t partitions, std::uint32_t threads, const std::string& tag) {
        Network net({.seed = 1, .partitions = partitions, .threads = threads});
        auto h = add_scripted(net, "s");
        (void)add_proc(net, "n1", "a", "s", 0);
        (void)add_proc(net, "n2", "a", "s", partitions > 1 ? 1 : 0);
        h->on_init = [](Process& p) {
            auto local = *op_stat_reg("G.Local", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
            (void)*op_stat_reg("G.Never", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
            auto global = *op_stat_reg("G.Shared", OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL);
            (void)op_stat_write(local, static_cast<double>(p.module().objid()));
            (void)op_stat_write(global, 1.0);
        };
        REQUIRE(net.run_until(sec(1.0)));
        TempRun run(tag);
        write_run(net, run.dir);
        auto rr = results::RunReader::open(run.dir);
        REQUIRE(rr.has_value());
        std::vector<std::string> out;
        for (const auto& v : rr->vectors()) {
            std::string line = v.owner + "|" + v.name;
            for (const Row& r : rows_of(*rr, v.owner, v.name))
                line += " " + std::to_string(r.t.ps()) + ":" +
                        (std::isnan(r.v) ? std::string("nan") : std::to_string(r.v));
            out.push_back(std::move(line));
        }
        return out;
    };
    const auto one = series_of(1, 1, "netlab_proc_bounds_p1t1");
    REQUIRE(one.size() == 5);  // 2 x (G.Local, G.Never) + 1 global
    CHECK(series_of(2, 1, "netlab_proc_bounds_p2t1") == one);
    CHECK(series_of(2, 2, "netlab_proc_bounds_p2t2") == one);
    CHECK(series_of(2, 4, "netlab_proc_bounds_p2t4") == one);
}
