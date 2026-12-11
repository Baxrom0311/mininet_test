#pragma once
// The statistics of the ATM module (sim/docs/atm.md section 9).
//
// Every name below was read off the reference install - the per-class name tables and the
// AAL5 / switch registrations (atm.md facts F4, F14 and F15) - because the validation harness
// compares statistics by name. Where a name looks like a typo it is reproduced anyway:
// `ATM Switch.Cell Latency (secs)` really does end in "secs" while every other delay ends in
// "sec", and `ATM.Cell Delay Variation` carries no unit at all.
#include <array>
#include <cstdint>
#include <string>
#include <string_view>

#include "netlab/atm/types.hpp"
#include "netlab/core/time.hpp"
#include "netlab/process/types.hpp"

namespace netlab::atm::stat {

// ---- ATM layer (group "ATM") -----------------------------------------------------------------
// The reference registers each of these four names TWICE - once OPC_STAT_LOCAL and once
// OPC_STAT_GLOBAL - and writes the same sample to both handles on every cell. `atm_uni` does the
// same, so a scenario can read either series.
inline constexpr std::string_view cell_delay = "ATM.Cell Delay (sec)";
inline constexpr std::string_view cell_delay_variation = "ATM.Cell Delay Variation";

// Per service category. Indexed by ServiceCategory, so the order is CBR, RT_VBR, NRT_VBR, ABR,
// UBR - the reference's order, which its own tables are indexed by.
inline constexpr std::array<std::string_view, kServiceCategoryCount> class_cell_delay{
    "ATM.CBR Cell Delay (sec)", "ATM.RT_VBR Cell Delay (sec)", "ATM.NRT_VBR Cell Delay (sec)",
    "ATM.ABR Cell Delay (sec)", "ATM.UBR Cell Delay (sec)"};
inline constexpr std::array<std::string_view, kServiceCategoryCount> class_cell_delay_variation{
    "ATM.CBR Cell Delay Variation", "ATM.RT_VBR Cell Delay Variation", "ATM.NRT_VBR Cell Delay Variation",
    "ATM.ABR Cell Delay Variation", "ATM.UBR Cell Delay Variation"};
inline constexpr std::array<std::string_view, kServiceCategoryCount> class_cell_loss_ratio{
    "ATM.CBR Cell Loss Ratio", "ATM.RT_VBR Cell Loss Ratio", "ATM.NRT_VBR Cell Loss Ratio",
    "ATM.ABR Cell Loss Ratio", "ATM.UBR Cell Loss Ratio"};

// ---- per virtual channel (group "ATM VC"), dimensioned by connection ------------------------
inline constexpr std::string_view vc_load_bits = "ATM VC.Load (bits)";
inline constexpr std::string_view vc_load_bps = "ATM VC.Load (bits/sec)";
inline constexpr std::string_view vc_load_cells = "ATM VC.Load (cells)";
inline constexpr std::string_view vc_load_cps = "ATM VC.Load (cells/sec)";
inline constexpr std::string_view vc_thru_bits = "ATM VC.Throughput (bits)";
inline constexpr std::string_view vc_thru_bps = "ATM VC.Throughput (bits/sec)";
inline constexpr std::string_view vc_thru_cells = "ATM VC.Throughput (cells)";
inline constexpr std::string_view vc_thru_cps = "ATM VC.Throughput (cells/sec)";
inline constexpr std::string_view vc_utilization = "ATM VC.Utilization";

inline constexpr std::array<std::string_view, 9> vc_statistics{
    vc_load_bits, vc_load_bps,  vc_load_cells, vc_load_cps,     vc_thru_bits,
    vc_thru_bps,  vc_thru_cells, vc_thru_cps,  vc_utilization};

// ---- AAL5 (group "ATM") ----------------------------------------------------------------------
inline constexpr std::string_view aal5_delay = "ATM.AAL5 Delay (sec)";
inline constexpr std::string_view aal5_delay_variation = "ATM.AAL5 Delay Variation";

// ---- switch (group "ATM Switch"), dimensioned by port ----------------------------------------
inline constexpr std::string_view sw_cell_latency = "ATM Switch.Cell Latency (secs)";
inline constexpr std::string_view sw_traffic_sent_pkts = "ATM Switch.Traffic Sent (packets/sec)";
inline constexpr std::string_view sw_traffic_sent_bits = "ATM Switch.Traffic Sent (bits/sec)";
inline constexpr std::string_view sw_traffic_rcvd_pkts = "ATM Switch.Traffic Received (packets/sec)";
inline constexpr std::string_view sw_traffic_rcvd_bits = "ATM Switch.Traffic Received (bits/sec)";
inline constexpr std::string_view sw_traffic_dropped_pkts = "ATM Switch.Traffic Dropped (packets/sec)";
inline constexpr std::string_view sw_traffic_dropped_bits = "ATM Switch.Traffic Dropped (bits/sec)";
inline constexpr std::string_view sw_buffer_usage_pkts = "ATM Switch.Buffer Usage (packets)";
inline constexpr std::string_view sw_buffer_usage_bytes = "ATM Switch.Buffer Usage (bytes)";
inline constexpr std::string_view sw_queuing_delay = "ATM Switch.Queuing Delay (sec)";
inline constexpr std::string_view sw_queue_delay_deviation = "ATM Switch.Queue Delay Deviation (sec)";

inline constexpr std::array<std::string_view, 11> switch_statistics{
    sw_cell_latency,        sw_traffic_sent_pkts,    sw_traffic_sent_bits,   sw_traffic_rcvd_pkts,
    sw_traffic_rcvd_bits,   sw_traffic_dropped_pkts, sw_traffic_dropped_bits, sw_buffer_usage_pkts,
    sw_buffer_usage_bytes,  sw_queuing_delay,        sw_queue_delay_deviation};

}  // namespace netlab::atm::stat

namespace netlab::atm {

// Cell loss ratio accounting, one counter pair per service category.
//
// Three rules matter here and none of them is obvious:
//  * The ratio is discarded / OFFERED, not discarded / (offered + delivered) and not
//    discarded / delivered (atm.md fact F17).
//  * A cell whose VC does not exist is NOT counted as a loss of any class, because there is no
//    class to charge it to (atm.md fact F3). Only a cell discarded on a known connection moves
//    these counters.
//  * **The denominator is not the reference's.** The reference increments its "sent" counter once
//    per cell, at the ATM layer of the node that *injects* the cell into the network, into
//    counters that are global to the whole simulation; our `offered()` is called by each switch
//    the cell crosses, into counters that belong to that switch. For a single-switch path the two
//    agree; over an N-switch path ours is an N-times-larger denominator and therefore a smaller
//    ratio. Reproducing the reference exactly needs a network-wide mutable counter, which this
//    tree forbids for determinism. See atm.md open item 19.
class ClrCounters {
public:
    void offered(ServiceCategory c) { ++offered_[static_cast<std::size_t>(c)]; }
    void discarded(ServiceCategory c) { ++disc_[static_cast<std::size_t>(c)]; }
    std::uint64_t offered_count(ServiceCategory c) const { return offered_[static_cast<std::size_t>(c)]; }
    std::uint64_t discarded_count(ServiceCategory c) const { return disc_[static_cast<std::size_t>(c)]; }
    // Discarded / offered. 0 when the class was offered nothing. The reference does NOT guard
    // this division - it divides two doubles and lets 0/0 be whatever the platform makes of it -
    // so the guard is ours, and it only differs for a class that has carried nothing at all.
    double ratio(ServiceCategory c) const;
    std::uint64_t total_offered() const;
    std::uint64_t total_discarded() const;

private:
    std::array<std::uint64_t, kServiceCategoryCount> offered_{};
    std::array<std::uint64_t, kServiceCategoryCount> disc_{};
};

// Running mean and the delay-variation measure the cell-delay statistics report.
//
// `variation()` is the **variance** of the delay samples so far - `sum(x^2)/n - mean^2`, in
// seconds squared - and not their standard deviation. That is what the reference writes to every
// statistic whose name ends in "Delay Variation": its own helper is named for the variance and
// computes exactly that quantity, which is also why those names carry no unit while every delay
// name ends in "(sec)" (atm.md fact F15). A negative result from rounding is reported as zero,
// as the reference does. Taking a square root here would be off by orders of magnitude and would
// make a comparison against the reference's series meaningless.
class DelayAccumulator {
public:
    void add(double seconds);
    std::uint64_t n() const { return n_; }
    double mean() const { return n_ == 0 ? 0.0 : sum_ / static_cast<double>(n_); }
    double variation() const;
    double last() const { return last_; }

private:
    std::uint64_t n_ = 0;
    double sum_ = 0, sq_ = 0, last_ = 0;
};

// The per-VC annotation a results reader sees. The reference builds a label out of the same
// facts in the same order (connection kind, class, VPI, VCI, connection number, endpoints); the
// exact punctuation here is ours, so a label will not compare character for character with the
// reference's - see atm.md section 9.4.
std::string vc_annotation(std::string_view kind, ServiceCategory c, std::uint32_t vpi, std::uint32_t vci,
                          std::int32_t conn_ref, std::string_view endpoints);

}  // namespace netlab::atm
