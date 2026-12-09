#pragma once
// Distribution attributes of the application layer: the `oms_dist` string grammar, the symbolic
// values the configuration objects use in place of a distribution, scaled loading and the
// positive / non-negative outcome loops (spec 6.4, 12).
#include <optional>
#include <string>
#include <string_view>

#include "netlab/process/types.hpp"
#include "netlab/rng/pdf_spec.hpp"

namespace netlab::apps {

// Symbols that stand for "there is no distribution"; what that means is defined per attribute
// (a profile `Duration` of `End of Simulation`, an application `Duration` of `End of Profile`,
// a `Start Time Offset` of `Never`, `Number of Repetitions` of `Unlimited`, a video stream
// interarrival of `None`/`No Stream`, an email receive interarrival of `None`).
enum class DistSymbol : std::uint8_t {
    None,                  // a real distribution is present
    Absent,                // "None" / "Unlimited" / "End of Profile" / "End of Simulation" / "No Stream"
    Never,                 // "Never"
};

// A distribution attribute: its text, the parsed distribution (when there is one) and a scaling
// factor that multiplies every outcome (`oms_dist_scaled_load_from_string (str, 1/factor)`).
class DistAttr {
public:
    DistAttr() = default;
    // Parses `text`. Unparsable text yields an absent distribution and sets `error`.
    static DistAttr load(std::string_view text, double outcome_scale = 1.0);
    // A distribution built numerically, with no string round trip: `op_dist_load (name, a, b)`.
    // `normal (mean, variance)` is OPNET's argument order, as the string grammar uses it.
    static DistAttr make(std::string_view name, double a, double b = 0, double outcome_scale = 1.0);
    static DistAttr make_normal(double mean, double variance) { return make("normal", mean, variance); }

    bool present() const { return dist_.has_value(); }
    DistSymbol symbol() const { return symbol_; }
    bool never() const { return symbol_ == DistSymbol::Never; }
    bool error() const { return error_; }
    const std::string& text() const { return text_; }
    double scale() const { return scale_; }
    const std::optional<rng::Distribution>& distribution() const { return dist_; }

    // One outcome, scaled. Requires a process context (it draws from the process RNG stream).
    process::KpResult<double> outcome() const;
    // Redraws until the outcome is > 0 resp. >= 0, at most `loop_limit()` times (the simulation
    // attribute `Distribution Outcome Loop Limit`, default 1024); then it gives up and returns
    // the last outcome after writing a log entry.
    process::KpResult<double> positive() const;
    process::KpResult<double> nonnegative() const;

    // Analytic mean of the scaled distribution (for tests and sanity checks).
    double mean() const;

private:
    std::optional<rng::Distribution> dist_;
    std::string text_;
    double scale_ = 1.0;
    DistSymbol symbol_ = DistSymbol::Absent;
    bool error_ = false;
};

// The simulation attribute `Distribution Outcome Loop Limit` (default 1024).
int dist_loop_limit();

// Simulation attributes `Traffic Scaling Mode` (0 = All Traffic, 1 = Background only) and
// `Traffic Scaling Factor` (default 1.0). Only mode 0 scales applications (spec 6.4).
double traffic_scaling_factor();

}  // namespace netlab::apps
