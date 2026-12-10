#pragma once
// Usage parameter control: the generic cell rate algorithm and the UPC schemes built on it
// (sim/docs/atm.md section 6). Pure classes, no kernel dependency.
//
// GCRA(I, L) is the continuous-state leaky bucket of ATM Forum TM 4.0. The reference's form of
// the test is confirmed in atm.md fact F9 and is reproduced here exactly, including the strict
// comparison against the limit:
//     X_1 = X - (t - LCT)
//     X_1 < 0   -> conforming, X  = I,        LCT = t
//     X_1 < L   -> conforming, X  = X_1 + I,  LCT = t
//     otherwise -> non-conforming, state unchanged
// The `<` is STRICT, and that is not what ITU-T I.371 and TM 4.0 say: the standard declares a
// cell non-conforming when X_1 > L, so a cell with X_1 exactly L conforms. The difference is
// invisible unless a comparison lands exactly on the limit, and with CDVT = 0 it lands there on
// every cell of a source paced at exactly the PCR - which the reference then rejects every
// second cell of. `inclusive_limit` switches to the standard's form; the default reproduces the
// reference. See atm.md section 6.3, which measures both.
#include <cstdint>

#include "netlab/atm/types.hpp"
#include "netlab/core/time.hpp"

namespace netlab::atm {

// One leaky bucket. Time is kept in seconds as a double because the increments are reciprocals
// of cell rates, which are not whole picoseconds; the *inputs* are SimTime, so a given cell
// arrival sequence always produces the same bucket state whatever the partitioning.
class LeakyBucket {
public:
    LeakyBucket() = default;
    LeakyBucket(double increment, double limit, SimTime start, bool inclusive_limit = false)
        : inc_(increment), limit_(limit), lct_(start.seconds()), inclusive_(inclusive_limit) {}

    bool active() const { return inc_ > 0; }
    double increment() const { return inc_; }
    double limit() const { return limit_; }
    double x() const { return x_; }

    // Tests `t` against the bucket. `commit` false leaves the state untouched (used to assess a
    // cell against two buckets where the first already decided to discard it).
    bool conforming(SimTime t, bool commit = true);

    // The conformance decision together with the auxiliary variable X_1 that produced it, so a
    // caller can advance a *second* bucket from the same X_1. That is not a convenience: when a
    // CLP=0 cell conforms, the reference writes `X = X_1 + Increment` and `LCT = t` into BOTH the
    // CLP=0 bucket and the aggregate bucket, with X_1 taken from the CLP=0 bucket alone - it does
    // not re-derive an X_1 for the aggregate and does not re-test it (atm.md fact F9). An
    // inactive bucket reports conforming with X_1 = 0.
    struct Probe {
        bool conforming = true;
        double x1 = 0;
    };
    Probe probe(SimTime t) const;
    // Advances the bucket to the state a conforming cell at `t` leaves it in, given the X_1 that
    // decided the conformance: X = max(X_1, 0) + Increment, LCT = t. No-op on an inactive bucket.
    void commit(double x1, SimTime t);

private:
    double inc_ = 0, limit_ = 0, x_ = 0, lct_ = 0;
    bool inclusive_ = false;
};

// The UPC action a non-conforming cell gets, per bucket. Named after what it does, with the same
// three outcomes the reference has.
enum class UpcAction : std::uint8_t { None = 0, Tag = 1, Discard = 2 };

// The UPC schemes of ATM Forum TM 4.0, with the reference's names and bucket assignment
// (atm.md fact F10):
//   Cbr / Abr / Ubr1  one bucket: the CLP=0+1 aggregate against PCR
//   Cbr0 / Cbr0Tag    bucket 1: CLP=0 cells against SCR0; bucket 2: the aggregate against PCR
//   Vbr1              bucket 1: the aggregate against PCR; bucket 2: the aggregate against SCR
//   Vbr2 / Vbr3       bucket 1: the aggregate against PCR; bucket 2: CLP=0 cells against SCR0
//   Ubr2              no policing at all
enum class UpcScheme : std::uint8_t { Cbr, Cbr0, Cbr0Tag, Vbr1, Vbr2, Vbr3, Abr, Ubr1, Ubr2 };

// When the policer runs at all. The reference's default means "on for an SVC across a UNI, and
// always on for a PVC"; this module has no signalling, so every connection is a PVC and Default
// behaves as AllOn.
enum class UpcConfig : std::uint8_t { Default, AllOn, AllOff, SvcOn, SvcOff };

struct UpcPolicy {
    UpcScheme scheme = UpcScheme::Ubr2;
    UpcConfig config = UpcConfig::Default;
    UpcAction bucket1 = UpcAction::None;
    UpcAction bucket2 = UpcAction::None;

    // The policy the reference's shipped defaults amount to for each category: CBR and the two
    // VBRs police, ABR and UBR do not.
    static UpcPolicy for_category(ServiceCategory c);
};

enum class UpcStatus : std::uint8_t { Accepted, Tagged, Discarded };

// The pair of buckets a connection is policed with, built from a traffic descriptor.
//
//   PCR bucket: I = 1/PCR, L = CDVT
//   SCR bucket: I = 1/SCR, L = BT = (MBS - 1) * (1/SCR - 1/PCR)
//
// Note what the SCR limit is NOT: TM 4.0 writes the SCR bucket's limit as BT + CDVT, and the
// reference uses BT alone (atm.md fact F9). We follow the reference, because parity is the
// point, and `scr_limit_includes_cdvt` switches to the standard's form for anyone who wants it.
class Policer {
public:
    Policer() = default;
    // `scr_limit_includes_cdvt` switches the SCR bucket's limit from BT (the reference) to
    // BT + CDVT (TM 4.0); `inclusive_limit` switches the conformance comparison from the
    // reference's strict `<` to the standard's `<=`.
    Policer(const TrafficDescriptor& td, UpcPolicy policy, SimTime start,
            bool scr_limit_includes_cdvt = false, bool inclusive_limit = false);

    // Assesses one cell arriving at `t` with cell loss priority `clp`, applying the scheme's
    // bucket assignment and actions. Tagging is reported, not applied: the caller owns the cell.
    UpcStatus assess(SimTime t, Clp clp);

    const UpcPolicy& policy() const { return policy_; }
    bool enabled() const { return enabled_; }

    // Exposed for tests and for the module document's worked numbers.
    const LeakyBucket& pcr_bucket() const { return pcr_; }
    const LeakyBucket& pcr0_bucket() const { return pcr0_; }
    const LeakyBucket& scr_bucket() const { return scr_; }
    const LeakyBucket& scr0_bucket() const { return scr0_; }
    double burst_tolerance() const { return bt_; }

private:
    UpcPolicy policy_;
    LeakyBucket pcr_, pcr0_, scr_, scr0_;
    double bt_ = 0, bt0_ = 0;
    bool enabled_ = false;
};

}  // namespace netlab::atm
