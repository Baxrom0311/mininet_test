#include "netlab/netmodel/geometry.hpp"

#include <algorithm>
#include <cmath>

namespace netlab::netmodel {

double distance(const Position& a, const Position& b) noexcept {
    const double dx = a.x - b.x, dy = a.y - b.y, dz = a.altitude - b.altitude;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

std::expected<Trajectory, std::string> Trajectory::make(std::vector<Waypoint> points) {
    for (std::size_t i = 1; i < points.size(); ++i)
        if (!(points[i - 1].time < points[i].time))
            return std::unexpected("trajectory waypoint times must be strictly increasing");
    Trajectory t;
    t.points_ = std::move(points);
    return t;
}

Position Trajectory::at(SimTime t) const noexcept {
    if (points_.empty()) return {};
    if (t <= points_.front().time) return points_.front().pos;
    if (t >= points_.back().time) return points_.back().pos;
    // first waypoint with time > t
    auto it = std::upper_bound(points_.begin(), points_.end(), t,
                               [](SimTime v, const Waypoint& w) { return v < w.time; });
    const Waypoint& b = *it;
    const Waypoint& a = *(it - 1);
    const double span = static_cast<double>((b.time - a.time).ps());
    const double f = span > 0 ? static_cast<double>((t - a.time).ps()) / span : 0.0;
    return Position{a.pos.x + (b.pos.x - a.pos.x) * f, a.pos.y + (b.pos.y - a.pos.y) * f,
                    a.pos.altitude + (b.pos.altitude - a.pos.altitude) * f};
}

}  // namespace netlab::netmodel
