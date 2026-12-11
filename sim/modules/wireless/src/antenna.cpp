#include "netlab/wireless/antenna.hpp"

#include <cmath>
#include <utility>

namespace netlab::wireless {
namespace {

constexpr double kPi = 3.14159265358979323846;

double to_rad(double deg) { return deg * kPi / 180.0; }
double to_deg(double rad) { return rad * 180.0 / kPi; }

// Angular distance between two directions on the sphere, in radians. Used only to order
// candidates, so the monotone cosine would do; acos keeps the comparison numerically clear.
double angular_distance(double az1, double el1, double az2, double el2) {
    const double a1 = to_rad(az1), e1 = to_rad(el1);
    const double a2 = to_rad(az2), e2 = to_rad(el2);
    double c = std::sin(e1) * std::sin(e2) + std::cos(e1) * std::cos(e2) * std::cos(a1 - a2);
    if (c > 1.0) c = 1.0;
    if (c < -1.0) c = -1.0;
    return std::acos(c);
}

// Fold an azimuth into [-180, 180]. `AntennaOrientation` is a plain struct that nothing
// validates, and the argument here is `direction - boresight`, so this has to cope with whatever
// a scenario put in the boresight. The subtract-in-a-loop version this replaces took about
// 2.8 million iterations for a boresight of 1e9 degrees and never terminated for 1e300 (measured:
// the review's test was killed after 25 s). `std::remainder` lands in [-180, 180] by definition;
// a non-finite boresight has no direction at all, so it is read as "on boresight" rather than
// propagating a NaN into the gain table lookup.
double wrap_azimuth(double deg) {
    if (!std::isfinite(deg)) return 0.0;
    return std::remainder(deg, 360.0);
}

}  // namespace

std::expected<AntennaPattern, std::string> AntennaPattern::from_points(std::string name,
                                                                      std::vector<PatternPoint> pts) {
    for (const auto& p : pts) {
        if (!(p.azimuth_deg >= -180.0 && p.azimuth_deg <= 180.0))
            return std::unexpected("antenna pattern azimuth out of [-180, 180]");
        if (!(p.elevation_deg >= -90.0 && p.elevation_deg <= 90.0))
            return std::unexpected("antenna pattern elevation out of [-90, 90]");
        if (!std::isfinite(p.gain_db)) return std::unexpected("antenna pattern gain is not finite");
    }
    AntennaPattern a;
    a.name_ = std::move(name);
    a.pts_ = std::move(pts);
    a.trig_ = precompute(a.pts_);
    return a;
}

std::vector<AntennaPattern::PointTrig> AntennaPattern::precompute(
    const std::vector<PatternPoint>& pts) {
    std::vector<PointTrig> out;
    out.reserve(pts.size());
    for (const PatternPoint& p : pts) {
        const double e = to_rad(p.elevation_deg);
        out.push_back(PointTrig{std::sin(e), std::cos(e), to_rad(p.azimuth_deg)});
    }
    return out;
}

AntennaPattern AntennaPattern::isotropic() { return AntennaPattern{}; }

AntennaPattern AntennaPattern::sector(double peak_gain_db, double beamwidth_deg, double sidelobe_db) {
    AntennaPattern a;
    a.name_ = "sector";
    const double half = beamwidth_deg / 2.0;
    for (int el = -90; el <= 90; el += 15) {
        for (int az = -180; az <= 180; az += 5) {
            const double offset = angular_distance(0.0, 0.0, static_cast<double>(az),
                                                   static_cast<double>(el));
            const double offset_deg = to_deg(offset);
            double g;
            if (half <= 0.0) {
                g = (offset_deg == 0.0) ? peak_gain_db : sidelobe_db;
            } else if (offset_deg <= half) {
                // -3 dB exactly at the half-beamwidth edge, quadratic in between.
                const double x = offset_deg / half;
                g = peak_gain_db - 3.0 * x * x;
            } else {
                g = sidelobe_db;
            }
            a.pts_.push_back(PatternPoint{static_cast<double>(az), static_cast<double>(el), g});
        }
    }
    a.trig_ = precompute(a.pts_);
    return a;
}

double AntennaPattern::gain_db(double azimuth_deg, double elevation_deg) const {
    if (pts_.empty()) return 0.0;
    if (trig_.size() != pts_.size())  // defensive: a pattern built without its cache
        return pts_[nearest_slow(wrap_azimuth(azimuth_deg), elevation_deg)].gain_db;
    const double a1 = to_rad(wrap_azimuth(azimuth_deg));
    const double e1 = to_rad(elevation_deg);
    const double sin_e1 = std::sin(e1), cos_e1 = std::cos(e1);
    // Exactly the expression `angular_distance` evaluates, with the table's own sines, cosines
    // and radians taken from the cache instead of recomputed: same operands, same order, same
    // bits. `acos` is kept so that the comparison - and therefore which point wins a near-tie,
    // which the class documents as "the order the caller declared" - is unchanged.
    const auto dist = [&](std::size_t i) {
        double c = sin_e1 * trig_[i].sin_el + cos_e1 * trig_[i].cos_el * std::cos(a1 - trig_[i].az_rad);
        if (c > 1.0) c = 1.0;
        if (c < -1.0) c = -1.0;
        return std::acos(c);
    };
    std::size_t best = 0;
    double best_d = dist(0);
    for (std::size_t i = 1; i < pts_.size(); ++i) {
        const double d = dist(i);
        if (d < best_d) {
            best_d = d;
            best = i;
        }
    }
    return pts_[best].gain_db;
}

std::size_t AntennaPattern::nearest_slow(double az, double elevation_deg) const {
    std::size_t best = 0;
    double best_d = angular_distance(az, elevation_deg, pts_[0].azimuth_deg, pts_[0].elevation_deg);
    for (std::size_t i = 1; i < pts_.size(); ++i) {
        const double d = angular_distance(az, elevation_deg, pts_[i].azimuth_deg, pts_[i].elevation_deg);
        if (d < best_d) {
            best_d = d;
            best = i;
        }
    }
    return best;
}

Direction direction_between(const Position& from, const Position& to) {
    const double dx = to.x - from.x;
    const double dy = to.y - from.y;
    const double dz = to.altitude - from.altitude;
    const double flat = std::sqrt(dx * dx + dy * dy);
    if (flat == 0.0 && dz == 0.0) return Direction{0.0, 0.0};
    Direction d;
    d.azimuth_deg = (flat == 0.0) ? 0.0 : to_deg(std::atan2(dy, dx));
    d.elevation_deg = to_deg(std::atan2(dz, flat));
    return d;
}

double antenna_gain_db(const AntennaPattern& pattern, const AntennaOrientation& o,
                       const Position& from, const Position& to) {
    if (pattern.isotropic_table()) return 0.0;
    const Direction d = direction_between(from, to);
    const double el = std::isfinite(o.boresight_elevation_deg)
                          ? d.elevation_deg - o.boresight_elevation_deg
                          : d.elevation_deg;
    return pattern.gain_db(wrap_azimuth(d.azimuth_deg - o.boresight_azimuth_deg), el);
}

}  // namespace netlab::wireless
