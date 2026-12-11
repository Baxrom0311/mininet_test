// A campus-sized document, a run directory with many statistics, and a clock - the three things
// a cost measurement of this editor needs.
//
// 2000 nodes and 4000 links is the size the review asked for and the size a campus model is: a
// building per subnet, a workstation per desk. Everything here is built with `model::ModelBuilder`
// and `results::RunWriter`, the same classes the rest of this directory's tests use, so what is
// measured is the real document and the real file format and not a stand-in for them.
#pragma once

#include <unistd.h>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "netlab/model/io.hpp"
#include "netlab/model/model.hpp"
#include "netlab/results/writer.hpp"
#include "run_fixture.hpp"

namespace netlab::ui::run::test {

// --- the clock --------------------------------------------------------------------------------

inline double ms_since(const std::chrono::steady_clock::time_point& t0) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

// The median of `runs` timings of `body`, in milliseconds. A median and not a mean: this machine
// carries other agents' builds, and one scheduling stall must not become the figure.
template <class F>
double median_ms(int runs, F body) {
    std::vector<double> taken;
    taken.reserve(static_cast<std::size_t>(runs));
    for (int i = 0; i < runs; ++i) {
        const auto t0 = std::chrono::steady_clock::now();
        body();
        taken.push_back(ms_since(t0));
    }
    std::sort(taken.begin(), taken.end());
    return taken[taken.size() / 2];
}

// Resident set size in KiB, from this process's own /proc entry. Used for the long-session
// measurement: what matters there is the DIFFERENCE across a hundred cycles, not the absolute.
inline std::size_t rss_kb() {
    std::FILE* f = std::fopen("/proc/self/statm", "r");
    if (f == nullptr) return 0;
    long long total = 0, resident = 0;
    const int read = std::fscanf(f, "%lld %lld", &total, &resident);
    std::fclose(f);
    if (read != 2) return 0;
    return static_cast<std::size_t>(resident) * 4u;  // pages of 4 KiB
}

// --- the document -----------------------------------------------------------------------------

// `nodes` nodes, `links` links, `stats` statistic selections and `overrides` overrides in one
// scenario. The node models are the same two stations the rest of this directory uses, so the
// schema is small; `schema_attrs` grows it, which is the dimension nobody expects to matter.
inline model::Model campus(int nodes, int links, int stats, int overrides, int schema_attrs = 0) {
    model::ProcessModel source;
    source.name = "builtin.source";
    source.attributes = {
        promoted_attr("start time", model::ValueKind::Double, model::Value::real(0.0)),
        promoted_attr("interarrival time", model::ValueKind::Double, model::Value::real(0.001)),
        promoted_attr("packet size", model::ValueKind::Int, model::Value::integer(1024)),
        promoted_attr("packet count", model::ValueKind::Int, model::Value::integer(0))};
    model::ProcessModel sink;
    sink.name = "builtin.sink";

    model::LinkModel lm;
    lm.name = "demo_ptp";
    lm.kind = model::LinkKind::PointToPoint;
    lm.rate_bps = 1e6;
    lm.delay = SimTime::from_ms(1);
    lm.attributes = {promoted_attr("simplex", model::ValueKind::Bool, model::Value::boolean(true))};

    model::NodeModel src = station("source_station", "builtin.source");
    model::NodeModel snk = station("sink_station", "builtin.sink");
    for (int i = 0; i < schema_attrs; ++i) {
        src.attributes.push_back(promoted_attr("tunable_" + std::to_string(i),
                                               model::ValueKind::Int, model::Value::integer(0)));
        snk.attributes.push_back(promoted_attr("tunable_" + std::to_string(i),
                                               model::ValueKind::Int, model::Value::integer(0)));
    }

    model::ModelBuilder b("campus");
    b.process_model(source);
    b.process_model(sink);
    b.node_model(src);
    b.node_model(snk);
    b.link_model(lm);
    model::Model& raw = b.raw();
    raw.nodes.reserve(static_cast<std::size_t>(nodes));
    for (int i = 0; i < nodes; ++i) {
        model::Node n;
        n.name = "n" + std::to_string(i);
        n.node_model = (i % 2) == 0 ? "source_station" : "sink_station";
        n.x = static_cast<double>(i % 50) * 40.0;
        n.y = static_cast<double>(i / 50) * 40.0;
        raw.nodes.push_back(std::move(n));
    }
    raw.links.reserve(static_cast<std::size_t>(links));
    for (int i = 0; i < links; ++i) {
        model::Link l;
        l.name = "l" + std::to_string(i);
        l.link_model = "demo_ptp";
        l.a = "n" + std::to_string(i % nodes);
        l.b = "n" + std::to_string((i + 1 + (i / nodes)) % nodes);
        raw.links.push_back(std::move(l));
    }
    model::Scenario sc;
    sc.name = "base";
    sc.seed = 7;
    sc.duration = SimTime::from_seconds(0.2);
    sc.statistics.reserve(static_cast<std::size_t>(stats));
    REQUIRE(nodes >= 2);
    for (int i = 0; i < stats; ++i) {
        model::StatSelection sel;
        if (i == 0) {
            // The one selection that really matches something: `n1` is a sink station and this
            // is a statistic `builtin.sink` registers, so a real run of this model writes a
            // series for it. The rest are selections of statistics nothing registers, which is
            // legal and is what a scenario looks like while it is being built.
            sel.scope = "n1";
            sel.name = kSinkThroughput;
        } else {
            sel.scope = "n" + std::to_string(i % nodes);
            sel.name = std::string(kSinkDelay) + " #" + std::to_string(i);
        }
        sel.mode = model::StatMode::Normal;
        sel.enabled = true;
        sc.statistics.push_back(std::move(sel));
    }
    // One override per node: an override's identity is the (object, attribute) pair and the
    // validator refuses a second of the same.
    REQUIRE(overrides <= nodes);
    sc.overrides.reserve(static_cast<std::size_t>(overrides));
    for (int i = 0; i < overrides; ++i) {
        model::Override o;
        o.target_kind = model::TargetKind::Node;
        o.target = "n" + std::to_string(i);
        o.attr = "priority";
        o.value = model::Value::integer(i + 1);
        sc.overrides.push_back(std::move(o));
    }
    raw.scenarios.push_back(std::move(sc));

    auto built = b.build();
    CHECKED_IF(!built.has_value()) { FAIL(built.error().message + " at " + built.error().path); }
    REQUIRE(built.has_value());
    return *built;
}

// --- a run directory with many statistics in it ------------------------------------------------

// `vectors` sample series of `samples_each` samples, written by the real writer. A run of a
// campus model records a series per statistic per module, so the number of them - not the length
// of one - is what the viewer's list has to carry.
inline void write_many_vectors(const std::filesystem::path& dir, int vectors, int samples_each) {
    results::RunMeta meta;
    meta.run_id = 7;
    meta.seed = 1;
    meta.config_hash = 0xabcd;
    auto writer = results::RunWriter::create(dir, meta);
    REQUIRE(writer.has_value());
    for (int v = 0; v < vectors; ++v) {
        const std::string owner = "n" + std::to_string(v) + ".proc";
        const std::string name = std::string(kSinkThroughput) + " #" + std::to_string(v);
        auto vec = writer->open_vector(owner, name);
        REQUIRE(vec.has_value());
        for (int i = 0; i < samples_each; ++i) {
            (*vec)->record(SimTime::from_ps(1000LL * (i + 1)), static_cast<double>(i % 7));
        }
    }
    REQUIRE(writer->close().has_value());
}

}  // namespace netlab::ui::run::test
