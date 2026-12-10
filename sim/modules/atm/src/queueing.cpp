#include "netlab/atm/queueing.hpp"

#include <cmath>

#include "netlab/atm/formats.hpp"

namespace netlab::atm {

std::size_t PortQueues::add_vc(std::int32_t conn_ref, ServiceCategory cat, std::uint32_t weight) {
    if (auto it = by_ref_.find(conn_ref); it != by_ref_.end()) return it->second;
    const std::size_t idx = q_.size();
    Vc v;
    v.category = cat;
    v.weight = weight == 0 ? 1 : weight;
    v.credit = v.weight;
    q_.push_back(std::move(v));
    VcCounters c;
    c.conn_ref = conn_ref;
    c.category = cat;
    vcs_.push_back(c);
    by_ref_.emplace(conn_ref, idx);
    cat_[static_cast<std::size_t>(cat)].push_back(idx);
    return idx;
}

std::optional<std::size_t> PortQueues::vc_index(std::int32_t conn_ref) const {
    if (auto it = by_ref_.find(conn_ref); it != by_ref_.end()) return it->second;
    return std::nullopt;
}

double PortQueues::delay_deviation() const {
    if (dn_ < 2) return 0.0;
    const double n = static_cast<double>(dn_);
    const double mean = dsum_ / n;
    const double var = dsq_ / n - mean * mean;
    return var > 0.0 ? std::sqrt(var) : 0.0;
}

EnqueueResult PortQueues::enqueue(std::int32_t conn_ref, packet::Packet cell, SimTime now) {
    EnqueueResult r;
    auto idx = vc_index(conn_ref);
    if (!idx) {
        r.outcome = EnqueueOutcome::NoSuchVc;
        return r;
    }
    Vc& v = q_[*idx];
    VcCounters& c = vcs_[*idx];

    auto h = read_cell(cell);
    const bool user = h && pt_is_user(h->pt);
    const bool last = h && pt_is_last(h->pt);
    const bool clp0 = !h || h->clp == Clp::High;

    auto drop = [&](EnqueueOutcome o, std::uint64_t& counter) {
        ++counter;
        ++c.dropped;
        r.outcome = o;
        // Once a cell of this PDU is gone the rest of it is useless; keep dropping until the
        // AUU cell, which is what partial packet discard means.
        if (user && !last) v.ppd_active = true;
        if (last) {
            v.ppd_active = false;
            v.epd_active = false;
            v.mid_pdu = false;
        }
        return r;
    };

    // A PDU already given up on: every cell goes, the AUU cell included, and the flag clears
    // when that AUU cell is seen.
    if (user && v.epd_active) {
        if (last) {
            ++drop_epd_;
            ++c.dropped;
            v.epd_active = false;
            v.mid_pdu = false;
            r.outcome = EnqueueOutcome::DroppedEpd;
            return r;
        }
        return drop(EnqueueOutcome::DroppedEpd, drop_epd_);
    }
    // Partial discard keeps the AUU cell so the receiver still sees a boundary.
    if (user && v.ppd_active && !last) return drop(EnqueueOutcome::DroppedPpd, drop_ppd_);

    const double occ = occupancy();
    const bool pdu_start = user && !v.mid_pdu;
    const double epd_t = clp0 ? cfg_.thresholds.clp0_epd : cfg_.thresholds.clp1_epd;
    const double ppd_t = clp0 ? cfg_.thresholds.clp0_ppd : cfg_.thresholds.clp1_ppd;

    // Early discard only ever starts at the first cell of a PDU: giving up in the middle is
    // partial discard, which is the next test.
    if (pdu_start && occ >= epd_t) {
        v.epd_active = true;
        v.mid_pdu = !last;
        if (last) {
            ++drop_epd_;
            ++c.dropped;
            v.epd_active = false;
            v.mid_pdu = false;
            r.outcome = EnqueueOutcome::DroppedEpd;
            return r;
        }
        return drop(EnqueueOutcome::DroppedEpd, drop_epd_);
    }
    if (user && !last && occ >= ppd_t) {
        v.mid_pdu = true;
        return drop(EnqueueOutcome::DroppedPpd, drop_ppd_);
    }
    if (used_ >= cfg_.capacity_cells) {
        if (user) v.mid_pdu = !last;
        return drop(EnqueueOutcome::DroppedFull, drop_full_);
    }

    if (user) {
        // Mark congestion on the way in, which is where the queue the cell will wait in is known.
        if (occ >= cfg_.thresholds.efci && cfg_.thresholds.efci < 1.0 && !pt_is_congested(h->pt)) {
            CellHeader marked = *h;
            marked.pt = pt_set_efci(marked.pt);
            (void)write_cell(cell, marked);
            r.efci_marked = true;
            ++efci_;
        }
        v.mid_pdu = !last;
    }

    v.cells.emplace_back(std::move(cell), now);
    ++used_;
    if (used_ > peak_) peak_ = used_;
    const std::uint32_t vq = static_cast<std::uint32_t>(v.cells.size());
    if (vq > c.peak_cells) c.peak_cells = vq;
    ++in_;
    ++c.cells_in;
    r.outcome = EnqueueOutcome::Queued;
    return r;
}

std::optional<packet::Packet> PortQueues::dequeue(SimTime now) {
    if (used_ == 0) return std::nullopt;
    // Strict priority between categories, in the fixed order of ServiceCategory.
    for (std::size_t ci = 0; ci < kServiceCategoryCount; ++ci) {
        const std::vector<std::size_t>& ring = cat_[ci];
        if (ring.empty()) continue;
        const std::size_t n = ring.size();
        std::size_t start = cursor_[ci] % n;
        for (std::size_t step = 0; step < n; ++step) {
            const std::size_t slot = (start + step) % n;
            const std::size_t vi = ring[slot];
            Vc& v = q_[vi];
            if (v.cells.empty()) {
                v.credit = v.weight;  // an empty VC forfeits nothing and starts fresh
                continue;
            }
            auto [pk, queued] = std::move(v.cells.front());
            v.cells.pop_front();
            --used_;
            ++out_;
            VcCounters& c = vcs_[vi];
            ++c.cells_out;
            const double wait = (now - queued).seconds();
            c.delay_sum += wait;
            ++c.delay_samples;
            dsum_ += wait;
            dsq_ += wait * wait;
            ++dn_;
            // Round-robin advances every cell; weighted round-robin keeps serving the same VC
            // until its credit runs out.
            if (cfg_.scheme == ServiceScheme::WeightedRoundRobin && v.credit > 1) {
                --v.credit;
                cursor_[ci] = slot;
            } else {
                v.credit = v.weight;
                cursor_[ci] = (slot + 1) % n;
            }
            return pk;
        }
    }
    return std::nullopt;
}

}  // namespace netlab::atm
