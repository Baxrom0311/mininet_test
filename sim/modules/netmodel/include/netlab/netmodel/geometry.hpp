#pragma once
// Node positions and piecewise-linear timed trajectories. Units: metres, metres per second.
#include <expected>
#include <string>
#include <vector>

#include "netlab/core/time.hpp"

namespace netlab::netmodel {

inline constexpr double kSpeedOfLight = 299'792'458.0;  // m/s

struct Position {
    double x = 0.0;
    double y = 0.0;
    double altitude = 0.0;
    bool operator==(const Position&) const = default;
};

// Euclidean distance in metres (x, y, altitude).
double distance(const Position& a, const Position& b);

struct Waypoint {
    SimTime time;
    Position pos;
};

// The node starts at its initial position at time 0, moves linearly towards each waypoint in
// turn (reaching waypoint k exactly at waypoints[k].time) and stays at the last one afterwards.
class Trajectory {
public:
    Trajectory() = default;
    // Waypoint times must be strictly increasing and > 0.
    static std::expected<Trajectory, std::string> make(std::vector<Waypoint> wps);

    bool empty() const { return wps_.empty(); }
    const std::vector<Waypoint>& waypoints() const { return wps_; }
    Position at(SimTime t, const Position& initial) const;

private:
    std::vector<Waypoint> wps_;
};

}  // namespace netlab::netmodel
