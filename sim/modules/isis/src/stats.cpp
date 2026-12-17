#include "netlab/isis/stats.hpp"

namespace netlab::isis {

using namespace netlab::process;
using namespace netlab::process::kp;

namespace {

Stathandle reg(std::string_view name, StatScope scope) {
    return op_stat_reg(name, OPC_STAT_INDEX_NONE, scope).value_or(Stathandle{});
}

void write_rate(const Stathandle& h, double v, SimTime now) {
    if (!op_stat_valid(h)) return;
    (void)op_stat_write_t(h, v, now);
    (void)op_stat_write_t(h, 0.0, now);
}

}  // namespace

void Stats::register_all(bool write_traffic_stats) {
    write_traffic = write_traffic_stats;
    traffic_sent = reg(stat_name::traffic_sent, OPC_STAT_LOCAL);
    global_traffic_sent = reg(stat_name::traffic_sent, OPC_STAT_GLOBAL);
    traffic_received = reg(stat_name::traffic_received, OPC_STAT_LOCAL);
    proc_traffic_sent = reg(stat_name::proc_traffic_sent, OPC_STAT_LOCAL);
    proc_traffic_received = reg(stat_name::proc_traffic_received, OPC_STAT_LOCAL);
    router_convergence_duration = reg(stat_name::router_convergence_duration, OPC_STAT_LOCAL);
    router_convergence_activity = reg(stat_name::router_convergence_activity, OPC_STAT_LOCAL);
    network_convergence_duration = reg(stat_name::network_convergence_duration, OPC_STAT_GLOBAL);
    network_convergence_activity = reg(stat_name::network_convergence_activity, OPC_STAT_GLOBAL);
    quiet_period = kConvergenceQuietDefault;
    if (op_ima_sim_attr_exists(kConvergenceQuietAttr).value_or(false)) {
        quiet_period = op_ima_sim_attr_get_dbl(kConvergenceQuietAttr).value_or(kConvergenceQuietDefault);
    }
}

void Stats::count_sent(std::uint64_t bits) {
    bits_sent += bits;
    if (!write_traffic) return;
    const SimTime now = op_sim_time().value_or(SimTime{});
    const auto v = static_cast<double>(bits);
    write_rate(traffic_sent, v, now);
    write_rate(global_traffic_sent, v, now);
    write_rate(proc_traffic_sent, v, now);
}

void Stats::count_received(std::uint64_t bits) {
    bits_received += bits;
    if (!write_traffic) return;
    const SimTime now = op_sim_time().value_or(SimTime{});
    const auto v = static_cast<double>(bits);
    write_rate(traffic_received, v, now);
    write_rate(proc_traffic_received, v, now);
}

void Stats::convergence_trigger(std::optional<SimTime> at) {
    const SimTime now = op_sim_time().value_or(SimTime{});
    // The LSP-install trigger carries OmsC_Convergence_Undef_Time, i.e. "something disturbed the
    // database" with no time of its own; we stamp it with the current time, which is when it
    // happened.
    const SimTime when = at.value_or(now);
    if (!cycle_open) {
        cycle_open = true;
        cycle_start = when;
        if (op_stat_valid(router_convergence_activity)) {
            (void)op_stat_write_t(router_convergence_activity, 1.0, when);
        }
        if (op_stat_valid(network_convergence_activity)) {
            (void)op_stat_write_t(network_convergence_activity, 1.0, when);
        }
    }
    last_activity = when;
    // Re-arm the quiet-period check; the previous one is cancelled so that only the last
    // activity closes the cycle.
    if (op_ev_valid(close_check) && op_ev_pending(close_check).value_or(false)) {
        (void)op_ev_cancel(close_check);
    }
    const SimTime deadline = now + SimTime::from_seconds(quiet_period);
    auto ev = op_intrpt_schedule_call(deadline, 0, [](void* arg) { Stats::close_cycle(arg); }, this);
    if (ev) close_check = *ev;
}

void Stats::close_cycle(void* arg) {
    auto* s = static_cast<Stats*>(arg);
    if (s == nullptr || !s->cycle_open) return;
    s->cycle_open = false;
    ++s->cycles_closed;
    const double duration = static_cast<double>((s->last_activity - s->cycle_start).ps()) / 1e12;
    if (op_stat_valid(s->router_convergence_activity)) {
        (void)op_stat_write_t(s->router_convergence_activity, 0.0, s->last_activity);
    }
    if (op_stat_valid(s->network_convergence_activity)) {
        (void)op_stat_write_t(s->network_convergence_activity, 0.0, s->last_activity);
    }
    if (op_stat_valid(s->router_convergence_duration)) {
        (void)op_stat_write_t(s->router_convergence_duration, duration, s->last_activity);
    }
    if (op_stat_valid(s->network_convergence_duration)) {
        (void)op_stat_write_t(s->network_convergence_duration, duration, s->last_activity);
    }
}

}  // namespace netlab::isis
