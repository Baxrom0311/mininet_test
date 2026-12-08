#include "netlab/netmodel/geometry.hpp"

#include <cmath>

namespace netlab::netmodel {

double distance(const Position& a, const Position& b) {
    const double dx = a.x - b.x, dy = a.y - b.y, dz = a.altitude - b.altitude;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

std::expected<Trajectory, std::string> Trajectory::make(std::vector<Waypoint> wps) {
    SimTime prev;
    for (std::size_t i = 0; i < wps.size(); ++i) {
        if (wps[i].time <= prev) return std::unexpected("trajectory times must be strictly increasing and > 0");
        if (!std::isfinite(wps[i].pos.x) || !std::isfinite(wps[i].pos.y) || !std::isfinite(wps[i].pos.altitude))
            return std::unexpected("trajectory positions must be finite");
        prev = wps[i].time;
    }
    Trajectory t;
    t.wps_ = std::move(wps);
    return t;
}

Position Trajectory::at(SimTime t, const Position& initial) const {
    if (wps_.empty() || t.ps() <= 0) return initial;
    Position from = initial;
    SimTime t_from;
    for (const auto& w : wps_) {
        if (t <= w.time) {
            const double span = static_cast<double>((w.time - t_from).ps());
            const double f = span > 0.0 ? static_cast<double>((t - t_from).ps()) / span : 1.0;
            return Position{from.x + (w.pos.x - from.x) * f, from.y + (w.pos.y - from.y) * f,
                            from.altitude + (w.pos.altitude - from.altitude) * f};
        }
        from = w.pos;
        t_from = w.time;
    }
    return wps_.back().pos;
}

}  // namespace netlab::netmodel
