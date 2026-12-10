// The two event-dispatch tables that sit in front of the interface and neighbour FSMs
// (spec-ospf.md sections 5.13 and 6.22), and the creation of the two child processes.
#include <array>

#include "netlab/ospf/processes.hpp"

namespace netlab::ospf {

using namespace netlab::process;
using namespace netlab::process::kp;

namespace {

constexpr auto I = IntfDispatch::Invoke;
constexpr auto T = IntfDispatch::Interrupt;
constexpr auto S = IntfDispatch::Suppress;
constexpr auto W = IntfDispatch::WaitCancelInvoke;
constexpr auto U = IntfDispatch::Undefined;

// Rows are the seven operational states (NOT the eight FSM states), columns the seven events:
// Intf_Up, Wait, Bkup_Seen, Nbr_Change, Loop_Ind, Unloop_Ind, Intf_Down (spec 5.13).
constexpr std::array<std::array<IntfDispatch, kIntfNumEvents>, kIntfNumStates> kIntfTable = {{
    /* Down     */ {I, U, U, S, U, U, S},
    /* Loopback */ {U, U, U, U, U, U, U},
    /* Waiting  */ {S, W, I, S, S, U, I},
    /* Pt_To_Pt */ {S, U, U, S, U, U, I},
    /* DR_Other */ {S, U, U, T, U, U, I},
    /* Backup   */ {S, U, U, T, U, U, I},
    /* DR       */ {S, U, U, T, U, U, I},
}};

constexpr auto NI = NbrDispatch::Invoke;
constexpr auto NR = NbrDispatch::InactiveReset;
constexpr auto NF = NbrDispatch::AdjReform;
constexpr auto NS = NbrDispatch::Suppress;
constexpr auto NU = NbrDispatch::Undefined;

// Rows are the eight neighbour states, columns the thirteen events: Hello_Rcvd, Start,
// Two_Way_Rcvd, Neg_Done, Exchg_Done, Bad_Ls_Req, Load_Done, Adj_OK, Seq_Num_Mismatch,
// One_Way_Rcvd, Kill_Nbr, Inactive_Timer, Ll_Down (spec 6.22).
constexpr std::array<std::array<NbrDispatch, kNbrNumEvents>, kNbrNumStates> kNbrTable = {{
    /* Down     */ {NI, NI, NU, NU, NU, NU, NU, NU, NU, NU, NS, NS, NS},
    /* Attempt  */ {NI, NU, NU, NU, NU, NU, NU, NU, NU, NU, NI, NI, NI},
    /* Init     */ {NR, NS, NI, NU, NU, NU, NU, NU, NU, NS, NI, NI, NI},
    /* Two_Way  */ {NR, NS, NS, NU, NU, NU, NU, NI, NU, NI, NI, NI, NI},
    /* Ex_Start */ {NR, NS, NS, NI, NU, NU, NU, NF, NU, NI, NI, NI, NI},
    /* Exchange */ {NR, NS, NS, NU, NI, NI, NU, NF, NI, NI, NI, NI, NI},
    /* Loading  */ {NR, NS, NS, NU, NU, NI, NI, NF, NI, NI, NI, NI, NI},
    /* Full     */ {NR, NS, NS, NU, NU, NI, NU, NF, NI, NI, NI, NI, NI},
}};

}  // namespace

IntfDispatch interface_dispatch(InterfaceState state, InterfaceEvent event) {
    const auto s = static_cast<std::size_t>(state);
    const auto e = static_cast<std::size_t>(event);
    if (s >= kIntfNumStates || e >= kIntfNumEvents) return IntfDispatch::Undefined;
    return kIntfTable[s][e];
}

NbrDispatch neighbor_dispatch(NeighborState state, NeighborEvent event) {
    const auto s = static_cast<std::size_t>(state);
    const auto e = static_cast<std::size_t>(event);
    if (s >= kNbrNumStates || e >= kNbrNumEvents) return NbrDispatch::Undefined;
    return kNbrTable[s][e];
}

void interface_invoke(OspfInterface& intf, InterfaceEvent event) {
    OspfModuleData* md = intf.router != nullptr ? intf.router->module_data : nullptr;
    if (md != nullptr) {
        if (ospf_tracing(*md, trace_tag::event)) {
            ospf_trace(*md, trace_tag::event,
                       msg::interface_event(intf.interface_address.to_string(), intf.oper_state, event));
        }
    }
    const IntfDispatch d = interface_dispatch(intf.oper_state, event);
    switch (d) {
        case IntfDispatch::Suppress: return;
        case IntfDispatch::Undefined:
            if (md != nullptr) {
                ospf_warn(*md, "invalid_state_event",
                          msg::invalid_interface_state_event(event, intf.oper_state,
                                                             intf.interface_address.to_string()));
            }
            return;
        case IntfDispatch::WaitCancelInvoke:
            (void)op_ev_cancel_if_pending(intf.wait_timer);
            intf.wait_timer = Evhandle{};
            [[fallthrough]];
        case IntfDispatch::Invoke: {
            if (!intf.proc_handle.valid()) return;
            InterfaceInvokeInfo info;
            info.interface_event = event;
            (void)op_pro_invoke(intf.proc_handle, &info);
            return;
        }
        case IntfDispatch::Interrupt: {
            if (!intf.proc_handle.valid()) return;
            // A zero-delay process interrupt: the FSM runs in a later event at the same
            // simulated time, once per queued interrupt (spec 5.13).
            (void)op_intrpt_schedule_process(intf.proc_handle, op_sim_time().value_or(SimTime{}),
                                             static_cast<int>(event));
            return;
        }
    }
}

void neighbor_invoke(OspfNeighbor& nbr, NeighborEvent event) {
    OspfInterface* intf = nbr.interface;
    OspfModuleData* md = (intf != nullptr && intf->router != nullptr) ? intf->router->module_data : nullptr;
    if (md != nullptr) {
        if (ospf_tracing(*md, trace_tag::event)) {
            ospf_trace(*md, trace_tag::event, msg::neighbor_event(nbr.nbr_id.to_string(), nbr.state, event));
        }
    }
    const NbrDispatch d = neighbor_dispatch(nbr.state, event);
    switch (d) {
        case NbrDispatch::Suppress: return;
        case NbrDispatch::Undefined:
            if (md != nullptr) {
                ospf_warn(*md, "invalid_state_event",
                          msg::invalid_neighbor_state_event(event, nbr.state, nbr.nbr_id.to_string()));
            }
            return;
        case NbrDispatch::InactiveReset: neighbor_inactive_reset(nbr); return;
        case NbrDispatch::AdjReform:
            // Enters the FSM only when the adjacency must be torn down (spec 6.22).
            if (neighbor_adj_eval(nbr)) return;
            [[fallthrough]];
        case NbrDispatch::Invoke: {
            if (!nbr.proc_handle.valid()) return;
            NeighborInvokeInfo info;
            info.neighbor_event = event;
            (void)op_pro_invoke(nbr.proc_handle, &info);
            return;
        }
    }
}

bool interface_process_create(OspfInterface& intf, const ip::Iface* f, double reference_bandwidth) {
    const std::string_view model =
        intf.interface_type == InterfaceType::VirtualLink ? OspfVirtualInterfaceProc::kModelName
                                                          : OspfInterfaceProc::kModelName;
    auto h = op_pro_create(model, nullptr);
    if (!h) return false;
    intf.proc_handle = *h;
    InterfaceInvokeInfo info;
    info.interface_ptr = &intf;
    info.ip_interface = f;
    info.reference_bandwidth = reference_bandwidth;
    info.interface_event = InterfaceEvent::IntfDown;
    info.bootstrap = true;
    return op_pro_invoke(intf.proc_handle, &info).has_value();
}

bool neighbor_process_create(OspfNeighbor& nbr) {
    auto h = op_pro_create(OspfNeighborProc::kModelName, nullptr);
    if (!h) return false;
    nbr.proc_handle = *h;
    NeighborInvokeInfo info;
    info.neighbor_ptr = &nbr;
    info.neighbor_addr = nbr.ip_address;
    info.neighbor_priority = nbr.priority;
    info.neighbor_event = NeighborEvent::HelloRcvd;
    info.bootstrap = true;
    return op_pro_invoke(nbr.proc_handle, &info).has_value();
}

}  // namespace netlab::ospf
