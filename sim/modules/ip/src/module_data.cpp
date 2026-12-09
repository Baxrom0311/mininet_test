#include "netlab/ip/module_data.hpp"

namespace netlab::ip {

namespace {
constexpr std::int64_t kIndexMask = 0xFFFFFFFFLL;
std::int64_t pack(std::uint32_t index, std::uint32_t gen) {
    return (static_cast<std::int64_t>(gen) << 32) | static_cast<std::int64_t>(index);
}
}  // namespace

std::int64_t RteInfoPool::create() {
    std::uint32_t index;
    if (!free_.empty()) {
        index = free_.back();
        free_.pop_back();
    } else {
        index = static_cast<std::uint32_t>(slots_.size());
        slots_.push_back(Slot{});
    }
    Slot& s = slots_[index];
    s.info = RteInfo{};
    s.used = true;
    ++live_;
    return pack(index, s.gen);
}

RteInfo* RteInfoPool::get(std::int64_t handle) {
    if (handle < 0) return nullptr;
    const auto index = static_cast<std::uint32_t>(handle & kIndexMask);
    const auto gen = static_cast<std::uint32_t>(static_cast<std::uint64_t>(handle) >> 32);
    if (index >= slots_.size()) return nullptr;
    Slot& s = slots_[index];
    if (!s.used || s.gen != gen) return nullptr;
    return &s.info;
}

const RteInfo* RteInfoPool::get(std::int64_t handle) const {
    return const_cast<RteInfoPool*>(this)->get(handle);
}

void RteInfoPool::destroy(std::int64_t handle) {
    if (handle < 0) return;
    const auto index = static_cast<std::uint32_t>(handle & kIndexMask);
    const auto gen = static_cast<std::uint32_t>(static_cast<std::uint64_t>(handle) >> 32);
    if (index >= slots_.size()) return;
    Slot& s = slots_[index];
    if (!s.used || s.gen != gen) return;
    s.used = false;
    s.info = RteInfo{};
    ++s.gen;
    if (s.gen == 0) s.gen = 1;
    free_.push_back(index);
    if (live_ > 0) --live_;
}

std::int32_t FlowStats::index_of(netaddr::Ipv4Address src, netaddr::Ipv4Address dest) const {
    const auto it = index.find({src.value(), dest.value()});
    if (it == index.end()) return -1;
    return static_cast<std::int32_t>(it->second);
}

FlowStats::Flow& FlowStats::row_for(netaddr::Ipv4Address src, netaddr::Ipv4Address dest, const Flow& fresh) {
    const auto key = std::pair<std::uint32_t, std::uint32_t>{src.value(), dest.value()};
    const auto it = index.find(key);
    if (it != index.end()) return flows[it->second];
    if (flows.size() >= kFlowMaxDimension) return overflow;
    index.emplace(key, flows.size());
    flows.push_back(fresh);
    return flows.back();
}

}  // namespace netlab::ip
