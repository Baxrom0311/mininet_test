#include "netlab/apps/dist.hpp"

#include <cmath>

#include "netlab/process/kp.hpp"

namespace netlab::apps {
namespace kp = netlab::process::kp;
using netlab::process::KpError;
using netlab::process::KpResult;
using netlab::process::kp_fail;

namespace {
std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    return s;
}
bool absent_symbol(std::string_view s) {
    return s.empty() || s == "None" || s == "Unlimited" || s == "End of Profile" || s == "End of Simulation" ||
           s == "No Stream" || s == "constant (No Stream)" || s == "Not Used" || s == "Not Applicable";
}
}  // namespace

DistAttr DistAttr::load(std::string_view text, double outcome_scale) {
    DistAttr d;
    const std::string_view s = trim(text);
    d.text_ = std::string(s);
    d.scale_ = outcome_scale;
    if (s == "Never") {
        d.symbol_ = DistSymbol::Never;
        return d;
    }
    if (absent_symbol(s)) {
        d.symbol_ = DistSymbol::Absent;
        return d;
    }
    // The symbolic durations are encoded as negative constants (spec 8, 12.2).
    std::string_view spec = s;
    std::string owned;
    if (s == "End of Last Application") {
        owned = "constant (-100)";
        spec = owned;
    } else if (s == "End of Last Task") {
        owned = "constant (-1000)";
        spec = owned;
    } else if (s == "No Offset") {
        owned = "constant (0)";
        spec = owned;
    }
    auto loaded = kp::op_dist_load_from_string(spec);
    if (!loaded) {
        d.symbol_ = DistSymbol::Absent;
        d.error_ = true;
        return d;
    }
    d.dist_ = std::move(*loaded);
    d.symbol_ = DistSymbol::None;
    return d;
}

DistAttr DistAttr::make(std::string_view name, double a, double b, double outcome_scale) {
    DistAttr d;
    d.scale_ = outcome_scale;
    auto loaded = kp::op_dist_load(name, a, b);
    if (!loaded) {
        d.symbol_ = DistSymbol::Absent;
        d.error_ = true;
        return d;
    }
    d.dist_ = std::move(*loaded);
    d.symbol_ = DistSymbol::None;
    d.text_ = std::string(name);
    return d;
}

KpResult<double> DistAttr::outcome() const {
    if (!dist_) return kp_fail(KpError::NotFound);
    auto v = kp::op_dist_outcome(*dist_);
    if (!v) return kp_fail(v.error());
    return *v * scale_;
}

int dist_loop_limit() {
    if (auto v = kp::op_ima_sim_attr_get_dbl("Distribution Outcome Loop Limit"); v && *v >= 1)
        return static_cast<int>(*v);
    return 1024;
}

double traffic_scaling_factor() {
    double mode = 0;
    if (auto v = kp::op_ima_sim_attr_get_dbl("Traffic Scaling Mode"); v) mode = *v;
    if (mode != 0) return 1.0;  // Background Traffic only: applications are not scaled
    if (auto v = kp::op_ima_sim_attr_get_dbl("Traffic Scaling Factor"); v && *v > 0) return *v;
    return 1.0;
}

KpResult<double> DistAttr::positive() const {
    if (!dist_) return kp_fail(KpError::NotFound);
    const int limit = dist_loop_limit();
    double v = 0;
    for (int i = 0; i < limit; ++i) {
        auto o = outcome();
        if (!o) return kp_fail(o.error());
        v = *o;
        if (v > 0) return v;
    }
    (void)kp::op_sim_error(process::SimErrorKind::Warning,
                           "distribution outcome loop limit reached for a positive outcome", text_);
    return v;
}

KpResult<double> DistAttr::nonnegative() const {
    if (!dist_) return kp_fail(KpError::NotFound);
    const int limit = dist_loop_limit();
    double v = 0;
    for (int i = 0; i < limit; ++i) {
        auto o = outcome();
        if (!o) return kp_fail(o.error());
        v = *o;
        if (v >= 0) return v;
    }
    (void)kp::op_sim_error(process::SimErrorKind::Warning,
                           "distribution outcome loop limit reached for a non-negative outcome", text_);
    return v;
}

double DistAttr::mean() const { return dist_ ? dist_->mean() * scale_ : 0.0; }

}  // namespace netlab::apps
