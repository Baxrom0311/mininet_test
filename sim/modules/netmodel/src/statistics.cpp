#include "netlab/netmodel/statistics.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace netlab::netmodel {

std::string_view to_string(StatKind k) {
    switch (k) {
        case StatKind::Sample: return "sample";
        case StatKind::TimeAverage: return "time_average";
        case StatKind::SumPerTime: return "sum_per_time";
    }
    return "?";
}

results::SeriesBounds kernel_series_bounds(StatKind k) {
    switch (k) {
        case StatKind::TimeAverage:
        case StatKind::SumPerTime: return results::SeriesBounds::attached_value(0.0);
        case StatKind::Sample: return results::SeriesBounds::attached_undefined();
    }
    return results::SeriesBounds::attached_undefined();
}

Statistic::Statistic(std::string owner, std::string name, StatKind kind)
    : owner_(std::move(owner)), name_(std::move(name)), kind_(kind) {}

void Statistic::record(SimTime t, double v) {
    samples_.add(v);
    if (kind_ == StatKind::TimeAverage) {
        if (!ta_started_) {
            ta_.start_at(t, v);
            ta_started_ = true;
        } else {
            ta_.update(t, v);
        }
    }
    if (vector_) series_.emplace_back(t, v);
}

void Statistic::start(SimTime t) {
    if (kind_ == StatKind::TimeAverage && !ta_started_) {
        ta_.start_at(t, 0.0);
        ta_started_ = true;
    }
}

void Statistic::merge_from(const Statistic& o) {
    samples_.merge(o.samples_);
    if (!vector_ || o.series_.empty()) return;
    std::vector<std::pair<SimTime, double>> merged;
    merged.reserve(series_.size() + o.series_.size());
    std::merge(series_.begin(), series_.end(), o.series_.begin(), o.series_.end(), std::back_inserter(merged),
               [](const auto& x, const auto& y) { return x.first < y.first; });
    series_ = std::move(merged);
}

double Statistic::scalar(SimTime start, SimTime end) const {
    switch (kind_) {
        case StatKind::Sample: return samples_.mean();
        case StatKind::TimeAverage:
            if (!ta_started_) return std::numeric_limits<double>::quiet_NaN();
            return ta_.average(end);
        case StatKind::SumPerTime: {
            const double dur = static_cast<double>((end - start).ps()) * 1e-12;
            return dur > 0.0 ? samples_.sum() / dur : std::numeric_limits<double>::quiet_NaN();
        }
    }
    return std::numeric_limits<double>::quiet_NaN();
}

Statistic& StatRegistry::add(std::string owner, std::string name, StatKind kind) {
    if (auto* s = find(owner, name)) return *s;
    stats_.push_back(std::make_unique<Statistic>(std::move(owner), std::move(name), kind));
    stats_.back()->set_bounds(results::SeriesBounds::attached_undefined());
    const Statistic& s = *stats_.back();
    index_.emplace(std::pair<std::string_view, std::string_view>{s.owner(), s.name()}, stats_.size() - 1);
    return *stats_.back();
}

Statistic* StatRegistry::find(std::string_view owner, std::string_view name) {
    auto it = index_.find(std::pair{owner, name});
    return it == index_.end() ? nullptr : stats_[it->second].get();
}

const Statistic* StatRegistry::find(std::string_view owner, std::string_view name) const {
    auto it = index_.find(std::pair{owner, name});
    return it == index_.end() ? nullptr : stats_[it->second].get();
}

std::vector<std::string> StatRegistry::names() const {
    std::vector<std::string> out;
    out.reserve(stats_.size());
    for (const auto& s : stats_) out.push_back(s->owner() + "|" + s->name());
    return out;
}

std::size_t StatRegistry::enable_vectors(std::string_view owner_pattern, std::string_view name_pattern, bool on) {
    std::size_t n = 0;
    for (auto& s : stats_) {
        const bool o = owner_pattern == "*" || s->owner() == owner_pattern ||
                       (s->owner().size() > owner_pattern.size() && s->owner().starts_with(owner_pattern) &&
                        s->owner()[owner_pattern.size()] == '.');
        const bool m = name_pattern == "*" || s->name() == name_pattern;
        if (o && m) {
            s->enable_vector(on);
            ++n;
        }
    }
    return n;
}

Result<void> StatRegistry::write(results::RunWriter& w, SimTime start, SimTime end) const {
    for (const auto& s : stats_) {
        // A statistic nothing ever wrote gets no scalar: the reference's own summary export of one
        // prints every numeric column, element count included, EMPTY. Its series still exists,
        // because the opening row is written whether or not the writer ever writes again - a
        // registered-but-never-written object statistic is a series of exactly that one row.
        if (s->count() != 0) {
            results::Result<void> r;
            switch (s->kind()) {
                case StatKind::Sample: r = w.write_stat(s->owner(), s->name(), s->samples()); break;
                default: r = w.write_scalar(s->owner(), s->name(), s->scalar(start, end)); break;
            }
            if (!r) return fail(Errc::Results, "scalar '" + s->owner() + "|" + s->name() + "': " + r.error().message);
        }
        if (!s->vector_enabled() || (s->count() == 0 && !s->bounds().writes_anything())) continue;
        auto v = w.open_vector(s->owner(), s->name());
        if (!v) return fail(Errc::Results, "vector '" + s->owner() + "|" + s->name() + "': " + v.error().message);
        results::write_series(**v, s->bounds(), start, end,
                              [&] { for (const auto& [t, val] : s->series()) (*v)->record(t, val); });
    }
    return {};
}

}  // namespace netlab::netmodel
