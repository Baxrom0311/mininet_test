#pragma once
// Statistics owned by nodes/links: summaries always, sample series on request, written to a
// results::RunWriter after the run.
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/netmodel/common.hpp"
#include "netlab/results/series_bounds.hpp"
#include "netlab/results/stats.hpp"
#include "netlab/results/writer.hpp"

namespace netlab::netmodel {

enum class StatKind : std::uint8_t {
    Sample,       // mean / min / max / std of the recorded samples
    TimeAverage,  // piecewise-constant signal, time weighted
    SumPerTime,   // sum of samples divided by the run length (OPNET "sum/time")
};

std::string_view to_string(StatKind k);

// The opening row of a statistic the KERNEL maintains (a link direction's or a channel's), as
// opposed to one a model writes. Measured on the reference install: an idle link's `utilization`
// and `throughput` open with the value 0 and its `queuing delay (sec)` opens `Undefined`, in one
// run of one link - so what decides the value is whether the quantity has a value before anything
// has happened, and for these statistics the KIND already says so. A level (TimeAverage) and a
// rate accumulated over the run (SumPerTime) are defined and idle at the start; a per-observation
// value (Sample) is not defined until there is an observation.
results::SeriesBounds kernel_series_bounds(StatKind k);

class Statistic {
public:
    Statistic(std::string owner, std::string name, StatKind kind);

    const std::string& owner() const { return owner_; }
    const std::string& name() const { return name_; }
    StatKind kind() const { return kind_; }

    void record(SimTime t, double v);
    // Time-average statistics: the signal is 0 from `t` until the first sample (called at run start).
    void start(SimTime t);
    // Sample statistics only: fold the samples of `o` into this one (summary by Chan's parallel
    // combination, series merged by time with this statistic's samples first on ties). Used to
    // publish one OPNET-named statistic fed by two single-writer internal ones.
    void merge_from(const Statistic& o);
    std::uint64_t count() const { return samples_.count(); }
    const results::SampleStat& samples() const { return samples_; }
    const results::TimeAverage& time_average() const { return ta_; }
    double sum() const { return samples_.sum(); }
    // Scalar summary over [start, end]: mean (Sample), time average (TimeAverage) or sum/(end-start).
    double scalar(SimTime start, SimTime end) const;

    void enable_vector(bool on) { vector_ = on; }
    bool vector_enabled() const { return vector_; }
    const std::vector<std::pair<SimTime, double>>& series() const { return series_; }

    // What the SERIES writes at the run's start and end, which is not a sample and is therefore
    // not part of `samples()`, `count()` or the time average. Off by default: a statistic that
    // writes a bound row says so at REGISTRATION (see results/series_bounds.hpp), so a new module
    // cannot get the rule wrong by forgetting it in its writer.
    void set_bounds(const results::SeriesBounds& b) { bounds_ = b; }
    const results::SeriesBounds& bounds() const { return bounds_; }

private:
    std::string owner_, name_;
    StatKind kind_;
    results::SeriesBounds bounds_{};
    results::SampleStat samples_;
    results::TimeAverage ta_;
    bool ta_started_ = false;
    bool vector_ = false;
    std::vector<std::pair<SimTime, double>> series_;
};

// Registry of statistics with stable pointers. Not thread-safe: fill it before the run; during
// the run every Statistic is written by exactly one partition. add()/find() are O(log n).
class StatRegistry {
public:
    // Returns the existing statistic when (owner, name) is already registered.
    //
    // Every statistic in this registry belongs to a topology object - a link, a channel, or a
    // node's module - so a new one opens its series with one row at the run's start by default,
    // carrying "no value" (the conservative reading: a model has written nothing yet). A
    // kernel-maintained level or rate overrides that with `kernel_series_bounds`. There is no
    // global scope in this registry; the process module's statistics are where `global()` applies.
    Statistic& add(std::string owner, std::string name, StatKind kind);
    std::size_t size() const { return stats_.size(); }
    Statistic* find(std::string_view owner, std::string_view name);
    const Statistic* find(std::string_view owner, std::string_view name) const;
    const std::vector<std::unique_ptr<Statistic>>& all() const { return stats_; }
    std::vector<std::string> names() const;  // "owner|name", registration order

    // Keep the sample series of every statistic whose owner and name match (`*` = any; an owner
    // pattern also matches owners starting with "<pattern>.", so a node name selects its modules).
    std::size_t enable_vectors(std::string_view owner_pattern, std::string_view name_pattern, bool on = true);

    // Scalars for every statistic, vectors for the enabled ones.
    Result<void> write(results::RunWriter& w, SimTime start, SimTime end) const;

private:
    std::vector<std::unique_ptr<Statistic>> stats_;
    // (owner, name) -> index into stats_; the views point into the owned Statistic strings.
    std::map<std::pair<std::string_view, std::string_view>, std::size_t> index_;
};

}  // namespace netlab::netmodel
