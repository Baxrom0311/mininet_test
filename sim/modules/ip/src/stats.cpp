#include "netlab/ip/stats.hpp"

#include "netlab/process/kp.hpp"

namespace netlab::ip {

using namespace netlab::process;
using namespace netlab::process::kp;

namespace {
Stathandle reg(std::string_view name, int index, StatScope scope) {
    return op_stat_reg(name, index, scope).value_or(Stathandle{});
}
}  // namespace

void register_statistics(ModuleData& md) {
    IpStats& s = md.stats;
    s.traffic_sent = reg(stat_name::traffic_sent, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
    s.mcast_sent = reg(stat_name::mcast_sent, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
    s.bcast_sent = reg(stat_name::bcast_sent, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
    s.traffic_received = reg(stat_name::traffic_received, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
    s.mcast_received = reg(stat_name::mcast_received, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
    s.bcast_received = reg(stat_name::bcast_received, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
    s.traffic_dropped = reg(stat_name::traffic_dropped, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
    s.traffic_dropped_global = reg(stat_name::traffic_dropped, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL);
    s.mcast_dropped_pkts = reg(stat_name::mcast_dropped_pkts, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
    s.mcast_dropped_bits = reg(stat_name::mcast_dropped_bits, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
    s.processing_delay = reg(stat_name::processing_delay, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
    s.hops_dest = reg(stat_name::hops_dest, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
    s.hops_src = reg(stat_name::hops_src, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
    s.hops_global = reg(stat_name::hops_global, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL);
    // Dimension 0 is the presence probe the model registers up front (spec 17.1).
    s.ete_probe = reg(stat_name::ete_delay, 0, OPC_STAT_LOCAL);
    s.ete_var_probe = reg(stat_name::ete_variation, 0, OPC_STAT_LOCAL);
    s.car_in_pkts = reg(stat_name::car_in_pkts, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
    s.car_in_bits = reg(stat_name::car_in_bits, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
    s.car_out_pkts = reg(stat_name::car_out_pkts, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
    s.car_out_bits = reg(stat_name::car_out_bits, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
    s.rt_additions = reg(stat_name::rt_additions, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
    s.rt_deletions = reg(stat_name::rt_deletions, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
    s.rt_hop_updates = reg(stat_name::rt_hop_updates, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
    s.rt_total_updates = reg(stat_name::rt_total_updates, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
    s.rt_size = reg(stat_name::rt_size, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
    s.rt_between = reg(stat_name::rt_between, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
}

void wire_fib_statistics(ModuleData& md) {
    ModuleData* p = &md;
    md.fib.set_stat_sink([p](FibStat which, double value) {
        const IpStats& s = p->stats;
        switch (which) {
            case FibStat::RouteAdditions: (void)op_stat_write(s.rt_additions, value); break;
            case FibStat::RouteDeletions: (void)op_stat_write(s.rt_deletions, value); break;
            case FibStat::NextHopUpdates: (void)op_stat_write(s.rt_hop_updates, value); break;
            case FibStat::TotalUpdates: (void)op_stat_write(s.rt_total_updates, value); break;
            case FibStat::Size: (void)op_stat_write(s.rt_size, value); break;
            case FibStat::TimeBetweenUpdates: (void)op_stat_write(s.rt_between, value); break;
        }
    });
    md.fib.set_clock([] { return op_sim_time().value_or(SimTime{}); });
}

}  // namespace netlab::ip
