#include "netlab/bgp/stats.hpp"

namespace netlab::bgp {

using namespace netlab::process;
using namespace netlab::process::kp;

namespace {

// The order is the reference's registration order: the two bits/sec statistics, then the two
// packets/sec families index by index, then the policy counter, then the two global statistics.
constexpr StatRegistration kRows[] = {
    {stat_name::traffic_sent_bits, kStatIndexNone, StatScope::Local, ""},
    {stat_name::traffic_rcvd_bits, kStatIndexNone, StatScope::Local, ""},
    {stat_name::traffic_sent_pkts, BGPC_TRAF_STAT_INDEX_TOTAL, StatScope::Local, "Traffic Sent (packets/sec)"},
    {stat_name::traffic_rcvd_pkts, BGPC_TRAF_STAT_INDEX_TOTAL, StatScope::Local, "Traffic Received (packets/sec)"},
    {stat_name::traffic_sent_pkts, BGPC_TRAF_STAT_INDEX_UPDATES, StatScope::Local, "Updates Sent (packets/sec)"},
    {stat_name::traffic_rcvd_pkts, BGPC_TRAF_STAT_INDEX_UPDATES, StatScope::Local, "Updates Received (packets/sec)"},
    {stat_name::traffic_sent_pkts, BGPC_TRAF_STAT_INDEX_NOTIFS, StatScope::Local,
     "Notification Messages Sent (packets/sec)"},
    {stat_name::traffic_rcvd_pkts, BGPC_TRAF_STAT_INDEX_NOTIFS, StatScope::Local,
     "Notification Messages Received (packets/sec)"},
    {stat_name::traffic_sent_pkts, BGPC_TRAF_STAT_INDEX_KEEPALIVES, StatScope::Local,
     "Keepalive Messages Sent (packets/sec)"},
    {stat_name::traffic_rcvd_pkts, BGPC_TRAF_STAT_INDEX_KEEPALIVES, StatScope::Local,
     "Keepalive Messages Received (packets/sec)"},
    {stat_name::policy_discards, kStatIndexNone, StatScope::Local, ""},
    {stat_name::traffic_sent_bits, kStatIndexNone, StatScope::Global, ""},
    {stat_name::traffic_rcvd_bits, kStatIndexNone, StatScope::Global, ""},
};

}  // namespace

std::span<const StatRegistration> stat_registrations() { return std::span<const StatRegistration>(kRows); }

int Stats::index_of(PacketType t) {
    switch (t) {
        case PacketType::Update: return BGPC_TRAF_STAT_INDEX_UPDATES;
        case PacketType::Notification: return BGPC_TRAF_STAT_INDEX_NOTIFS;
        case PacketType::KeepAlive: return BGPC_TRAF_STAT_INDEX_KEEPALIVES;
        // There is no per-type statistic for OPEN: it is counted only in the totals (16.1).
        case PacketType::Open:
        case PacketType::None: break;
    }
    return kStatIndexNone;
}

KpStatus Stats::register_all() {
    if (registered_) return {};
    const auto reg = [](const StatRegistration& r) -> KpResult<Stathandle> {
        auto h = op_stat_reg(r.name, r.index, r.scope);
        if (!h) return h;
        if (!r.display.empty()) {
            if (auto st = op_stat_rename(*h, r.display); !st) return kp_fail(st.error());
        }
        return h;
    };
    for (const StatRegistration& r : kRows) {
        auto h = reg(r);
        if (!h) return kp_fail(h.error());
        if (r.scope == StatScope::Global) {
            if (r.name == stat_name::traffic_sent_bits) {
                global_sent_bits_ = *h;
            } else {
                global_rcvd_bits_ = *h;
            }
            continue;
        }
        if (r.name == stat_name::traffic_sent_bits) {
            sent_bits_ = *h;
        } else if (r.name == stat_name::traffic_rcvd_bits) {
            rcvd_bits_ = *h;
        } else if (r.name == stat_name::policy_discards) {
            policy_discards_ = *h;
        } else if (r.name == stat_name::traffic_sent_pkts) {
            sent_pkts_[static_cast<std::size_t>(r.index)] = *h;
        } else {
            rcvd_pkts_[static_cast<std::size_t>(r.index)] = *h;
        }
    }
    registered_ = true;
    return {};
}

void Stats::pulse(const std::optional<Stathandle>& h, double v) {
    if (!h) return;
    // 16.5: the value, then 0.0, both at the current simulated time.
    (void)op_stat_write(*h, v);
    (void)op_stat_write(*h, 0.0);
    writes_ += 2;
}

void Stats::traffic_sent(std::uint64_t bits, PacketType type) {
    const auto b = static_cast<double>(bits);
    pulse(sent_bits_, b);
    pulse(global_sent_bits_, b);
    pulse(sent_pkts_[BGPC_TRAF_STAT_INDEX_TOTAL], 1.0);
    const int idx = index_of(type);
    if (idx != kStatIndexNone) pulse(sent_pkts_[static_cast<std::size_t>(idx)], 1.0);
}

void Stats::traffic_received(std::uint64_t bits, PacketType type) {
    const auto b = static_cast<double>(bits);
    pulse(rcvd_bits_, b);
    pulse(global_rcvd_bits_, b);
    pulse(rcvd_pkts_[BGPC_TRAF_STAT_INDEX_TOTAL], 1.0);
    const int idx = index_of(type);
    if (idx != kStatIndexNone) pulse(rcvd_pkts_[static_cast<std::size_t>(idx)], 1.0);
}

void Stats::policy_discard() { pulse(policy_discards_, 1.0); }

}  // namespace netlab::bgp
