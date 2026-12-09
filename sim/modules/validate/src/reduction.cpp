#include "netlab/validate/reduction.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <string>

namespace netlab::validate {
namespace {

struct Name {
    Reduction r;
    std::string_view s;
};
// The spelling used in case definitions, reference files and reports.
constexpr std::array<Name, 9> kNames{{
    {Reduction::Mean, "mean"},
    {Reduction::TimeAverage, "time-average"},
    {Reduction::SumPerTime, "sum-per-time"},
    {Reduction::CountPerTime, "count-per-time"},
    {Reduction::Sum, "sum"},
    {Reduction::Count, "count"},
    {Reduction::Last, "last"},
    {Reduction::Min, "min"},
    {Reduction::Max, "max"},
}};

}  // namespace

const char* to_string(Errc c) {
    switch (c) {
        case Errc::InvalidArgument: return "invalid-argument";
        case Errc::NotFound: return "not-found";
        case Errc::Io: return "io";
        case Errc::Parse: return "parse";
        case Errc::Run: return "run";
        case Errc::Statistic: return "statistic";
        case Errc::Unavailable: return "unavailable";
    }
    return "unknown";
}

std::string Error::to_string() const {
    return std::string(netlab::validate::to_string(code)) + ": " + message;
}

std::string_view to_string(Reduction r) {
    for (const auto& n : kNames)
        if (n.r == r) return n.s;
    return "mean";
}

Result<Reduction> reduction_from_string(std::string_view s) {
    for (const auto& n : kNames)
        if (n.s == s) return n.r;
    return fail(Errc::InvalidArgument, "unknown reduction '" + std::string(s) + "'");
}

Result<double> reduce(Reduction r, const std::vector<Sample>& samples, const Window& w) {
    if (w.end < w.start) return fail(Errc::InvalidArgument, "measurement window ends before it starts");
    const double len = w.length_s();
    const bool needs_time = r == Reduction::SumPerTime || r == Reduction::CountPerTime || r == Reduction::TimeAverage;
    if (needs_time && !(len > 0))
        return fail(Errc::InvalidArgument, std::string(to_string(r)) + " needs a measurement window of positive length");

    // The series is sorted by time (every writer in this project appends in time order).
    const auto first = std::lower_bound(samples.begin(), samples.end(), w.start,
                                        [](const Sample& s, SimTime t) { return s.time < t; });
    const auto last = std::upper_bound(samples.begin(), samples.end(), w.end,
                                       [](SimTime t, const Sample& s) { return t < s.time; });
    const std::size_t n = static_cast<std::size_t>(last - first);

    switch (r) {
        case Reduction::Count:
            return static_cast<double>(n);
        case Reduction::CountPerTime:
            return static_cast<double>(n) / len;
        case Reduction::Sum:
        case Reduction::SumPerTime:
        case Reduction::Mean: {
            double sum = 0;
            for (auto it = first; it != last; ++it) sum += it->value;
            if (r == Reduction::Sum) return sum;
            if (r == Reduction::SumPerTime) return sum / len;
            if (n == 0) return fail(Errc::Statistic, "no sample inside the measurement window: mean undefined");
            return sum / static_cast<double>(n);
        }
        case Reduction::Min:
        case Reduction::Max: {
            if (n == 0) return fail(Errc::Statistic, "no sample inside the measurement window");
            double v = first->value;
            for (auto it = first; it != last; ++it) v = r == Reduction::Min ? std::min(v, it->value) : std::max(v, it->value);
            return v;
        }
        case Reduction::Last: {
            if (last == samples.begin()) return fail(Errc::Statistic, "no sample at or before the end of the window");
            return (last - 1)->value;
        }
        case Reduction::TimeAverage: {
            // Piecewise-constant signal. Its level at the window start is the value of the last
            // sample at or before the start, and 0 when there is none (the same convention the
            // netmodel statistics use: the signal is 0 until its first sample).
            if (last == samples.begin())
                return fail(Errc::Statistic, "no sample at or before the end of the window: time average undefined");
            double level = (first == samples.begin()) ? 0.0 : (first - 1)->value;
            double area = 0;
            SimTime t = w.start;
            for (auto it = first; it != last; ++it) {
                area += level * (it->time - t).seconds();
                level = it->value;
                t = it->time;
            }
            area += level * (w.end - t).seconds();
            return area / len;
        }
    }
    return fail(Errc::InvalidArgument, "unknown reduction");
}

std::string StatKey::to_string() const {
    return owner + "|" + name + "|" + std::string(netlab::validate::to_string(reduction));
}

bool StatKey::operator<(const StatKey& o) const {
    if (owner != o.owner) return owner < o.owner;
    if (name != o.name) return name < o.name;
    return reduction < o.reduction;
}

Result<StatKey> stat_key_from_string(std::string_view s) {
    const std::size_t a = s.find('|');
    if (a == std::string_view::npos) return fail(Errc::Parse, "statistic key needs 'owner|name|reduction': '" + std::string(s) + "'");
    const std::size_t b = s.find('|', a + 1);
    if (b == std::string_view::npos) return fail(Errc::Parse, "statistic key needs 'owner|name|reduction': '" + std::string(s) + "'");
    if (s.find('|', b + 1) != std::string_view::npos)
        return fail(Errc::Parse, "statistic key must not contain more than two '|': '" + std::string(s) + "'");
    auto red = reduction_from_string(s.substr(b + 1));
    if (!red) return std::unexpected(red.error());
    StatKey k;
    k.owner = std::string(s.substr(0, a));
    k.name = std::string(s.substr(a + 1, b - a - 1));
    k.reduction = *red;
    if (k.owner.empty() || k.name.empty()) return fail(Errc::Parse, "statistic key has an empty owner or name");
    return k;
}

}  // namespace netlab::validate
