// What the tests in this directory run against: a scratch directory, a results run directory
// written by the REAL results writer, and a model the REAL simulator can run.
//
// Nothing here is a mock. The results files are written by `results::RunWriter`, which is the
// class the simulator writes its results with, so the viewer is reading the same bytes it will
// read in the product; and the model is built with `model::ModelBuilder` and run by the `netlab`
// binary of this build. A mocked reader would test the mock.
#pragma once

#include <unistd.h>

#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <filesystem>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "netlab/model/io.hpp"
#include "netlab/model/model.hpp"
#include "netlab/results/writer.hpp"

namespace netlab::ui::run::test {

class TempDir {
public:
    explicit TempDir(const std::string& tag) {
        std::error_code ec;
        path_ = std::filesystem::temp_directory_path() /
                ("netlab_ui_run_" + tag + "_" + std::to_string(static_cast<long long>(::getpid())));
        std::filesystem::remove_all(path_, ec);
        std::filesystem::create_directories(path_, ec);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    const std::filesystem::path& path() const { return path_; }
    std::string file(const std::string& name) const { return (path_ / name).string(); }

private:
    std::filesystem::path path_;
};

// A run directory with one sample series in it, plus one scalar and one summary record, written
// by the results module's own writer.
inline void write_series_run(const std::filesystem::path& dir, const std::string& owner,
                             const std::string& name,
                             const std::vector<std::pair<std::int64_t, double>>& samples) {
    results::RunMeta meta;
    meta.run_id = 11;
    meta.seed = 7;
    meta.config_hash = 0x1234;
    auto writer = results::RunWriter::create(dir, meta);
    REQUIRE(writer.has_value());
    auto vec = writer->open_vector(owner, name);
    REQUIRE(vec.has_value());
    results::SampleStat stat;
    for (const auto& [t, v] : samples) {
        (*vec)->record(SimTime::from_ps(t), v);
        stat.add(v);
    }
    REQUIRE(writer->write_stat(owner, name, stat).has_value());
    REQUIRE(writer->write_scalar(owner, "events", 42.5).has_value());
    REQUIRE(writer->close().has_value());
}

// --- a model the simulator can run -----------------------------------------------------------
//
// The same shape as `sim/ui/core/tests/test_run_driver.cpp`'s: two stations and a simplex
// point-to-point link, built from the process models this build's CLI registers
// (`builtin.source`, `builtin.sink`). The statistic names are the ones those models register,
// which is what makes the scenario's statistic selection produce a series on disk.
inline model::AttrDef promoted_attr(std::string name, model::ValueKind kind, model::Value def) {
    model::AttrDef d = model::AttrDef::make(std::move(name), kind, std::move(def));
    d.promoted = true;
    return d;
}

inline model::NodeModel station(std::string name, std::string process_model) {
    model::NodeModel nm;
    nm.name = std::move(name);
    nm.attributes = {promoted_attr("priority", model::ValueKind::Int, model::Value::integer(1)),
                     promoted_attr("label", model::ValueKind::String, model::Value::string("x"))};
    nm.modules = {model::Module{"proc", model::ModuleKind::Processor, std::move(process_model), {}},
                  model::Module{"tx", model::ModuleKind::Transmitter, "", {}},
                  model::Module{"rx", model::ModuleKind::Receiver, "", {}}};
    nm.connections = {
        model::Connection{"proc_tx", model::ConnKind::Stream, "proc", 0, "tx", 0, "", ""},
        model::Connection{"rx_proc", model::ConnKind::Stream, "rx", 0, "proc", 0, "", ""}};
    return nm;
}

inline const char* kSinkThroughput = "Traffic Sink.Traffic Received (packets/sec)";
inline const char* kSinkDelay = "Traffic Sink.End-to-End Delay (seconds)";

// `with_scenario` false leaves the model without one, which is the state
// `frame::new_document()` starts in and the state the dialog has to cope with.
inline model::Model runnable_model(bool with_scenario = true, double duration_s = 0.2) {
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
    lm.attributes = {promoted_attr("simplex", model::ValueKind::Bool, model::Value::boolean(true)),
                     // A derived attribute and an unpromoted one, so that a test can check the
                     // dialog offers neither: `model::validate` refuses an override of either.
                     [] {
                         model::AttrDef d = model::AttrDef::make("utilisation", model::ValueKind::Double,
                                                                 model::Value::real(0.0));
                         d.derived = "load / rate";
                         return d;
                     }(),
                     model::AttrDef::make("internal", model::ValueKind::Int, model::Value::integer(0))};

    model::ModelBuilder b("ui_run_case");
    b.process_model(source);
    b.process_model(sink);
    b.node_model(station("source_station", "builtin.source"));
    b.node_model(station("sink_station", "builtin.sink"));
    b.link_model(lm);
    b.node("n0", "source_station");
    b.node("n1", "sink_station");
    b.link("l0", "demo_ptp", "n0", "n1");
    b.link_attr("l0", "simplex", model::Value::boolean(true));
    if (with_scenario) {
        model::Scenario sc;
        sc.name = "base";
        sc.seed = 7;
        sc.duration = SimTime::from_seconds(duration_s);
        model::StatSelection throughput;
        throughput.scope = "n1";
        throughput.name = kSinkThroughput;
        sc.statistics = {throughput};
        b.scenario(sc);
    }
    auto built = b.build();
    CHECKED_IF(!built.has_value()) { FAIL(built.error().message + " at " + built.error().path); }
    REQUIRE(built.has_value());
    return *built;
}

inline const char* simulator() { return NETLAB_UI_RUN_SIM_EXE; }

}  // namespace netlab::ui::run::test
