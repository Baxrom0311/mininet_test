#include "netlab/atm/gcra.hpp"

#include <algorithm>

namespace netlab::atm {

namespace {
// The two conforming branches of the reference's test both end with X = max(X_1, 0) + I, and
// "X_1 < 0 or X_1 < L" is "X_1 < max(0, L)". Keeping it in one place makes the strictness of the
// comparison visible at the single point that decides it.
inline bool conforms(double x1, double limit, bool inclusive) {
    const double l = std::max(0.0, limit);
    return inclusive ? x1 <= l : x1 < l;
}
}  // namespace

bool LeakyBucket::conforming(SimTime t, bool commit_state) {
    const Probe p = probe(t);
    if (!p.conforming) return false;
    if (commit_state) commit(p.x1, t);
    return true;
}

LeakyBucket::Probe LeakyBucket::probe(SimTime t) const {
    Probe p;
    if (!active()) return p;  // no rate in the contract: nothing to police
    p.x1 = x_ - (t.seconds() - lct_);
    p.conforming = conforms(p.x1, limit_, inclusive_);
    return p;
}

void LeakyBucket::commit(double x1, SimTime t) {
    if (!active()) return;
    x_ = std::max(x1, 0.0) + inc_;
    lct_ = t.seconds();
}

UpcPolicy UpcPolicy::for_category(ServiceCategory c) {
    UpcPolicy p;
    switch (c) {
        case ServiceCategory::Cbr:
            // One bucket against the PCR; a cell that arrives too early is dropped, because a
            // CBR contract has no lower-priority flow to demote it into.
            p.scheme = UpcScheme::Cbr;
            p.bucket1 = UpcAction::Discard;
            break;
        case ServiceCategory::RtVbr:
        case ServiceCategory::NrtVbr:
            // PCR first, then SCR. Exceeding the peak rate is a hard violation; exceeding only
            // the sustainable rate is what tagging is for.
            p.scheme = UpcScheme::Vbr1;
            p.bucket1 = UpcAction::Discard;
            p.bucket2 = UpcAction::Tag;
            break;
        case ServiceCategory::Abr:
            p.scheme = UpcScheme::Abr;
            p.bucket1 = UpcAction::None;
            break;
        case ServiceCategory::Ubr:
            // UBR has no contract to violate.
            p.scheme = UpcScheme::Ubr2;
            break;
    }
    p.config = UpcConfig::Default;
    return p;
}

Policer::Policer(const TrafficDescriptor& td, UpcPolicy policy, SimTime start, bool scr_limit_includes_cdvt,
                 bool inclusive_limit)
    : policy_(policy) {
    // Every connection in this module is a PVC (no signalling), so of the reference's five
    // configuration options only three can differ here: AllOff never polices, SvcOn polices only
    // signalled connections and therefore never fires, and the other three all police a PVC.
    switch (policy_.config) {
        case UpcConfig::AllOff:
        case UpcConfig::SvcOn: enabled_ = false; break;
        case UpcConfig::Default:
        case UpcConfig::AllOn:
        case UpcConfig::SvcOff: enabled_ = policy_.scheme != UpcScheme::Ubr2; break;
    }

    const double pcr = td.pcr, pcr0 = td.effective_pcr0();
    const double scr = td.scr, scr0 = td.effective_scr0();
    if (pcr > 0) pcr_ = LeakyBucket(1.0 / pcr, td.cdvt, start, inclusive_limit);
    if (pcr0 > 0) pcr0_ = LeakyBucket(1.0 / pcr0, td.cdvt, start, inclusive_limit);
    // Burst tolerance, ATM Forum TM 4.0: BT = (MBS - 1) * (1/SCR - 1/PCR). A misconfigured
    // contract with SCR > PCR would make it negative; clamp to zero rather than let a negative
    // limit turn the bucket into a strictly-conforming-only one by accident.
    if (scr > 0 && pcr > 0 && td.mbs >= 1) bt_ = std::max(0.0, (static_cast<double>(td.mbs) - 1.0) * (1.0 / scr - 1.0 / pcr));
    const std::uint32_t mbs0 = td.effective_mbs0();
    if (scr0 > 0 && pcr0 > 0 && mbs0 >= 1) bt0_ = std::max(0.0, (static_cast<double>(mbs0) - 1.0) * (1.0 / scr0 - 1.0 / pcr0));
    const double extra = scr_limit_includes_cdvt ? td.cdvt : 0.0;
    if (scr > 0) scr_ = LeakyBucket(1.0 / scr, bt_ + extra, start, inclusive_limit);
    if (scr0 > 0) scr0_ = LeakyBucket(1.0 / scr0, bt0_ + extra, start, inclusive_limit);
}

UpcStatus Policer::assess(SimTime t, Clp clp) {
    if (!enabled_) return UpcStatus::Accepted;

    UpcAction action = UpcAction::None;
    const bool clp0 = clp == Clp::High;

    // A CLP=0 cell advances both its own bucket and the CLP=0+1 aggregate; a CLP=1 cell advances
    // only the aggregate. That pairing is the reference's, and it is what makes a tagged cell
    // count against the aggregate contract but not against the CLP=0 one.
    //
    // Note *how* the aggregate is advanced on a CLP=0 cell: the conformance decision is made
    // against the CLP=0 bucket alone, and then BOTH buckets are set to `max(X_1, 0) + their own
    // Increment` with that same X_1 and LCT = t. The aggregate is not tested and does not use an
    // X_1 of its own, so an aggregate bucket that would itself have said "non-conforming" is
    // still advanced. That is the reference's arithmetic (atm.md fact F9); testing each bucket
    // separately drifts away from it as soon as PCR0 differs from PCR.
    auto test_pcr = [&](bool use_clp0) {
        if (use_clp0) {
            const LeakyBucket::Probe p = pcr0_.probe(t);
            if (!p.conforming) return false;
            pcr0_.commit(p.x1, t);
            pcr_.commit(p.x1, t);
            return true;
        }
        return pcr_.conforming(t, true);
    };
    auto test_scr = [&](bool use_clp0) {
        if (use_clp0) {
            const LeakyBucket::Probe p = scr0_.probe(t);
            if (!p.conforming) return false;
            scr0_.commit(p.x1, t);
            scr_.commit(p.x1, t);
            return true;
        }
        return scr_.conforming(t, true);
    };

    switch (policy_.scheme) {
        case UpcScheme::Cbr:
        case UpcScheme::Abr:
        case UpcScheme::Ubr1:
            if (!test_pcr(false)) action = policy_.bucket1;
            break;

        case UpcScheme::Cbr0:
        case UpcScheme::Cbr0Tag: {
            bool use_clp0 = false;
            if (clp0) {
                use_clp0 = true;
                if (!test_scr(true)) {
                    action = policy_.bucket1;
                    if (action == UpcAction::Discard) break;
                }
            }
            if (!test_pcr(use_clp0)) action = policy_.bucket2;
            break;
        }

        case UpcScheme::Vbr1:
            if (!test_pcr(false)) {
                action = policy_.bucket1;
                if (action == UpcAction::Discard) break;
            }
            if (!test_scr(false)) action = policy_.bucket2;
            break;

        case UpcScheme::Vbr2:
        case UpcScheme::Vbr3:
            if (!test_pcr(false)) {
                action = policy_.bucket1;
                if (action == UpcAction::Discard) break;
            }
            if (clp0 && !test_scr(true)) action = policy_.bucket2;
            break;

        case UpcScheme::Ubr2:
            break;
    }

    switch (action) {
        case UpcAction::None: return UpcStatus::Accepted;
        case UpcAction::Tag: return UpcStatus::Tagged;
        case UpcAction::Discard: return UpcStatus::Discarded;
    }
    return UpcStatus::Accepted;
}

}  // namespace netlab::atm
