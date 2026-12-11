#include "netlab/framerelay/policer.hpp"

#include <algorithm>
#include <cmath>

namespace netlab::framerelay {

RateMode classify(const PvcRate& r) {
    if (!(r.cir_bps >= 0) || !(r.bc_bits >= 0) || !(r.be_bits >= 0)) return RateMode::Invalid;
    if (r.cir_bps > 0 && r.bc_bits > 0) return RateMode::Policed;
    if (r.cir_bps == 0) return RateMode::ZeroCir;
    // CIR > 0 with Bc == 0: there is no interval to measure over. The reference logs this and
    // coerces the PVC to zero CIR; so do we.
    return RateMode::Invalid;
}

SimTime measurement_interval(const PvcRate& r) {
    switch (classify(r)) {
        case RateMode::Policed: {
            // Bc/CIR in seconds. The reference keeps it as a double; our clock is picoseconds,
            // so a ratio below half a picosecond would round to zero - and an interval of zero
            // never ends, which would turn the PVC into "discard everything after the first
            // Bc + Be bits, for the rest of the run". One picosecond is the shortest interval
            // this clock can express, so that is what such a PVC gets.
            const SimTime t = SimTime::from_seconds(r.bc_bits / r.cir_bps);
            return t.ps() > 0 ? t : SimTime::from_ps(1);
        }
        case RateMode::ZeroCir:
            // Every parameter zero: no interval at all. The reference uses 1e100 s for this,
            // which no run reaches; SimTime::max() is our "never".
            if (r.bc_bits == 0 && r.be_bits == 0) return SimTime::max();
            // CIR == 0 with a burst configured: the reference's network-dependent default.
            return SimTime::from_seconds(1.0);
        case RateMode::Invalid:
            break;
    }
    return SimTime::max();
}

Policer::Policer(PvcRate rate, SimTime start) : rate_(rate), start_(start), interval_start_(start) {
    mode_ = classify(rate_);
    if (mode_ == RateMode::Invalid) {
        // Coerced to zero CIR, exactly as the reference does after writing its log entry.
        rate_ = PvcRate{};
        mode_ = RateMode::ZeroCir;
    }
    interval_ = measurement_interval(rate_);
    bc_ = rate_.bc_bits;
    bc_be_ = rate_.bc_bits + rate_.be_bits;
}

SimTime Policer::next_interval_start() const {
    if (interval_ == SimTime::max()) return SimTime::max();
    if (interval_.ps() <= 0) return SimTime::max();
    if (interval_start_.ps() > INT64_MAX - interval_.ps()) return SimTime::max();
    return interval_start_ + interval_;
}

void Policer::advance_to(SimTime now, bool count_efficient) {
    if (interval_ == SimTime::max() || interval_.ps() <= 0) return;
    if (now < next_interval_start()) return;
    // How many whole intervals have gone by since the one in progress started. Integer
    // arithmetic on picoseconds: no float division, so the answer cannot drift with the
    // partition or the thread count.
    const std::int64_t elapsed = now.ps() - interval_start_.ps();
    const std::int64_t k = elapsed / interval_.ps();
    if (k <= 0) return;
    // The total a Tc timer standing at the boundary we cross last would report. k == 1 is the
    // only case `fr_access` can produce, because it rearms the interval interrupt every interval,
    // and there it is exactly the interval in progress. k > 1 means a whole interval went by with
    // neither a frame nor a timer, which only a direct caller can arrange; the bits in the counter
    // are then older than the interval ending at that boundary, and they are still reported rather
    // than dropped, because losing a measured bit is worse than dating it one interval late.
    closed_counter_ = counter_;
    interval_start_ = SimTime::from_ps(interval_start_.ps() + k * interval_.ps());
    closed_at_ = interval_start_;
    counter_ = 0;
    c_.intervals_closed += static_cast<std::uint64_t>(k);
    if (count_efficient) c_.efficient_intervals += static_cast<std::uint64_t>(k);
}

PolicerVerdict Policer::would_offer(SimTime now, std::uint64_t bits) const {
    if (mode_ == RateMode::ZeroCir) return PolicerVerdict::Excess;
    std::uint64_t counter = counter_;
    if (interval_ != SimTime::max() && interval_.ps() > 0 && now >= next_interval_start()) {
        const std::int64_t k = (now.ps() - interval_start_.ps()) / interval_.ps();
        if (k > 0) counter = 0;
    }
    const double after = static_cast<double>(counter) + static_cast<double>(bits);
    if (after > bc_be_) return PolicerVerdict::Discard;
    if (after > bc_) return PolicerVerdict::Excess;
    return PolicerVerdict::Conforming;
}

PolicerVerdict Policer::offer(SimTime now, std::uint64_t bits) {
    c_.frames_offered += 1;
    c_.bits_offered += bits;

    // Zero CIR: no counting, no discarding, every frame discard eligible. The reference's
    // comment claims the all-zero case marks nothing, but the code path it takes sets DE on
    // every frame; the code is what runs (fact F4).
    if (mode_ == RateMode::ZeroCir) {
        c_.frames_tagged += 1;
        c_.bits_forwarded += bits;
        return PolicerVerdict::Excess;
    }

    advance_to(now, /*count_efficient=*/true);

    // The whole frame is counted first, and the counted value is what is tested. A frame that
    // is discarded keeps its bits in the counter.
    counter_ += bits;
    const double counter = static_cast<double>(counter_);
    if (counter > bc_be_) {
        c_.frames_discarded += 1;
        c_.bits_discarded += bits;
        return PolicerVerdict::Discard;
    }
    c_.bits_forwarded += bits;
    if (counter > bc_) {
        c_.frames_tagged += 1;
        return PolicerVerdict::Excess;
    }
    c_.frames_conforming += 1;
    return PolicerVerdict::Conforming;
}

std::uint64_t Policer::close_interval(SimTime now) {
    if (interval_ == SimTime::max() || interval_.ps() <= 0) {
        const std::uint64_t reached = counter_;
        counter_ = 0;
        return reached;
    }
    // A frame offered at this same instant has already carried the lattice across this boundary
    // and reset the counter: the interval this timer is closing is the one `offer()` closed, and
    // its total is the value `offer()` wiped. Closing it a second time would move `interval_start_`
    // a whole interval PAST `now`, after which `now` never reaches `next_interval_start()` again -
    // the lattice would stay ahead of the clock for the rest of the run and every later interval
    // would be measured against the wrong window. The FSM sees the Tc self interrupt and the
    // stream interrupt carrying the frame in whichever order the event key gives them, so both
    // orders have to end here.
    if (closed_at_ == now && interval_start_ == now) {
        // `offer()` counted the close as one the efficiency path had to do because no timer had
        // reached the boundary yet; the timer has now reached it, so it was not an efficiency
        // close after all. Keeps `efficient_intervals == 0` meaning "the Tc timer did all of it".
        if (c_.efficient_intervals > 0) c_.efficient_intervals -= 1;
        // One shot: a boundary is handed back to the timer once. A second close at the same
        // instant is a caller error, and it must not keep claiming the same interval.
        closed_at_ = SimTime::max();
        return closed_counter_;
    }
    // The timer is doing the work the efficiency path would otherwise have to: advance the
    // lattice without counting the intervals as "efficient".
    if (now >= next_interval_start()) {
        advance_to(now, /*count_efficient=*/false);
        return closed_counter_;
    }
    // The timer came EARLY, off the lattice: close the interval in progress and clear the counter,
    // but leave `interval_start_` where it is, so the real boundary ahead is still seen when the
    // clock reaches it. Moving the anchor to `next_interval_start()` here - which this line did
    // when the two reviews of this module were merged - would put the interval in progress in the
    // FUTURE, since `now` is behind that point by construction in this branch, and then skip the
    // boundary it names: exactly the pathology the same-instant branch above exists to prevent.
    // `closed_at_` is deliberately NOT set here - it names a boundary the lattice was carried
    // across at `now`, and this is not one, so claiming it would let the next on-lattice timer
    // hand back this stale total instead of its own interval's.
    // Unreachable from `fr_access`, whose Tc interrupt is always exactly on the lattice.
    const std::uint64_t reached = counter_;
    counter_ = 0;
    c_.intervals_closed += 1;
    return reached;
}

std::uint64_t Policer::bits_to_bc() const {
    if (mode_ != RateMode::Policed) return 0;
    const double room = bc_ - static_cast<double>(counter_);
    return room <= 0 ? 0 : static_cast<std::uint64_t>(room);
}

std::uint64_t Policer::bits_to_bc_plus_be() const {
    if (mode_ != RateMode::Policed) return 0;
    const double room = bc_be_ - static_cast<double>(counter_);
    return room <= 0 ? 0 : static_cast<std::uint64_t>(room);
}

}  // namespace netlab::framerelay
