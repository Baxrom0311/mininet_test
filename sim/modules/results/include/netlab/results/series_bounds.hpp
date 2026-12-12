#pragma once
// What a statistic's SERIES writes at the very start and the very end of a run, independent of
// the samples the model writes into it.
//
// MEASURED on the reference install (2026-12-12, series exports; see sim/docs/validation.md
// section 22): every statistic attached to an OBJECT - a module's local statistic, or a
// link/channel statistic the kernel maintains - opens with exactly one row at the run's start
// instant, carrying the value the statistic has at that instant or "no value" when it has none
// (the reference's converter prints the word `Undefined` for it). A GLOBAL statistic's series has
// no such row. Neither row is a sample: a reference vector of n real samples declares n+2 elements
// for an object-attached statistic (opening row + n samples + terminator) and n+1 for a global one,
// and a registered-but-never-written object statistic is a series of exactly one row.
//
// The opening row's value is decided by whether the statistic HAS a value with no event having
// happened yet, not by who owns it: an idle link has a defined throughput and utilization (0) and
// no defined queuing delay (`Undefined`), both measured on the same link in the same run. That
// distinction is what this struct carries, and the reason it is a value rather than a flag.
//
// `closing` is the mechanism for a row at the run's END instant. The measurement does NOT settle
// one for any statistic - in the reference install the only writers at that instant are the
// non-coax Ethernet MAC's two rate groups, which flush from their own model code - so it is OFF
// everywhere in this tree and exists so that the next thing measured there has a place to go.
#include <cmath>
#include <limits>

#include "netlab/core/time.hpp"

namespace netlab::results {

// "The statistic has no value at this instant". Written into a series as a quiet NaN, which every
// reader in this tree already treats as "not a sample" (the reference's export says `Undefined`
// and its parser counts those rows without reducing them).
inline constexpr double kNoValue = std::numeric_limits<double>::quiet_NaN();
inline bool is_no_value(double v) noexcept { return std::isnan(v); }

struct SeriesBounds {
    bool opening = false;             // one row at the run's start instant
    double opening_value = kNoValue;  // its value; kNoValue = the reference's `Undefined`
    bool closing = false;             // one row at the run's end instant (off everywhere: see above)
    double closing_value = kNoValue;

    // An object-attached statistic whose quantity has no value before anything has happened.
    static SeriesBounds attached_undefined() { return SeriesBounds{true, kNoValue, false, kNoValue}; }
    // An object-attached statistic whose quantity is defined and idle at the run's start.
    static SeriesBounds attached_value(double v) { return SeriesBounds{true, v, false, kNoValue}; }
    // A global statistic: no opening row (measured).
    static SeriesBounds global() { return SeriesBounds{}; }

    bool writes_anything() const { return opening || closing; }
};

// Emits one statistic's whole series: the opening row, then whatever `samples` records, then the
// closing row. `Recorder` is anything with `record(SimTime, double)` (results::VectorWriter), and
// `samples` is called exactly once between the two bounds.
//
// This is the ONE place either statistic system in this tree writes a bound row, so a module that
// registers a statistic cannot get the rule wrong by forgetting it: the rule lives in the
// registration, not in the writer.
template <class Recorder, class EmitSamples>
void write_series(Recorder& r, const SeriesBounds& b, SimTime run_start, SimTime run_end, EmitSamples&& samples) {
    if (b.opening) r.record(run_start, b.opening_value);
    samples();
    if (b.closing) r.record(run_end, b.closing_value);
}

}  // namespace netlab::results
