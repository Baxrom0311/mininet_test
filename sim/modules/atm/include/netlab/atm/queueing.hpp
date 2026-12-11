#pragma once
// Per-VC output queueing and the service scheme of an ATM switch port
// (sim/docs/atm.md section 7).
//
// Cells are queued per virtual channel and served by service category: the categories are
// scanned in the fixed order CBR, rt-VBR, nrt-VBR, ABR, UBR and the VCs inside one category are
// served round-robin or weighted round-robin. The reference's switch refuses any buffer
// priority scheme other than round-robin and offers exactly those two service schemes
// (atm.md fact F12).
//
// The consequence the tests check: a CBR VC's queueing delay is bounded by the cells of its own
// category that are ahead of it plus at most one cell in service, whatever a UBR VC does, so
// UBR absorbs all the slack and CBR's cell delay variation stays small.
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <vector>

#include "netlab/atm/conntable.hpp"
#include "netlab/atm/types.hpp"
#include "netlab/core/time.hpp"
#include "netlab/packet/packet.hpp"

namespace netlab::atm {

enum class ServiceScheme : std::uint8_t { RoundRobin = 0, WeightedRoundRobin = 1 };

// Buffer-management thresholds, as fractions of the port's cell capacity. Early packet discard
// drops a whole AAL5 PDU from its first cell; partial packet discard drops the remainder of a
// PDU once one of its cells has already gone, keeping the cell that carries the AUU bit so the
// receiver still sees a frame boundary. The reference keeps one threshold per CLP for each of
// the two (atm.md fact F13).
struct DiscardThresholds {
    double clp0_epd = 0.90;
    double clp1_epd = 0.80;
    double clp0_ppd = 1.00;  // 1.0 = only a genuinely full buffer starts PPD
    double clp1_ppd = 0.95;
    // Occupancy above which a user cell leaving this port gets its EFCI bit set. 1.0 disables it.
    double efci = 0.80;
};

struct PortQueueConfig {
    std::uint32_t capacity_cells = 1000;
    ServiceScheme scheme = ServiceScheme::RoundRobin;
    DiscardThresholds thresholds{};
};

enum class EnqueueOutcome : std::uint8_t {
    Queued,
    DroppedFull,  // the port buffer is full
    DroppedEpd,   // early packet discard: this PDU was given up at its first cell
    DroppedPpd,   // partial packet discard: the rest of a PDU whose first loss already happened
    NoSuchVc,
};

struct EnqueueResult {
    EnqueueOutcome outcome = EnqueueOutcome::Queued;
    bool efci_marked = false;  // the cell was marked on the way in
};

// One output port's queue set.
class PortQueues {
public:
    PortQueues() = default;
    explicit PortQueues(PortQueueConfig cfg) : cfg_(cfg) {}

    // Registers a VC. `weight` is used only by the weighted scheme (0 is read as 1). The order
    // of these calls fixes the round-robin order for the whole run, which is why it is a vector
    // and not a map.
    std::size_t add_vc(std::int32_t conn_ref, ServiceCategory cat, std::uint32_t weight = 1);
    std::optional<std::size_t> vc_index(std::int32_t conn_ref) const;

    // Takes one cell for the VC `conn_ref`. The cell's EFCI bit may be set as a side effect.
    EnqueueResult enqueue(std::int32_t conn_ref, packet::Packet cell, SimTime now);

    // Removes the next cell to transmit, or nullopt when every queue is empty.
    std::optional<packet::Packet> dequeue(SimTime now);

    bool empty() const { return used_ == 0; }
    std::uint32_t used_cells() const { return used_; }
    std::uint64_t used_bits() const { return std::uint64_t{used_} * kCellBits; }
    std::uint32_t capacity_cells() const { return cfg_.capacity_cells; }
    double occupancy() const {
        return cfg_.capacity_cells == 0 ? 1.0 : static_cast<double>(used_) / static_cast<double>(cfg_.capacity_cells);
    }
    std::uint32_t peak_cells() const { return peak_; }
    const PortQueueConfig& config() const { return cfg_; }

    // Per-port counters the statistics are written from.
    std::uint64_t cells_in() const { return in_; }
    std::uint64_t cells_out() const { return out_; }
    std::uint64_t dropped_full() const { return drop_full_; }
    std::uint64_t dropped_epd() const { return drop_epd_; }
    std::uint64_t dropped_ppd() const { return drop_ppd_; }
    std::uint64_t dropped() const { return drop_full_ + drop_epd_ + drop_ppd_; }
    std::uint64_t efci_marks() const { return efci_; }

    // Queueing-delay samples, accumulated so the process model can write mean and deviation
    // without keeping its own copy. Kahan-free plain sums: a port's cells are processed by one
    // partition in event order, so the sum is reproducible.
    std::uint64_t delay_samples() const { return dn_; }
    double delay_sum() const { return dsum_; }
    double delay_sq_sum() const { return dsq_; }
    double delay_mean() const { return dn_ == 0 ? 0.0 : dsum_ / static_cast<double>(dn_); }
    double delay_deviation() const;

    // Per-VC counters.
    struct VcCounters {
        std::int32_t conn_ref = -1;
        ServiceCategory category = ServiceCategory::Ubr;
        std::uint64_t cells_in = 0, cells_out = 0, dropped = 0;
        std::uint32_t peak_cells = 0;
        double delay_sum = 0;
        std::uint64_t delay_samples = 0;
    };
    const std::vector<VcCounters>& vc_counters() const { return vcs_; }
    std::size_t vc_queue_size(std::size_t idx) const { return q_[idx].cells.size(); }

private:
    struct Vc {
        std::deque<std::pair<packet::Packet, SimTime>> cells;
        std::uint32_t weight = 1;
        std::uint32_t credit = 0;
        ServiceCategory category = ServiceCategory::Ubr;
        bool epd_active = false;
        bool ppd_active = false;
        bool mid_pdu = false;  // a PDU has started and its AUU cell has not been seen yet
    };

    PortQueueConfig cfg_{};
    std::vector<Vc> q_;
    std::vector<VcCounters> vcs_;
    std::map<std::int32_t, std::size_t> by_ref_;
    // The VCs of each category, in registration order, and the round-robin cursor into that
    // list. Both are sized once, with explicit construction: a braced initialiser here would
    // build a two-element vector holding {5, 0} instead of five zeroes.
    std::vector<std::vector<std::size_t>> cat_ = std::vector<std::vector<std::size_t>>(kServiceCategoryCount);
    std::vector<std::size_t> cursor_ = std::vector<std::size_t>(kServiceCategoryCount, 0);

    std::uint32_t used_ = 0, peak_ = 0;
    std::uint64_t in_ = 0, out_ = 0, drop_full_ = 0, drop_epd_ = 0, drop_ppd_ = 0, efci_ = 0;
    std::uint64_t dn_ = 0;
    double dsum_ = 0, dsq_ = 0;
};

}  // namespace netlab::atm
