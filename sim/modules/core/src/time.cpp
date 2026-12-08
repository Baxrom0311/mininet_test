#include "netlab/core/time.hpp"

#include <cmath>
#include <format>

namespace netlab {

SimTime SimTime::from_seconds(double s) {
    return SimTime{static_cast<std::int64_t>(std::llround(s * 1e12))};
}

std::string to_string(SimTime t) { return std::format("{:.12f}s", t.seconds()); }

}  // namespace netlab
