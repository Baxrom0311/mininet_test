#pragma once
// Rate enforcement on one PVC: CIR, Bc, Be, the measurement interval T = Bc/CIR.
//
// The reference does NOT run a token bucket here. It keeps one *bit usage counter* per PVC,
// adds the whole frame (overhead included) to it before deciding anything, and compares the
// counter against Bc and Bc+Be:
//
//     counter += frame bits
//     counter >  Bc + Be  ->  discard the frame
//     counter >  Bc       ->  forward it with DE set
//     otherwise           ->  forward it unchanged
//
// Three consequences of that shape, each of which a token bucket gets wrong and each of which
// is tested in tests/test_policing.cpp:
//
//  1. the comparisons are strict, so a frame that brings the counter to exactly Bc is not
//     tagged and one that brings it to exactly Bc + Be is not discarded;
//  2. a discarded frame's bits stay in the counter. Once an interval is over Bc + Be, every
//     later frame in that interval is discarded too, however small - the counter never comes
//     back down inside an interval;
//  3. the counter is reset to 0 at the start of every interval and starts at 0, so the first
//     interval of a run has the full Bc + Be allowance. In token-bucket language: the buckets
//     start full.
//
// The counter is reset by a timer on a fixed lattice `start + k*T` anchored at the instant the
// PVC's process started, not at the first frame. `Policer` is pure: no kernel, no clock of its
// own; the caller passes `now`. The access process drives it from a self interrupt at every T,
// and `offer()` also closes any interval the timer did not get to - which is what the
// reference's timer-efficiency mode does, and what makes the result independent of whether the
// timer fired (`efficient_intervals`).
#include <cstdint>

#include "netlab/core/time.hpp"

namespace netlab::framerelay {

// What the policer decided about one frame.
enum class PolicerVerdict : std::uint8_t {
    Conforming,  // inside Bc: forward unchanged
    Excess,      // inside Bc + Be: forward with DE set
    Discard,     // beyond Bc + Be: drop
};

// Subscription-time parameters of one direction of one PVC.
struct PvcRate {
    double cir_bps = 0;   // committed information rate, bits/s
    double bc_bits = 0;   // committed burst size, bits
    double be_bits = 0;   // excess burst size, bits
};

// How the reference treats a parameter set, read off its own classification (fact F4).
enum class RateMode : std::uint8_t {
    Policed,  // CIR > 0, Bc > 0, Be >= 0: the bit-usage-counter test above
    ZeroCir,  // CIR == 0: every frame is DE-tagged and nothing is ever discarded
    Invalid,  // anything else (a negative value, Bc == 0 with CIR > 0): coerced to ZeroCir
};

RateMode classify(const PvcRate& r);

// The measurement interval. Policed: Bc/CIR. ZeroCir with every parameter zero: the reference
// uses 1e100 s, i.e. "never"; we return SimTime::max(). ZeroCir with CIR == 0 but a non-zero
// burst: the reference's network-dependent default of 1 s.
SimTime measurement_interval(const PvcRate& r);

struct PolicerCounters {
    std::uint64_t frames_offered = 0;
    std::uint64_t frames_conforming = 0;  // forwarded without DE
    std::uint64_t frames_tagged = 0;      // forwarded with DE set by this policer
    std::uint64_t frames_discarded = 0;
    std::uint64_t bits_offered = 0;
    std::uint64_t bits_forwarded = 0;   // conforming + tagged
    std::uint64_t bits_discarded = 0;
    std::uint64_t intervals_closed = 0;  // how many measurement intervals ended
    // Intervals `offer()` had to close itself because no timer had run. Zero when the access
    // process is running its Tc timer; non-zero only in the efficiency mode.
    std::uint64_t efficient_intervals = 0;
};

class Policer {
public:
    Policer() = default;
    // `start` anchors the interval lattice: intervals are [start + k*T, start + (k+1)*T).
    Policer(PvcRate rate, SimTime start);

    const PvcRate& rate() const { return rate_; }
    RateMode mode() const { return mode_; }
    SimTime interval() const { return interval_; }
    SimTime start() const { return start_; }
    // Start of the interval `now` falls in, and the instant the next one begins.
    SimTime interval_start() const { return interval_start_; }
    SimTime next_interval_start() const;

    // Bits counted in the interval in progress.
    std::uint64_t bit_usage_counter() const { return counter_; }
    const PolicerCounters& counters() const { return c_; }

    // Decides one frame of `bits` bits offered at `now`, and counts it. Advances the interval
    // lattice first if `now` has left the interval in progress (counting those intervals in
    // `efficient_intervals`, because a running timer would have closed them).
    PolicerVerdict offer(SimTime now, std::uint64_t bits);

    // What `offer` would answer, without changing anything. Advances nothing.
    PolicerVerdict would_offer(SimTime now, std::uint64_t bits) const;

    // The Tc timer fired: the value the counter reached is returned (that is the sample the
    // reference writes to `Frame Relay PVC.Bit Usage Counter`) and the counter is reset.
    //
    // A frame offered at exactly a lattice boundary closes that interval through `offer`'s lazy
    // path before the Tc self-interrupt of the same instant is delivered (which of the two the
    // kernel delivers first depends on the module's object id, so both orders happen). When
    // that has happened this call reports the value the *closing* interval reached, leaves the
    // boundary frame's bits in the interval it belongs to, and does not move the lattice
    // forward a second time.
    std::uint64_t close_interval(SimTime now);

    // Bits that may still be sent in this interval before the first DE tag / the first discard.
    std::uint64_t bits_to_bc() const;
    std::uint64_t bits_to_bc_plus_be() const;

private:
    void advance_to(SimTime now, bool count_efficient);

    PvcRate rate_{};
    RateMode mode_ = RateMode::ZeroCir;
    SimTime interval_{};
    SimTime start_{};
    SimTime interval_start_{};
    std::uint64_t counter_ = 0;
    // The last interval boundary the lattice was advanced ACROSS, and the counter value the
    // interval that ended there had reached. They exist so that the Tc timer and a frame arriving
    // on the same picosecond leave the same state whichever of the two the FSM sees first: the
    // frame's `offer()` closes the interval on the way past, and the timer's `close_interval()`
    // then recognises that the work is already done instead of advancing a second time. Without
    // this, one order pushes `interval_start_` a whole interval beyond `now` and the lattice never
    // catches up again. `SimTime::max()` means "no boundary crossed yet".
    SimTime closed_at_ = SimTime::max();
    std::uint64_t closed_counter_ = 0;
    // Kept as doubles, and compared against the integer counter, because that is exactly what
    // the reference does: Bc and Be are double-valued attributes there and the counter is an int.
    // Rounding them to whole bits first would move the boundary for a fractional Bc.
    double bc_ = 0;
    double bc_be_ = 0;
    PolicerCounters c_{};
};

}  // namespace netlab::framerelay
