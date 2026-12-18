#include "netlab/ospf/convergence.hpp"

#include "netlab/ospf/model.hpp"
#include "netlab/ospf/stats.hpp"

namespace netlab::ospf {

// OSPF's part of the shared package: its own two statistic names and its own `tau`. The semantics
// live in netlab/ip/convergence.cpp.
void convergence_register(OspfModuleData& md) {
    netlab::ip::convergence_register(md.convergence, md.setup.routing_activity_idle_timer,
                                     stat_name::router_convergence_duration,
                                     stat_name::router_convergence_activity);
}

void convergence_close(OspfModuleData& md) { netlab::ip::convergence_close(md.convergence); }

void convergence_trigger(OspfModuleData& md, SimTime activity_time) {
    netlab::ip::convergence_trigger(md.convergence, activity_time);
}

}  // namespace netlab::ospf
