#pragma once
// Per-module statistic buffers (vectors, scalars, log) merged deterministically at the end.
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/process/types.hpp"
#include "netlab/results/writer.hpp"

namespace netlab::process {

struct Sample {
    SimTime time;
    double value;
};

struct StatVector {
    std::string name;  // dimensioned: "name [index]"
    StatScope scope = StatScope::Local;
    std::string annotation;
    std::vector<Sample> samples;
};

struct ScalarRecord {
    std::string name;
    double value;
};

struct LogEntry {
    SimTime time;
    Objid module;
    std::string text;
};

// Merged results of a run.
struct RunResults {
    // owner = "node.module" for local, "" for global statistics.
    struct Vector {
        std::string owner, name;
        std::vector<Sample> samples;
    };
    std::vector<Vector> vectors;                // (owner, name) order
    std::vector<std::pair<std::string, double>> scalars;  // name order, then write order
    std::vector<LogEntry> log;                  // (time, module) order

    const Vector* find(std::string_view owner, std::string_view name) const;
    // Writes vectors (results::VectorWriter) and scalars (write_scalar). Owner "" => "global".
    results::Result<void> write(results::RunWriter& w) const;
};

}  // namespace netlab::process
