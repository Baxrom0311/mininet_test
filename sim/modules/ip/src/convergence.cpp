#include "netlab/ip/convergence.hpp"

namespace netlab::ip {

using namespace netlab::process;
using namespace netlab::process::kp;

double convergence_tau() {
    double tau = kConvergenceTauDefault;
    // A failed get is the reference's `!op_ima_sim_attr_exists`: the fall-back stands.
    (void)op_ima_sim_attr_get("Routing Activity Idle Timer", tau);
    return tau;
}

void convergence_register(Convergence& c, double tau, std::string_view duration_stat,
                          std::string_view activity_stat) {
    if (c.registered) return;
    c.registered = true;
    c.tau = tau;
    if (auto h = op_stat_reg(duration_stat, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL)) c.duration = *h;
    if (auto h = op_stat_reg(activity_stat, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL)) c.activity = *h;
}

void convergence_close(Convergence& c) {
    if (c.idle()) return;  // a stale timer: the cycle was already closed
    // The cycle ended tau before the timer fired, not when it fired: the reference writes at
    // `current_time - OmsI_Convergence_Timer` (:549).
    const SimTime now = op_sim_time().value_or(SimTime{});
    const SimTime end_t = now - SimTime::from_seconds(c.tau);
    const double end = end_t.seconds();
    const double duration = (end_t - c.start).seconds();
    (void)op_stat_write_t(c.duration, duration, end);
    (void)op_stat_write_t(c.activity, 1.0, c.start_time);
    (void)op_stat_write_t(c.activity, 0.0, end);
    c.durations.push_back(duration);
    c.starts.push_back(c.start_time);
    ++c.cycles;
    c.start_time = Convergence::kIdle;
}

void convergence_trigger(Convergence& c, SimTime activity_time) {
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
        c.start = op_sim_time().value_or(SimTime{});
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
        at, 0, [](void* arg) { convergence_close(*static_cast<Convergence*>(arg)); }, &c);
    c.pending = h.value_or(Evhandle{});
}

}  // namespace netlab::ip
