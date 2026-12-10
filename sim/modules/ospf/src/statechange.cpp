// The two state-change functions and their side effects (spec-ospf.md sections 5.10 and 6.10).
#include <utility>

#include "netlab/ospf/processes.hpp"

namespace netlab::ospf {

using namespace netlab::process;
using namespace netlab::process::kp;

namespace {

void schedule_lazy(OspfInterface& intf, int code) {
    const double delay = intf.interface_type == InterfaceType::Manet ? 0.5 : 0.0;
    (void)op_ev_cancel_if_pending(intf.lsa_generation_event);
    const double at = op_sim_time_sec().value_or(0.0) + delay;
    auto h = op_intrpt_schedule_call(
        at, code,
        [](void* arg) {
            auto* i = static_cast<OspfInterface*>(arg);
            lsa_lazy_generate(*i, kIntfLsaOriginateCode);
        },
        &intf);
    intf.lsa_generation_event = h.value_or(Evhandle{});
}

bool lazy_interface(const OspfInterface& intf) {
    return intf.interface_type == InterfaceType::PtToPt || intf.interface_type == InterfaceType::Manet;
}

// The immediate-origination branch: the area's router-LSA, the network-LSA when this interface
// is the DR, then one flood.
void originate_immediately(OspfInterface& intf) {
    OspfArea* area = intf.parent_area;
    if (area == nullptr) return;
    std::vector<LsaRef> flood;
    (void)area_router_links_lsa_originate(*area, flood, false);
    if (intf.oper_state == InterfaceState::Dr) (void)interface_network_links_originate(intf, flood, false);
    if (flood.empty()) return;
    FloodContext ctx;
    ctx.self_orig = true;
    ctx.originated_intf = &intf;
    area_flood(*area, std::move(flood), ctx);
}

}  // namespace

void interface_state_change(OspfInterface& intf, InterfaceState new_state, InterfaceEvent event) {
    (void)event;
    const InterfaceState old_state = intf.oper_state;
    const bool trigger = (old_state != new_state) || (intf.dr_id != intf.prev_dr_id);
    intf.oper_state = new_state;
    // Spec 5.10: the trace line sits inside the two mutually exclusive trigger branches, so a
    // `DR Other -> Calc DR -> DR Other` self-loop -- which every Nbr_Change with an unchanged DR
    // produces -- leaves no trace line and no history entry. The recorded state sequence of a
    // DR-Other interface on a busy segment is otherwise longer than the reference's.
    if (!trigger) return;
    if (intf.router != nullptr && intf.router->module_data != nullptr) {
        OspfModuleData& md = *intf.router->module_data;
        if (ospf_tracing(md, trace_tag::state)) {
            ospf_trace(md, trace_tag::state,
                       msg::interface_state_change(intf.interface_address.to_string(), old_state, new_state));
        }
        if (md.setup.record_history) {
            intf.state_history.push_back(new_state);
            intf.state_times.push_back(op_sim_time().value_or(SimTime{}));
        }
    }
    if (lazy_interface(intf)) {
        schedule_lazy(intf, kIntfLsaOriginateCode);
        return;
    }
    originate_immediately(intf);
}

void neighbor_state_change(OspfNeighbor& nbr, NeighborState new_state, NeighborEvent event) {
    OspfInterface& intf = *nbr.interface;
    const NeighborState old_state = nbr.state;
    nbr.state = new_state;
    if (intf.router != nullptr && intf.router->module_data != nullptr) {
        OspfModuleData& md = *intf.router->module_data;
        if (ospf_tracing(md, trace_tag::state)) {
            ospf_trace(md, trace_tag::state,
                       msg::neighbor_state_change(nbr.nbr_id.to_string(), old_state, new_state, event));
        }
        if (md.setup.record_history) nbr.state_history.push_back(new_state);
    }

    // 1. Interface notification: did the state cross the Init boundary in either direction?
    const bool crossed = (old_state <= NeighborState::Init && new_state > NeighborState::Init) ||
                         (old_state > NeighborState::Init && new_state <= NeighborState::Init);
    if (crossed && intf.interface_type != InterfaceType::Manet) {
        interface_invoke(intf, InterfaceEvent::NbrChange);
    }

    // 2. Router-LSA origination when the state changed and either end of the change is Full.
    if (new_state == old_state) return;
    if (new_state != NeighborState::Full && old_state != NeighborState::Full) return;
    if (lazy_interface(intf)) {
        if (event == NeighborEvent::KillNbr) return;  // the interface FSM handles that case
        if (op_ev_valid(intf.lsa_generation_event) && op_ev_pending(intf.lsa_generation_event).value_or(false)) {
            return;  // one is already pending
        }
        const double delay = intf.interface_type == InterfaceType::Manet ? 0.5 : 0.0;
        const double at = op_sim_time_sec().value_or(0.0) + delay;
        auto h = op_intrpt_schedule_call(
            at, kNbrLsaOriginateCode,
            [](void* arg) {
                auto* i = static_cast<OspfInterface*>(arg);
                lsa_lazy_generate(*i, kNbrLsaOriginateCode);
            },
            &intf);
        intf.lsa_generation_event = h.value_or(Evhandle{});
        return;
    }
    // The immediate branch: this area, and the transit area as well when the neighbour is a
    // virtual-link endpoint.
    OspfArea* area = intf.parent_area;
    if (area == nullptr) return;
    std::vector<LsaRef> flood;
    (void)area_router_links_lsa_originate(*area, flood, false);
    // Spec 10.8: a virtual-link endpoint also re-originates the transit area's router-LSA -- but
    // it goes into the SAME list, and the one flood that follows walks the interfaces of this
    // interface's own area, which for a virtual interface is the backbone. The transit-area LSA
    // therefore leaves through the backbone's interfaces, not the transit area's. That is the
    // reference model's single `ospf_area_flood` call site and it is reproduced deliberately;
    // the RFC-correct scope would be the transit area (spec 20.7).
    if (intf.is_virtual() && intf.vlink != nullptr && intf.vlink->transit_area != nullptr) {
        (void)area_router_links_lsa_originate(*intf.vlink->transit_area, flood, false);
    }
    if (intf.oper_state == InterfaceState::Dr) (void)interface_network_links_originate(intf, flood, false);
    if (!flood.empty()) {
        FloodContext ctx;
        ctx.self_orig = true;
        ctx.originated_intf = &intf;
        area_flood(*area, flood, ctx);
    }
    // The MPLS/TE significant-change registration is nested here in the reference model; MPLS is
    // out of scope for this module (spec 17.6), so the hook is a documented no-op and the
    // SIG_CHANGE arc of spec 6.4 is never taken.
}

}  // namespace netlab::ospf
