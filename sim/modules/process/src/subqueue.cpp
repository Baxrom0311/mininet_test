#include "netlab/process/subqueue.hpp"

#include <algorithm>

namespace netlab::process {

Subqueue::Subqueue(std::uint64_t pk_capacity, std::uint64_t bit_capacity, SimTime start)
    : pk_cap_(pk_capacity), bit_cap_(bit_capacity), pk_avg_(start, 0.0), bit_avg_(start, 0.0) {}

void Subqueue::touch(SimTime now) {
    pk_avg_.update(now, static_cast<double>(q_.size()));
    bit_avg_.update(now, static_cast<double>(bits_));
}

bool Subqueue::resolve(std::int32_t pos, std::size_t& idx) const {
    if (q_.empty()) return false;
    switch (pos) {
        case static_cast<std::int32_t>(QPos::Head): idx = 0; return true;
        case static_cast<std::int32_t>(QPos::Tail): idx = q_.size() - 1; return true;
        default:
            if (pos < 0) return false;  // Prio is an insertion position only
            idx = static_cast<std::size_t>(pos);
            return idx < q_.size();
    }
}

QIns Subqueue::insert(packet::Packet pk, std::int32_t pos, double priority, SimTime now) {
    if (!pk.valid()) return QIns::Fail;
    const std::uint64_t sz = pk.size_bits();
    if ((pk_cap_ != kInfinite && q_.size() >= pk_cap_) || (bit_cap_ != kInfinite && bits_ + sz > bit_cap_)) {
        ++overflows_;
        return QIns::Fail;
    }
    std::size_t idx;
    switch (pos) {
        case static_cast<std::int32_t>(QPos::Head): idx = 0; break;
        case static_cast<std::int32_t>(QPos::Tail): idx = q_.size(); break;
        case static_cast<std::int32_t>(QPos::Prio): {
            // before the first entry with a strictly lower priority: FIFO among equals
            idx = q_.size();
            for (std::size_t i = 0; i < q_.size(); ++i)
                if (q_[i].priority < priority) {
                    idx = i;
                    break;
                }
            break;
        }
        default:
            if (pos < 0 || static_cast<std::size_t>(pos) > q_.size()) {
                ++overflows_;
                return QIns::Fail;
            }
            idx = static_cast<std::size_t>(pos);
    }
    q_.insert(q_.begin() + static_cast<std::ptrdiff_t>(idx), Entry{std::move(pk), now, priority});
    bits_ += sz;
    bits_in_ += sz;
    ++inserted_;
    pk_max_ = std::max<std::uint64_t>(pk_max_, q_.size());
    bit_max_ = std::max(bit_max_, bits_);
    touch(now);
    return QIns::Ok;
}

KpResult<packet::Packet> Subqueue::remove(std::int32_t pos, SimTime now) {
    std::size_t idx;
    if (!resolve(pos, idx)) {
        if (q_.empty()) ++underflows_;
        return kp_fail(q_.empty() ? KpError::EmptyStream : KpError::InvalidArgument);
    }
    Entry e = std::move(q_[idx]);
    q_.erase(q_.begin() + static_cast<std::ptrdiff_t>(idx));
    const std::uint64_t sz = e.pk.size_bits();
    bits_ -= sz;
    bits_out_ += sz;
    ++removed_;
    const double d = (now - e.inserted).seconds();
    delay_sum_ += d;
    delay_max_ = std::max(delay_max_, d);
    ++delay_n_;
    touch(now);
    return std::move(e.pk);
}

KpResult<const packet::Packet*> Subqueue::access(std::int32_t pos) const {
    std::size_t idx;
    if (!resolve(pos, idx)) return kp_fail(q_.empty() ? KpError::EmptyStream : KpError::InvalidArgument);
    return &q_[idx].pk;
}

KpResult<SimTime> Subqueue::insert_time(std::int32_t pos) const {
    std::size_t idx;
    if (!resolve(pos, idx)) return kp_fail(q_.empty() ? KpError::EmptyStream : KpError::InvalidArgument);
    return q_[idx].inserted;
}

void Subqueue::flush(SimTime now) {
    for (auto& e : q_) {
        const std::uint64_t sz = e.pk.size_bits();
        bits_out_ += sz;
        ++removed_;
    }
    q_.clear();
    bits_ = 0;
    touch(now);
}

double Subqueue::stat(QStat s, SimTime now) const {
    switch (s) {
        case QStat::PkSize: return static_cast<double>(q_.size());
        case QStat::BitSize: return static_cast<double>(bits_);
        case QStat::PkSizeMax: return static_cast<double>(pk_max_);
        case QStat::BitSizeMax: return static_cast<double>(bit_max_);
        case QStat::PkSizeAvg: {
            const double a = pk_avg_.average(now);
            return a != a ? static_cast<double>(q_.size()) : a;  // NaN (empty interval) -> current
        }
        case QStat::BitSizeAvg: {
            const double a = bit_avg_.average(now);
            return a != a ? static_cast<double>(bits_) : a;
        }
        case QStat::Overflows: return static_cast<double>(overflows_);
        case QStat::Underflows: return static_cast<double>(underflows_);
        case QStat::Delay: return delay_n_ ? delay_sum_ / static_cast<double>(delay_n_) : 0.0;
        case QStat::DelayMax: return delay_max_;
        case QStat::FreePkSize:
            return pk_cap_ == kInfinite ? std::numeric_limits<double>::infinity()
                                        : static_cast<double>(pk_cap_ - std::min<std::uint64_t>(pk_cap_, q_.size()));
        case QStat::FreeBitSize:
            return bit_cap_ == kInfinite ? std::numeric_limits<double>::infinity()
                                         : static_cast<double>(bit_cap_ - std::min(bit_cap_, bits_));
        case QStat::Util: {
            if (bit_cap_ == kInfinite || bit_cap_ == 0) return 0.0;
            const double a = bit_avg_.average(now);
            return (a != a ? static_cast<double>(bits_) : a) / static_cast<double>(bit_cap_);
        }
        case QStat::PkInserted: return static_cast<double>(inserted_);
        case QStat::PkRemoved: return static_cast<double>(removed_);
        case QStat::BitsInserted: return static_cast<double>(bits_in_);
        case QStat::BitsRemoved: return static_cast<double>(bits_out_);
    }
    return 0.0;
}

}  // namespace netlab::process
