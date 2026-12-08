#pragma once
// Positions, distances and segment-based trajectories (see sim/docs/netmodel.md section 8).
// All lengths are metres in one flat Cartesian frame; altitude is the third coordinate.
#include <expected>
#include <string>
#include <vector>

#include "netlab/core/time.hpp"

namespace netlab::netmodel {

struct Position {
    double x = 0.0;
    double y = 0.0;
    double altitude = 0.0;
    constexpr bool operator==(const Position&) const = default;
};

// Euclidean distance in metres.
double distance(const Position& a, const Position& b) noexcept;

// Speed used by point-to-point "distance based" delays (exact SI value).
inline constexpr double kSpeedOfLight = 299'792'458.0;
// Propagation speed of the default radio stages (the reference uses this rounded constant).
inline constexpr double kRadioPropagationSpeed = 3.0e8;

struct Waypoint {
    SimTime time;
    Position pos;
};

// Piecewise-linear, time-stamped path. Position is held constant before the first and after the
// last waypoint. Waypoint times must be strictly increasing.
class Trajectory {
public:
    Trajectory() = default;
    static std::expected<Trajectory, std::string> make(std::vector<Waypoint> points);

    bool empty() const noexcept { return points_.empty(); }
    const std::vector<Waypoint>& points() const noexcept { return points_; }
    Position at(SimTime t) const noexcept;

private:
    std::vector<Waypoint> points_;
};

}  // namespace netlab::netmodel
