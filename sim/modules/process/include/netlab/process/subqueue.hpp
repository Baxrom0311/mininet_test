#pragma once
// Subqueue of a queue module: FIFO/LIFO/priority insertion with capacities and statistics.
#include <cstdint>
#include <deque>
#include <limits>

#include "netlab/core/time.hpp"
#include "netlab/packet/packet.hpp"
#include "netlab/process/types.hpp"
#include "netlab/results/stats.hpp"

namespace netlab::process {

class Subqueue {
public:
    static constexpr std::uint64_t kInfinite = std::numeric_limits<std::uint64_t>::max();

    struct Entry {
        packet::Packet pk;
        SimTime inserted{};
        double priority = 0;
    };

    Subqueue() = default;
    Subqueue(std::uint64_t pk_capacity, std::uint64_t bit_capacity, SimTime start = {});

    // pos: QPos::Head / Tail / Prio (by `priority`: before the first entry with a strictly lower
    // priority, i.e. FIFO among equals) or a non-negative explicit index (0 = head, size() = tail).
    QIns insert(packet::Packet pk, std::int32_t pos, double priority, SimTime now);
    KpResult<packet::Packet> remove(std::int32_t pos, SimTime now);
    KpResult<const packet::Packet*> access(std::int32_t pos) const;
    KpResult<SimTime> insert_time(std::int32_t pos) const;
    void flush(SimTime now);  // drops every packet (counted as removals, not as delay samples)

    bool empty() const { return q_.empty(); }
    std::size_t size() const { return q_.size(); }
    std::uint64_t bits() const { return bits_; }
    std::uint64_t pk_capacity() const { return pk_cap_; }
    std::uint64_t bit_capacity() const { return bit_cap_; }

    double stat(QStat s, SimTime now) const;
    // Number of delay samples (removals), which is smaller than PkRemoved after a flush: a
    // flushed packet is not a delay sample. Used to weight the aggregate over subqueues.
    std::uint64_t delay_samples() const { return delay_n_; }

private:
    bool resolve(std::int32_t pos, std::size_t& idx) const;
    void touch(SimTime now);

    std::deque<Entry> q_;
    std::uint64_t pk_cap_ = kInfinite, bit_cap_ = kInfinite;
    std::uint64_t bits_ = 0;
    std::uint64_t pk_max_ = 0, bit_max_ = 0;
    std::uint64_t overflows_ = 0, underflows_ = 0;
    std::uint64_t inserted_ = 0, removed_ = 0, bits_in_ = 0, bits_out_ = 0;
    double delay_sum_ = 0, delay_max_ = 0;
    std::uint64_t delay_n_ = 0;
    results::TimeAverage pk_avg_, bit_avg_;
};

}  // namespace netlab::process
