#include "netlab/mpls/cspf.hpp"

#include <algorithm>
#include <limits>

namespace netlab::mpls {

double te_link_cost(const TeLink& link) {
    if (link.te_link_cost.has_value()) return *link.te_link_cost;
    // Unspecified: use the normal IGP link cost, which OSPF derives from the link rate.
    if (link.bandwidth <= 0) return 1.0;
    const double cost = kTeCostReferenceBandwidth / link.bandwidth;
    return cost < 1.0 ? 1.0 : cost;
}

void CspfGraph::add_link(TeLink link) {
    if (link.reservable == 0 && link.bandwidth > 0) link.reservable = link.bandwidth;
    const std::size_t index = links_.size();
    out_[link.from_node].push_back(index);
    links_.push_back(std::move(link));
}

void CspfGraph::add_duplex(const TeLink& link) {
    add_link(link);
    TeLink back = link;
    std::swap(back.from_node, back.to_node);
    std::swap(back.from_addr, back.to_addr);
    add_link(back);
}

void CspfGraph::set_link_state(std::string_view from, std::string_view to, bool up) {
    for (TeLink& l : links_) {
        if ((l.from_node == from && l.to_node == to) || (l.from_node == to && l.to_node == from)) l.up = up;
    }
}

void CspfGraph::set_reservable(std::string_view from, std::string_view to, double reservable) {
    for (TeLink& l : links_) {
        if (l.from_node == from && l.to_node == to) l.reservable = reservable;
    }
}

bool CspfGraph::admits(const TeLink& l, const ConstraintInfo& c) const {
    if (!l.up) return false;
    if (c.bandwidth > 0 && l.reservable < c.bandwidth) return false;
    if (!rc_constraint_conformance_check(l.resource_classes, c.include_rc_bit_stream, c.exclude_rc_bit_stream)) {
        return false;
    }
    return true;
}

std::vector<std::string> CspfGraph::compute(std::string_view src, std::string_view dst, const ConstraintInfo& c,
                                            CspfMetric metric) const {
    constexpr double kInf = std::numeric_limits<double>::infinity();
    last_cost_ = kInf;
    if (links_.empty()) return {};

    // Ordered maps throughout: the relaxation order, and therefore the path chosen among equals,
    // is a pure function of the graph's contents.
    std::map<std::string, double, std::less<>> dist;
    std::map<std::string, double, std::less<>> delay_sum;
    std::map<std::string, std::size_t, std::less<>> hops;
    std::map<std::string, std::string, std::less<>> prev;
    std::map<std::string, bool, std::less<>> done;
    for (const TeLink& l : links_) {
        dist.try_emplace(l.from_node, kInf);
        dist.try_emplace(l.to_node, kInf);
    }
    auto s = dist.find(src);
    if (s == dist.end() || dist.find(dst) == dist.end()) return {};
    s->second = 0;
    delay_sum[std::string(src)] = 0;
    hops[std::string(src)] = 0;

    while (true) {
        std::string best;
        double best_d = kInf;
        for (const auto& [node, d] : dist) {
            if (done[node] || d >= best_d) continue;
            best = node;
            best_d = d;
        }
        if (best.empty()) break;
        done[best] = true;
        if (best == dst) break;
        auto it = out_.find(best);
        if (it == out_.end()) continue;
        for (std::size_t index : it->second) {
            const TeLink& l = links_[index];
            if (!admits(l, c)) continue;
            const std::size_t next_hops = hops[best] + 1;
            if (c.max_hop_count > 0 && next_hops > static_cast<std::size_t>(c.max_hop_count)) continue;
            const double next_delay = delay_sum[best] + l.delay;
            if (c.delay > 0 && next_delay > c.delay) continue;
            const double weight = metric == CspfMetric::CspfC_Metric_Delay ? l.delay : te_link_cost(l);
            const double cand = best_d + weight;
            double& target = dist[l.to_node];
            if (cand < target) {
                target = cand;
                prev[l.to_node] = best;
                delay_sum[l.to_node] = next_delay;
                hops[l.to_node] = next_hops;
            }
        }
    }

    auto d = dist.find(dst);
    if (d == dist.end() || d->second == kInf) return {};
    last_cost_ = d->second;
    std::vector<std::string> path;
    std::string node(dst);
    while (node != src) {
        path.push_back(node);
        auto p = prev.find(node);
        if (p == prev.end()) return {};
        node = p->second;
    }
    std::reverse(path.begin(), path.end());
    return path;
}



std::optional<netaddr::Ipv4Address> CspfGraph::address_of(std::string_view node) const {
    for (const TeLink& l : links_) {
        if (l.to_node == node) return l.to_addr;
    }
    for (const TeLink& l : links_) {
        if (l.from_node == node) return l.from_addr;
    }
    return std::nullopt;
}

}  // namespace netlab::mpls
