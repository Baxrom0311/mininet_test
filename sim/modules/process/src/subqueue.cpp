#include "netlab/process/subqueue.hpp"

#include <algorithm>
#include <utility>

namespace netlab::process {

namespace {
constexpr double kInf = std::numeric_limits<double>::infinity();
}

Result<std::size_t> Subqueue::resolve(int pos) const {
    if (entries_.empty()) return fail(Errc::out_of_range, "subqueue is empty");
    if (pos == kQposHead) return std::size_t{0};
    if (pos == kQposTail) return entries_.size() - 1;
    if (pos == kQposPrio) {
        std::size_t best = 0;
        for (std::size_t i = 1; i < entries_.size(); ++i)
            if (entries_[i].priority > entries_[best].priority) best = i;
        return best;
    }
    if (pos < 0 || static_cast<std::size_t>(pos) >= entries_.size())
        return fail(Errc::out_of_range, "subqueue position " + std::to_string(pos) + " out of range");
    return static_cast<std::size_t>(pos);
}

QInsResult Subqueue::insert(packet::Packet pk, double priority, SimTime now, int pos) {
    if (!pk.valid()) return QInsResult::PkError;
    const std::uint64_t bits = pk.size_bits();
    if (pk_cap_ && entries_.size() + 1 > *pk_cap_) {
        ++overflows_;
        return QInsResult::Fail;
    }
    if (bit_cap_ && bits_ + bits > *bit_cap_) {
        ++overflows_;
        return QInsResult::Fail;
    }
    Entry e{std::move(pk), now, priority, bits};
    std::size_t at;
    if (pos == kQposTail) {
        at = entries_.size();
    } else if (pos == kQposHead) {
        at = 0;
    } else if (pos == kQposPrio) {
        // behind every packet with priority >= ours (higher priority nearer the head; FIFO among equals)
        at = entries_.size();
        for (std::size_t i = 0; i < entries_.size(); ++i)
            if (entries_[i].priority < priority) {
                at = i;
                break;
            }
    } else if (pos < 0) {
        return QInsResult::SelError;
    } else {
        at = std::min(static_cast<std::size_t>(pos), entries_.size());
    }
    entries_.insert(entries_.begin() + static_cast<std::ptrdiff_t>(at), std::move(e));
    bits_ += bits;
    ++in_pks_;
    in_bits_ += bits;
    return QInsResult::Ok;
}

Result<const Subqueue::Entry*> Subqueue::access(int pos) const {
    auto i = resolve(pos);
    if (!i) return std::unexpected(i.error());
    return &entries_[*i];
}

Result<Subqueue::Entry> Subqueue::remove(int pos, SimTime now) {
    auto i = resolve(pos);
    if (!i) return std::unexpected(i.error());
    Entry e = std::move(entries_[*i]);
    entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(*i));
    bits_ -= e.bits;
    last_delay_ = (now - e.inserted).seconds();
    return e;
}

Status Subqueue::swap(int pos1, int pos2) {
    auto a = resolve(pos1);
    if (!a) return std::unexpected(a.error());
    auto b = resolve(pos2);
    if (!b) return std::unexpected(b.error());
    std::swap(entries_[*a], entries_[*b]);
    return {};
}

void Subqueue::sort_by_priority() {
    std::stable_sort(entries_.begin(), entries_.end(),
                     [](const Entry& x, const Entry& y) { return x.priority > y.priority; });
}

std::vector<packet::Packet> Subqueue::flush() {
    std::vector<packet::Packet> out;
    out.reserve(entries_.size());
    for (auto& e : entries_) out.push_back(std::move(e.pk));
    entries_.clear();
    bits_ = 0;
    return out;
}

double Subqueue::stat(int flag) const {
    switch (flag) {
        case kQstatPksize: return static_cast<double>(entries_.size());
        case kQstatInPksize: return static_cast<double>(in_pks_);
        case kQstatFreePksize:
            return pk_cap_ ? static_cast<double>(*pk_cap_ - std::min<std::uint64_t>(*pk_cap_, entries_.size())) : kInf;
        case kQstatBitsize: return static_cast<double>(bits_);
        case kQstatInBitsize: return static_cast<double>(in_bits_);
        case kQstatFreeBitsize:
            return bit_cap_ ? static_cast<double>(*bit_cap_ - std::min<std::uint64_t>(*bit_cap_, bits_)) : kInf;
        case kQstatDelay: return last_delay_;
        case kQstatOverflows: return static_cast<double>(overflows_);
        default: return 0.0;
    }
}

std::optional<SimTime> Subqueue::insert_time(packet::PacketId id) const {
    for (const auto& e : entries_)
        if (e.pk.id() == id) return e.inserted;
    return std::nullopt;
}

void QueueSet::configure(std::size_t count, std::optional<std::uint64_t> pk_capacity,
                         std::optional<std::uint64_t> bit_capacity) {
    subqs_.clear();
    for (std::size_t i = 0; i < count; ++i) subqs_.emplace_back(pk_capacity, bit_capacity);
}

Result<int> QueueSet::select(int q_select) const {
    if (q_select >= 0) {
        if (!valid(q_select)) return fail(Errc::out_of_range, "no subqueue " + std::to_string(q_select));
        return q_select;
    }
    if (subqs_.empty()) return fail(Errc::out_of_range, "module has no subqueues");
    int flag;
    bool want_max;
    switch (q_select) {
        case kQselMaxPksize: flag = kQstatPksize; want_max = true; break;
        case kQselMinPksize: flag = kQstatPksize; want_max = false; break;
        case kQselMaxInPksize: flag = kQstatInPksize; want_max = true; break;
        case kQselMinInPksize: flag = kQstatInPksize; want_max = false; break;
        case kQselMaxDelay: flag = kQstatDelay; want_max = true; break;
        case kQselMinDelay: flag = kQstatDelay; want_max = false; break;
        case kQselMaxBitsize: flag = kQstatBitsize; want_max = true; break;
        case kQselMinBitsize: flag = kQstatBitsize; want_max = false; break;
        case kQselMaxInBitsize: flag = kQstatInBitsize; want_max = true; break;
        case kQselMinInBitsize: flag = kQstatInBitsize; want_max = false; break;
        case kQselMaxOverflows: flag = kQstatOverflows; want_max = true; break;
        case kQselMinOverflows: flag = kQstatOverflows; want_max = false; break;
        case kQselMaxFreePksize: flag = kQstatFreePksize; want_max = true; break;
        case kQselMinFreePksize: flag = kQstatFreePksize; want_max = false; break;
        case kQselMaxFreeBitsize: flag = kQstatFreeBitsize; want_max = true; break;
        case kQselMinFreeBitsize: flag = kQstatFreeBitsize; want_max = false; break;
        default: return fail(Errc::invalid_argument, "unknown subqueue selection " + std::to_string(q_select));
    }
    std::size_t best = 0;
    double bv = subqs_[0].stat(flag);
    for (std::size_t i = 1; i < subqs_.size(); ++i) {
        double v = subqs_[i].stat(flag);
        if (want_max ? v > bv : v < bv) {
            bv = v;
            best = i;
        }
    }
    return static_cast<int>(best);
}

bool QueueSet::all_empty() const {
    for (const auto& q : subqs_)
        if (!q.empty()) return false;
    return true;
}

double QueueSet::stat(int flag) const {
    double acc = 0;
    if (flag == kQstatDelay) {  // aggregate: most recent removal across subqueues is not tracked; use max
        for (const auto& q : subqs_) acc = std::max(acc, q.stat(flag));
        return acc;
    }
    for (const auto& q : subqs_) acc += q.stat(flag);
    return acc;
}

std::vector<packet::Packet> QueueSet::flush_all() {
    std::vector<packet::Packet> out;
    for (auto& q : subqs_) {
        auto v = q.flush();
        out.insert(out.end(), std::move_iterator(v.begin()), std::move_iterator(v.end()));
    }
    return out;
}

}  // namespace netlab::process
