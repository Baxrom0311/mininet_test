#pragma once
#include <cstdint>
#include <string>

namespace netlab {

// Simulation time: signed 64-bit picoseconds (range ~ +-106 days).
// All kernel arithmetic is integral; doubles (seconds) exist only at the API edge.
class SimTime {
public:
    constexpr SimTime() = default;
    static constexpr SimTime from_ps(std::int64_t ps) { return SimTime{ps}; }
    static constexpr SimTime from_ns(std::int64_t ns) { return SimTime{ns * 1'000}; }
    static constexpr SimTime from_us(std::int64_t us) { return SimTime{us * 1'000'000}; }
    static constexpr SimTime from_ms(std::int64_t ms) { return SimTime{ms * 1'000'000'000}; }
    static SimTime from_seconds(double s);  // rounds to nearest ps
    static constexpr SimTime max() { return SimTime{INT64_MAX}; }

    constexpr std::int64_t ps() const { return ps_; }
    double seconds() const { return static_cast<double>(ps_) * 1e-12; }

    constexpr auto operator<=>(const SimTime&) const = default;
    constexpr SimTime operator+(SimTime o) const { return SimTime{ps_ + o.ps_}; }
    constexpr SimTime operator-(SimTime o) const { return SimTime{ps_ - o.ps_}; }

private:
    constexpr explicit SimTime(std::int64_t ps) : ps_(ps) {}
    std::int64_t ps_ = 0;
};

std::string to_string(SimTime t);

}  // namespace netlab
