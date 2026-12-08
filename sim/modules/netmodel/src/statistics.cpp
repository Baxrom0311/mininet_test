#include "netlab/netmodel/statistics.hpp"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <shared_mutex>

namespace netlab::netmodel {

const std::vector<StatSample> Statistics::empty_{};

StatIndex Statistics::add(std::string owner, std::string name) {
    std::unique_lock<std::shared_mutex> lock(mu_);
    auto key = std::make_pair(owner, name);
    auto it = index_.find(key);
    if (it != index_.end()) return it->second;
    const auto idx = static_cast<StatIndex>(entries_.size());
    entries_.push_back(Entry{std::move(owner), std::move(name), std::numeric_limits<double>::quiet_NaN(), false, {}});
    index_.emplace(std::move(key), idx);
    return idx;
}

StatIndex Statistics::find(std::string_view owner, std::string_view name) const noexcept {
    std::shared_lock<std::shared_mutex> lock(mu_);
    auto it = index_.find(std::make_pair(std::string(owner), std::string(name)));
    return it == index_.end() ? kNoStat : it->second;
}

void Statistics::enable(std::string_view owner, std::string_view name, bool on) {
    const auto i = find(owner, name);
    if (i != kNoStat) entries_[i].enabled = on;
}
void Statistics::enable_owner(std::string_view owner, bool on) {
    for (auto& e : entries_)
        if (e.owner == owner) e.enabled = on;
}
void Statistics::enable_all(bool on) {
    for (auto& e : entries_) e.enabled = on;
}

std::vector<std::string> Statistics::names(std::string_view owner) const {
    std::vector<std::string> out;
    for (const auto& e : entries_)
        if (e.owner == owner) out.push_back(e.name);
    return out;
}
std::vector<std::string> Statistics::owners() const {
    std::vector<std::string> out;
    for (const auto& e : entries_)
        if (out.empty() || out.back() != e.owner) {
            if (std::find(out.begin(), out.end(), e.owner) == out.end()) out.push_back(e.owner);
        }
    return out;
}

double Statistics::current(std::string_view owner, std::string_view name) const noexcept {
    const auto i = find(owner, name);
    return i == kNoStat ? std::numeric_limits<double>::quiet_NaN() : entries_[i].current;
}
const std::vector<StatSample>& Statistics::samples(std::string_view owner, std::string_view name) const {
    const auto i = find(owner, name);
    return i == kNoStat ? empty_ : entries_[i].samples;
}

void Statistics::set_partitions(std::uint32_t n) {
    buffers_.assign(n, {});
    seq_.assign(n, 0);
}

void Statistics::record(std::uint32_t partition, StatIndex i, SimTime t, double v) {
    std::shared_lock<std::shared_mutex> lock(mu_);  // guards the deque against concurrent add()
    Entry& e = entries_[i];
    e.current = v;
    if (!e.enabled) return;
    buffers_[partition].push_back(Buffered{t, seq_[partition]++, partition, i, v});
}

void Statistics::merge() {
    std::vector<Buffered> all;
    std::size_t total = 0;
    for (auto& b : buffers_) total += b.size();
    all.reserve(total);
    for (auto& b : buffers_) {
        all.insert(all.end(), b.begin(), b.end());
        b.clear();
    }
    std::stable_sort(all.begin(), all.end(), [](const Buffered& a, const Buffered& b) {
        if (a.time != b.time) return a.time < b.time;
        if (a.partition != b.partition) return a.partition < b.partition;
        return a.seq < b.seq;
    });
    for (const auto& s : all) entries_[s.index].samples.push_back(StatSample{s.time, s.value});
}

results::Result<void> Statistics::write_results(results::RunWriter& w) const {
    for (const auto& e : entries_) {
        if (e.enabled && !e.samples.empty()) {
            auto vw = w.open_vector(e.owner, e.name);
            if (!vw) return std::unexpected(vw.error());
            for (const auto& s : e.samples) (*vw)->record(s.time, s.value);
        }
        if (!std::isnan(e.current)) {
            if (auto r = w.write_scalar(e.owner, e.name, e.current); !r) return r;
        }
    }
    return {};
}

}  // namespace netlab::netmodel
