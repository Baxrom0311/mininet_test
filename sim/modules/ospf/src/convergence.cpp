#include "netlab/ospf/convergence.hpp"

#include "netlab/ospf/model.hpp"
#include "netlab/ospf/stats.hpp"

namespace netlab::ospf {

using namespace netlab::process;
using namespace netlab::process::kp;

void convergence_register(OspfModuleData& md) {
    Convergence& c = md.convergence;
    if (c.registered) return;
    c.registered = true;
    c.tau = md.setup.routing_activity_idle_timer;
    if (auto h = op_stat_reg(stat_name::router_convergence_duration, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL)) {
        c.duration = *h;
    }
    if (auto h = op_stat_reg(stat_name::router_convergence_activity, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL)) {
        c.activity = *h;
    }
}

void convergence_close(OspfModuleData& md) {
    Convergence& c = md.convergence;
    if (c.idle()) return;  // a stale timer: the cycle was already closed
    const double now = op_sim_time_sec().value_or(0.0);
    const double end = now - c.tau;
    const double duration = end - c.start_time;
    (void)op_stat_write_t(c.duration, duration, end);
    (void)op_stat_write_t(c.activity, 1.0, c.start_time);
    (void)op_stat_write_t(c.activity, 0.0, end);
    c.durations.push_back(duration);
    c.starts.push_back(c.start_time);
    ++c.cycles;
    c.start_time = Convergence::kIdle;
}

void convergence_trigger(OspfModuleData& md, SimTime activity_time) {
    Convergence& c = md.convergence;
    if (!c.registered) return;
    const double now = op_sim_time_sec().value_or(0.0);
    const double t = activity_time.seconds();
    double at = 0.0;
    if (c.idle()) {
        // A sanity cancel: an interrupt can only be pending while a cycle is open, so anything
        // left here is stale.
        (void)op_ev_cancel_if_valid(c.pending);
        at = (t + c.tau > now) ? t + c.tau : now + c.tau;
        c.start_time = now;
    } else {
        if (op_ev_pending(c.pending).value_or(false)) {
            if (op_ev_time(c.pending).seconds() < t + c.tau) {
                (void)op_ev_cancel(c.pending);
            } else {
                // A later timer is never replaced by an earlier one, and no new cycle began.
                return;
            }
        }
        // See convergence.hpp: the reference arms this one unguarded, which can be in the past.
        at = t + c.tau;
        if (at < now) at = now;
    }
    auto h = op_intrpt_schedule_call(
        at, 0, [](void* arg) { convergence_close(*static_cast<OspfModuleData*>(arg)); }, &md);
    c.pending = h.value_or(Evhandle{});
}

}  // namespace netlab::ospf
