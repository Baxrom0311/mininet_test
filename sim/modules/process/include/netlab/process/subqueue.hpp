#pragma once
// Subqueues of a queue module (see sim/docs/process.md section 5).
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/packet/packet.hpp"
#include "netlab/process/types.hpp"

namespace netlab::process {

class Subqueue {
public:
    struct Entry {
        packet::Packet pk;
        SimTime inserted{};
        double priority = kPrioNotSet;
        std::uint64_t bits = 0;
    };

    Subqueue() = default;
    Subqueue(std::optional<std::uint64_t> pk_capacity, std::optional<std::uint64_t> bit_capacity)
        : pk_cap_(pk_capacity), bit_cap_(bit_capacity) {}

    // pos: kQposTail / kQposHead / kQposPrio or an index from the head (> size inserts at tail).
    QInsResult insert(packet::Packet pk, double priority, SimTime now, int pos);
    // pos: kQposHead / kQposTail / kQposPrio (highest priority, earliest among equals) / index.
    Result<const Entry*> access(int pos) const;
    Result<Entry> remove(int pos, SimTime now);
    Status swap(int pos1, int pos2);
    void sort_by_priority();  // stable: higher priority first
    std::vector<packet::Packet> flush();  // removes and returns everything

    bool empty() const { return entries_.empty(); }
    std::size_t size() const { return entries_.size(); }
    std::uint64_t bits() const { return bits_; }
    const std::vector<Entry>& entries() const { return entries_; }
    std::optional<std::uint64_t> pk_capacity() const { return pk_cap_; }
    std::optional<std::uint64_t> bit_capacity() const { return bit_cap_; }

    // Statistic by kQstat* flag; infinite free capacity reported as +inf.
    double stat(int flag) const;
    // Insert time / wait time of a packet currently queued (by id).
    std::optional<SimTime> insert_time(packet::PacketId id) const;

private:
    Result<std::size_t> resolve(int pos) const;
    std::vector<Entry> entries_;
    std::optional<std::uint64_t> pk_cap_, bit_cap_;
    std::uint64_t bits_ = 0;
    std::uint64_t in_pks_ = 0, in_bits_ = 0, overflows_ = 0;
    double last_delay_ = 0.0;
};

// The subqueues of one module plus the aggregate (op_q_*) views.
class QueueSet {
public:
    void configure(std::size_t count, std::optional<std::uint64_t> pk_capacity = std::nullopt,
                   std::optional<std::uint64_t> bit_capacity = std::nullopt);
    std::size_t count() const { return subqs_.size(); }
    bool valid(int index) const { return index >= 0 && static_cast<std::size_t>(index) < subqs_.size(); }
    Subqueue& at(int index) { return subqs_[static_cast<std::size_t>(index)]; }
    const Subqueue& at(int index) const { return subqs_[static_cast<std::size_t>(index)]; }

    // Resolve a selection: an index, or a kQsel* flag -> the subqueue with the max/min statistic
    // (lowest index on ties). Fails if there are no subqueues.
    Result<int> select(int q_select) const;
    bool all_empty() const;
    double stat(int flag) const;  // aggregate over subqueues
    std::vector<packet::Packet> flush_all();

private:
    std::vector<Subqueue> subqs_;
};

}  // namespace netlab::process
