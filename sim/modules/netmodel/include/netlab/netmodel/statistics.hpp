#pragma once
// Statistic registry: (owner, name) entries with a current value and, when enabled, a sample vector.
// Samples are buffered per partition during a run and merged in (time, partition, sequence) order
// after every run_until, so results never depend on thread count. See sim/docs/netmodel.md section 7.
#include <cstdint>
#include <deque>
#include <limits>
#include <map>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/results/common.hpp"
#include "netlab/results/writer.hpp"

namespace netlab::netmodel {

using StatIndex = std::uint32_t;
inline constexpr StatIndex kNoStat = std::numeric_limits<StatIndex>::max();

struct StatSample {
    SimTime time;
    double value;
    constexpr bool operator==(const StatSample&) const = default;
};

class Statistics {
public:
    // Registers (owner, name) if new; returns its index. Registration order is deterministic.
    StatIndex add(std::string owner, std::string name);
    StatIndex find(std::string_view owner, std::string_view name) const noexcept;  // kNoStat if absent
    bool has(std::string_view owner, std::string_view name) const noexcept { return find(owner, name) != kNoStat; }

    // Sample recording is off by default (the current value is always maintained).
    void enable(std::string_view owner, std::string_view name, bool on = true);
    void enable_owner(std::string_view owner, bool on = true);  // every statistic of that owner
    void enable_all(bool on = true);
    bool enabled(StatIndex i) const noexcept { return entries_[i].enabled; }

    const std::string& owner(StatIndex i) const noexcept { return entries_[i].owner; }
    const std::string& name(StatIndex i) const noexcept { return entries_[i].name; }
    std::size_t size() const noexcept { return entries_.size(); }
    // Names of all statistics of an owner, in registration order.
    std::vector<std::string> names(std::string_view owner) const;
    std::vector<std::string> owners() const;

    // Initial value (before any update); statistics default to undefined (NaN).
    void set_initial(StatIndex i, double v) noexcept { entries_[i].current = v; }
    // NaN while undefined.
    double current(StatIndex i) const noexcept { return entries_[i].current; }
    double current(std::string_view owner, std::string_view name) const noexcept;
    const std::vector<StatSample>& samples(StatIndex i) const noexcept { return entries_[i].samples; }
    const std::vector<StatSample>& samples(std::string_view owner, std::string_view name) const;

    // Hot path, called from a partition's handler thread.
    void record(std::uint32_t partition, StatIndex i, SimTime t, double v);
    void set_partitions(std::uint32_t n);
    // Merge all partition buffers into the sample vectors (called by Network after run_until).
    void merge();

    // One vector per enabled statistic with samples, plus the final value of every defined
    // statistic as a scalar.
    results::Result<void> write_results(results::RunWriter& w) const;

private:
    struct Entry {
        std::string owner, name;
        double current = std::numeric_limits<double>::quiet_NaN();
        bool enabled = false;
        std::vector<StatSample> samples;
    };
    struct Buffered {
        SimTime time;
        std::uint64_t seq;
        std::uint32_t partition;
        StatIndex index;
        double value;
    };
    std::deque<Entry> entries_;          // stable references: add() may run concurrently with record()
    mutable std::shared_mutex mu_;       // unique: add(); shared: record()/find()
    std::map<std::pair<std::string, std::string>, StatIndex> index_;
    std::vector<std::vector<Buffered>> buffers_;  // per partition
    std::vector<std::uint64_t> seq_;              // per partition
    static const std::vector<StatSample> empty_;
};

}  // namespace netlab::netmodel
