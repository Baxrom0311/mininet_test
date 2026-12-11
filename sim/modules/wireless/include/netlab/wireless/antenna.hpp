#pragma once
// Antenna patterns as data: a gain table over (azimuth, elevation), looked up by the `tagain`
// and `ragain` stages of the radio pipeline. The reference keeps patterns in a separate model
// file and the gain stages read them through a table lookup; netmodel's default radio pipeline
// left both gain stages at a flat 0 dB and recorded that as a limitation. This fills the gap
// without touching netmodel: the stage is replaceable, so the wireless pipeline installs a
// pattern-aware pair of gain stages instead.
//
// Pointing is deliberately simple and is the module's own choice, not the reference's: every
// antenna has a boresight given as (azimuth, elevation) in degrees, and the gain looked up is
// the gain at the *relative* direction from the boresight to the far end of the link.
#include <expected>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/netmodel/geometry.hpp"

namespace netlab::wireless {

using netmodel::Position;

// One sample of a pattern: gain in dB at a direction in degrees. `azimuth` is measured in the
// x-y plane from the +x axis, counter-clockwise, in [-180, 180]; `elevation` from the x-y plane
// towards +altitude, in [-90, 90].
struct PatternPoint {
    double azimuth_deg = 0.0;
    double elevation_deg = 0.0;
    double gain_db = 0.0;
    bool operator==(const PatternPoint&) const = default;
};

// A gain table. Lookup picks the sample nearest in angle (great-circle distance on the
// direction sphere), which keeps the result a pure function of the table and the direction and
// so independent of partitioning and thread count. An empty table is isotropic at 0 dB.
//
// Nearest-neighbour rather than interpolation is a deliberate choice: it is exactly
// reproducible, it cannot invent a gain the table does not contain, and ties are broken by
// table order, which is the order the caller declared. A pattern meant to be smooth should be
// declared densely.
class AntennaPattern {
public:
    AntennaPattern() = default;
    // `name` is informational. Azimuths must be in [-180, 180] and elevations in [-90, 90].
    static std::expected<AntennaPattern, std::string> from_points(std::string name,
                                                                  std::vector<PatternPoint> pts);
    // 0 dB in every direction (the pattern every 802.11 station in this module gets by default).
    static AntennaPattern isotropic();
    // Peak `peak_gain_db` on boresight falling to `peak_gain_db - 3` at +-(beamwidth/2) and to
    // `sidelobe_db` outside, sampled on a 5-degree azimuth grid at elevation 0 and on a
    // 15-degree elevation grid. A hook for directional work, not a reference behaviour.
    static AntennaPattern sector(double peak_gain_db, double beamwidth_deg, double sidelobe_db);

    const std::string& name() const { return name_; }
    const std::vector<PatternPoint>& points() const { return pts_; }
    bool isotropic_table() const { return pts_.empty(); }

    // Gain towards (azimuth, elevation), both in degrees, relative to the boresight.
    double gain_db(double azimuth_deg, double elevation_deg) const;

private:
    // The three trigonometric values of a tabulated direction. They are constants of the point,
    // so computing them once when the table is built instead of once per candidate per lookup
    // turns five transcendental calls per candidate into one. It is BIT-IDENTICAL, not an
    // approximation: `gain_db` evaluates the same expression on the same doubles, it just does
    // not recompute `sin`, `cos` and the degree-to-radian conversion of a fixed table entry on
    // every call. Measured in sim/docs/wireless.md section 11.
    struct PointTrig {
        double sin_el = 0.0, cos_el = 1.0, az_rad = 0.0;
    };
    static std::vector<PointTrig> precompute(const std::vector<PatternPoint>& pts);
    std::size_t nearest_slow(double azimuth_deg, double elevation_deg) const;

    std::string name_ = "isotropic";
    std::vector<PatternPoint> pts_;
    std::vector<PointTrig> trig_;  // same size and order as pts_
};

// Where an antenna points. `boresight_*` rotate the pattern; the default points along +x.
struct AntennaOrientation {
    double boresight_azimuth_deg = 0.0;
    double boresight_elevation_deg = 0.0;
};

// Direction from `from` to `to`, in degrees. Returns {0, 0} for coincident points.
struct Direction {
    double azimuth_deg = 0.0;
    double elevation_deg = 0.0;
};
Direction direction_between(const Position& from, const Position& to);

// The gain `pattern` oriented by `o` presents towards `to` when mounted at `from`.
double antenna_gain_db(const AntennaPattern& pattern, const AntennaOrientation& o,
                       const Position& from, const Position& to);

}  // namespace netlab::wireless
