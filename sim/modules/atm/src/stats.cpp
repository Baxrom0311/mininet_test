#include "netlab/atm/stats.hpp"

#include <format>

namespace netlab::atm {

double ClrCounters::ratio(ServiceCategory c) const {
    const std::size_t i = static_cast<std::size_t>(c);
    if (offered_[i] == 0) return 0.0;
    return static_cast<double>(disc_[i]) / static_cast<double>(offered_[i]);
}

std::uint64_t ClrCounters::total_offered() const {
    std::uint64_t t = 0;
    for (std::uint64_t v : offered_) t += v;
    return t;
}

std::uint64_t ClrCounters::total_discarded() const {
    std::uint64_t t = 0;
    for (std::uint64_t v : disc_) t += v;
    return t;
}

void DelayAccumulator::add(double seconds) {
    ++n_;
    sum_ += seconds;
    sq_ += seconds * seconds;
    last_ = seconds;
}

double DelayAccumulator::variation() const {
    // The variance, not its square root: see the comment on the class.
    if (n_ == 0) return 0.0;
    const double n = static_cast<double>(n_);
    const double m = sum_ / n;
    const double var = sq_ / n - m * m;
    return var > 0.0 ? var : 0.0;
}

std::string vc_annotation(std::string_view kind, ServiceCategory c, std::uint32_t vpi, std::uint32_t vci,
                          std::int32_t conn_ref, std::string_view endpoints) {
    return std::format("{} {} VPI {} VCI {} conn {} : {}", kind, stat_tag(c), vpi, vci, conn_ref, endpoints);
}

}  // namespace netlab::atm
