// `ospf_neighbor_v2`: the neighbour FSM, the database-exchange sequence and the three
// per-neighbour timers (spec-ospf.md section 6).
#include <utility>

#include "netlab/ospf/processes.hpp"

namespace netlab::ospf {

using namespace netlab::process;
using namespace netlab::process::kp;

// ---- the timers (spec 6.8, 6.11) --------------------------------------------------------------
namespace {

Evhandle inactive_timer_arm(OspfNeighbor& nbr) {
    OspfInterface& intf = *nbr.interface;
    const double at = op_sim_time_sec().value_or(0.0) + intf.router_dead_interval;  // no jitter
    auto h = op_intrpt_schedule_call(
        at, 0,
        [](void* arg) {
            auto* n = static_cast<OspfNeighbor*>(arg);
            n->inactive_timer = Evhandle{};
            n->went_down = op_sim_time().value_or(SimTime{});
            neighbor_invoke(*n, NeighborEvent::InactiveTimer);
        },
        &nbr);
    return h.value_or(Evhandle{});
}

}  // namespace

// Spec 6.8: the two entry points differ, and the difference is observable. This one is the `Down`
// exit executive's: it arms the timer with no simulation-efficiency test at all, so a neighbour
// that first leaves `Down` within RouterDeadInterval of `OSPF Stop Time` still gets an inactivity
// timer and is still torn down at its expiry.
void neighbor_inactive_timer_start(OspfNeighbor& nbr) {
    nbr.last_hello = SimTime::from_seconds(op_sim_time_sec().value_or(0.0));
    nbr.inactive_timer = inactive_timer_arm(nbr);
}

// And this one is the `Hello_Rcvd` dispatch cell's: it cancels any pending timer first and does
// carry the efficiency guard, so once the stop time is in reach no further timer is armed.
void neighbor_inactive_reset(OspfNeighbor& nbr) {
    OspfInterface& intf = *nbr.interface;
    OspfModuleData& md = *intf.router->module_data;
    (void)op_ev_cancel_if_pending(nbr.inactive_timer);
    nbr.inactive_timer = Evhandle{};
    const double now = op_sim_time_sec().value_or(0.0);
    const double at = now + intf.router_dead_interval;
    nbr.last_hello = SimTime::from_seconds(now);
    if (md.sim_efficiency && at >= md.stop_time) return;
    nbr.inactive_timer = inactive_timer_arm(nbr);
}

void neighbor_message_rxmt(OspfNeighbor& nbr) {
    OspfInterface& intf = *nbr.interface;
    nbr.rxmt_timer = Evhandle{};
    if (!nbr.last_message) return;
    auto copy = op_pk_copy(*nbr.last_message);
    if (!copy) return;
    // `rxmt_message = true` keeps the timer running until the message is acknowledged, and
    // `is_retransmission = true` puts the packet in the Retransmission series rather than in its
    // own message type's series -- this resend of the stored Database Description / LS Request
    // copy is the reference model's only write site for those two statistics (spec 14.3).
    (void)intf;
    neighbor_message_send(nbr, std::move(*copy), true, true);
}

void neighbor_lsa_rxmt(OspfNeighbor& nbr) {
    OspfInterface& intf = *nbr.interface;
    OspfRouter& router = *intf.router;
    OspfModuleData& md = *router.module_data;
    nbr.lsa_rxmt_timer = Evhandle{};
    const double now = op_sim_time_sec().value_or(0.0);
    const double next = now + ospf_uniform(nbr.rng, 1.0) + intf.retransmit_interval;
    // Spec 6.11: with efficiency on and the stop time reached the timer is NOT re-armed.
    if (md.sim_efficiency && next >= md.stop_time) return;

    std::size_t index = 0;
    const std::size_t num = nbr.ls_transmit_list.size();
    while (index < num) {
        std::vector<Lsa> batch;
        std::size_t ctr = index;
        for (; ctr < num; ++ctr) {
            const LsaRef& ref = nbr.ls_transmit_list[ctr];
            if (!ref) continue;
            Lsa& lsa = *ref;
            if (!((now - lsa.timestamp.seconds()) > intf.retransmit_interval)) continue;  // strict >
            if (!batch.empty()) {
                const auto mtu_bits = static_cast<std::int64_t>(intf.mtu) * 8;
                const auto have = static_cast<std::int64_t>(ls_update_size_bits(batch));
                const auto need = static_cast<std::int64_t>(lsa.size_bits());
                if (have > mtu_bits - need) break;
            }
            if (lsa.header.age != kMaxAge) lsa.header.age += static_cast<int>(intf.transmit_delay);
            ++lsa.header.num_retrans;
            batch.push_back(lsa);
            ++nbr.retransmitted_lsas;
            const OspfArea* area = intf.parent_area;
            if (area != nullptr && area->area_index < kMaxAreaStat) {
                write_rate(md.stats.lsa_rxmt[area->area_index], 1.0);
            }
            if (ospf_tracing(md, trace_tag::lsa_rxmt)) {
                ospf_trace(md, trace_tag::lsa_rxmt,
                           msg::lsa_retransmitted(md.node_name, intf.interface_address.to_string(),
                                                  lsa.header.sequence_num, nbr.nbr_id.to_string()));
            }
        }
        if (!batch.empty()) {
            LsUpdateFields f;
            f.hdr.router_id = router.router_id;
            f.hdr.area_id = intf.parent_area != nullptr ? intf.parent_area->area_id : Ipv4Address{};
            f.hdr.ospf_version = intf.ospf_version;
            f.hdr.instance_id = router.instance_id;
            f.lsas = std::move(batch);
            if (auto pk = build_ls_update(f)) {
                // Spec 14.3: a retransmitted LS Update is counted as ordinary LS Update
                // (Unicast) traffic -- the per-area `LSA Retransmission Rate` written above is
                // the only retransmission statistic this path touches.
                // Sent with rxmt_message = false: only the periodic timer drives it.
                neighbor_message_send(nbr, std::move(*pk), false);
            }
        }
        index = ctr + 1;
    }
    auto h = op_intrpt_schedule_call(
        next, 0, [](void* arg) { neighbor_lsa_rxmt(*static_cast<OspfNeighbor*>(arg)); }, &nbr);
    nbr.lsa_rxmt_timer = h.value_or(Evhandle{});
}

void neighbor_send_dd(OspfNeighbor& nbr, int flags, const std::vector<LsaHeader>& headers, bool rxmt) {
    OspfInterface& intf = *nbr.interface;
    DbaseDescFields f;
    f.hdr.router_id = intf.router->router_id;
    f.hdr.area_id = intf.parent_area != nullptr ? intf.parent_area->area_id : Ipv4Address{};
    f.hdr.ospf_version = intf.ospf_version;
    f.hdr.instance_id = intf.router->instance_id;
    const bool normal = intf.parent_area != nullptr && intf.parent_area->normal();
    f.options = normal ? msg_option::kExt : 0;
    f.ims_bits = nbr.master_status ? (flags | dd_flag::kMaster) : flags;
    f.sequence_number = nbr.sequence_num;
    f.headers = headers;
    auto pk = build_dbase_desc(f);
    if (!pk) return;
    neighbor_message_send(nbr, std::move(*pk), rxmt);
}

// ---- the FSM table (spec 6.1, 6.4) ------------------------------------------------------------
const FsmDef& OspfNeighborProc::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = std::string(kModelName);
        d.initial = "Bootstrap";
        // The reference model labels both state 2 and state 9 `Init`; our engine needs distinct
        // names, so the bootstrap state is `Bootstrap` here (sim/docs/ospf.md).
        d.states = {
            {"Down", false, "down_enter", "down_exit", "the neighbour is down; teardown on entry"},
            {"Attempt", false, "attempt_enter", "refresh", "an NBMA neighbour we are polling"},
            {"Init", false, "init_enter", "refresh", "a Hello was seen but it does not list us"},
            {"2-Way", false, "two_way_enter", "refresh", "bidirectional, no adjacency"},
            {"DetAdj", true, "", "", "decides whether an adjacency must be formed"},
            {"ExStart", false, "ex_start_enter", "refresh", "master/slave negotiation"},
            {"Exchng", false, "exchange_enter", "refresh", "database description exchange"},
            {"Loading", false, "loading_enter", "refresh", "requesting the LSAs we still need"},
            {"Full", false, "full_enter", "refresh", "the databases are synchronised"},
            {"Bootstrap", true, "bootstrap_enter", "", "process bootstrap"},
        };
        d.transitions = {
            {"Down", "Attempt", "START", "", "tr_23"},
            {"Down", "Init", "HELLO_RECEIVED", "", "tr_24"},
            {"Down", "Down", "default", "", "tr_down_stay"},
            {"Attempt", "Init", "HELLO_RECEIVED", "", "tr_25"},
            {"Attempt", "Down", "NEIGHBOR_DOWN", "", "tr_143"},
            {"Attempt", "Attempt", "default", "", "tr_att_stay"},
            {"Init", "DetAdj", "TWO_WAY_RCVD", "", "tr_26"},
            {"Init", "Down", "NEIGHBOR_DOWN", "", "tr_144"},
            {"Init", "Init", "default", "", "tr_init_stay"},
            {"2-Way", "DetAdj", "ADJ_OK", "", "tr_40"},
            {"2-Way", "Init", "ONE_WAY_RCVD", "", "tr_74"},
            {"2-Way", "Down", "NEIGHBOR_DOWN", "", "tr_147"},
            {"2-Way", "2-Way", "default", "", "tr_2way_stay"},
            {"DetAdj", "ExStart", "FORM_ADJ", "", "tr_66"},
            {"DetAdj", "2-Way", "NOT_FORM_ADJ", "", "tr_68"},
            {"ExStart", "Exchng", "NEG_DONE", "", "tr_29"},
            {"ExStart", "Init", "ONE_WAY_RCVD", "", "tr_76"},
            {"ExStart", "2-Way", "ADJ_TEARDOWN", "adj_tear", "tr_78"},
            {"ExStart", "Down", "NEIGHBOR_DOWN", "", "tr_145"},
            {"ExStart", "ExStart", "default", "", "tr_exstart_stay"},
            {"Exchng", "Loading", "EXCHG_DONE_REQ_PENDING", "", "tr_44"},
            {"Exchng", "ExStart", "ADJ_RESET", "", "tr_50"},
            {"Exchng", "Init", "ONE_WAY_RCVD", "", "tr_64"},
            {"Exchng", "Full", "EXCHG_DONE_NO_REQ", "", "tr_85"},
            {"Exchng", "2-Way", "ADJ_TEARDOWN", "adj_tear", "tr_87"},
            {"Exchng", "Down", "NEIGHBOR_DOWN", "", "tr_149"},
            {"Exchng", "Exchng", "default", "", "tr_exchng_stay"},
            {"Loading", "2-Way", "ADJ_TEARDOWN", "adj_tear", "tr_46"},
            {"Loading", "Full", "LOAD_DONE", "", "tr_58"},
            {"Loading", "ExStart", "ADJ_RESET", "", "tr_70"},
            {"Loading", "Init", "ONE_WAY_RCVD", "", "tr_72"},
            {"Loading", "Down", "NEIGHBOR_DOWN", "", "tr_148"},
            {"Loading", "Loading", "default", "", "tr_loading_stay"},
            {"Full", "Init", "ONE_WAY_RCVD", "", "tr_80"},
            {"Full", "ExStart", "ADJ_RESET", "", "tr_81"},
            {"Full", "2-Way", "ADJ_TEARDOWN", "adj_tear", "tr_83"},
            {"Full", "Full", "SIG_CHANGE", "lsa_regenerate", "tr_136"},
            {"Full", "Down", "NEIGHBOR_DOWN", "", "tr_146"},
            {"Full", "Full", "default", "", "tr_full_stay"},
            {"Bootstrap", "Down", "default", "", "tr_140"},
        };
        // Our own state, in our own names and types -- the convention is in
        // sim/docs/model-authoring.md: this field describes what the class actually holds,
        // never a transliteration of the reference's declarations.
        d.state_vars = {"OspfNeighbor* nbr_",
                        "NeighborEvent event_"};
        d.doc = "OSPFv2 neighbour state machine and database exchange.";
        return d;
    }();
    return def;
}

void OspfNeighborProc::bind(Binder& b) {
    b.exec("bootstrap_enter", &OspfNeighborProc::bootstrap_enter);
    b.exec("down_enter", &OspfNeighborProc::down_enter);
    b.exec("attempt_enter", &OspfNeighborProc::attempt_enter);
    b.exec("init_enter", &OspfNeighborProc::init_enter);
    b.exec("two_way_enter", &OspfNeighborProc::two_way_enter);
    b.exec("ex_start_enter", &OspfNeighborProc::ex_start_enter);
    b.exec("exchange_enter", &OspfNeighborProc::exchange_enter);
    b.exec("loading_enter", &OspfNeighborProc::loading_enter);
    b.exec("full_enter", &OspfNeighborProc::full_enter);
    b.exec("refresh", &OspfNeighborProc::refresh_event);
    b.exec("adj_tear", &OspfNeighborProc::adj_tear_action);
    b.exec("lsa_regenerate", &OspfNeighborProc::lsa_regenerate);
    b.exec("down_exit", [this] {
        refresh_event();
        if (nbr_ != nullptr) neighbor_inactive_timer_start(*nbr_);
    });
    b.cond("START", &OspfNeighborProc::start_event);
    b.cond("HELLO_RECEIVED", &OspfNeighborProc::hello_received);
    b.cond("TWO_WAY_RCVD", &OspfNeighborProc::two_way_rcvd);
    b.cond("ONE_WAY_RCVD", &OspfNeighborProc::one_way_rcvd);
    b.cond("NEG_DONE", &OspfNeighborProc::neg_done);
    b.cond("LOAD_DONE", &OspfNeighborProc::load_done);
    b.cond("ADJ_OK", &OspfNeighborProc::adj_ok);
    b.cond("NEIGHBOR_DOWN", &OspfNeighborProc::neighbor_down);
    b.cond("FORM_ADJ", &OspfNeighborProc::form_adj);
    b.cond("NOT_FORM_ADJ", &OspfNeighborProc::not_form_adj);
    b.cond("ADJ_RESET", &OspfNeighborProc::adj_reset);
    b.cond("ADJ_TEARDOWN", &OspfNeighborProc::adj_teardown);
    b.cond("EXCHG_DONE_REQ_PENDING", &OspfNeighborProc::exchg_done_req_pending);
    b.cond("EXCHG_DONE_NO_REQ", &OspfNeighborProc::exchg_done_no_req);
    b.cond("SIG_CHANGE", &OspfNeighborProc::sig_change);
}

// ---- the executives ---------------------------------------------------------------------------
void OspfNeighborProc::refresh_event() {
    if (invoke_mode() == InvokeMode::Direct) {
        if (const auto* info = static_cast<const NeighborInvokeInfo*>(argmem()); info != nullptr) {
            event_ = info->neighbor_event;
        }
        return;
    }
    const int code = op_intrpt_code().value_or(-1);
    if (code >= 0 && code < static_cast<int>(kNbrNumEvents)) event_ = static_cast<NeighborEvent>(code);
}

void OspfNeighborProc::bootstrap_enter() {
    auto* info = static_cast<NeighborInvokeInfo*>(argmem());
    if (info == nullptr || info->neighbor_ptr == nullptr) return;
    nbr_ = info->neighbor_ptr;
    nbr_->proc_handle = self();
    nbr_->rng = &rng();
    nbr_->state = NeighborState::Down;
    nbr_->master_status = false;
    // Spec 6.5: the initial DD sequence number is Uniform(0, 1000000) truncated to an integer.
    nbr_->sequence_num = static_cast<std::int32_t>(ospf_uniform(&rng(), 1000000.0));
    nbr_->dr_id = Ipv4Address{};
    nbr_->backup_dr_id = Ipv4Address{};
    nbr_->nbr_id = Ipv4Address{};
    nbr_->options = 0;
    nbr_->priority = info->neighbor_priority;
    nbr_->ip_address = info->neighbor_addr;
    nbr_->last_dd_lsa_header_index = 0;
    nbr_->ls_transmit_list.clear();
    nbr_->dbase_sum_list.clear();
    nbr_->ls_request_list.clear();
    nbr_->pending_req.clear();
    // A bootstrap entry into Down must not run the teardown.
    event_ = NeighborEvent::HelloRcvd;
}

void OspfNeighborProc::down_enter() {
    if (nbr_ == nullptr) return;
    if (!(event_ == NeighborEvent::KillNbr || event_ == NeighborEvent::InactiveTimer ||
          event_ == NeighborEvent::LlDown)) {
        return;
    }
    OspfNeighbor& nbr = *nbr_;
    neighbor_state_change(nbr, NeighborState::Down, event_);
    nbr.master_status = false;
    nbr.dr_id = Ipv4Address{};
    nbr.backup_dr_id = Ipv4Address{};
    neighbor_rxmt_list_release(nbr);
    nbr.dbase_sum_list.clear();
    nbr.ls_request_list.clear();
    nbr.pending_req.clear();
    if (event_ != NeighborEvent::InactiveTimer) {
        (void)op_ev_cancel_if_pending(nbr.inactive_timer);
        nbr.inactive_timer = Evhandle{};
    }
    (void)op_ev_cancel_if_pending(nbr.rxmt_timer);
    nbr.rxmt_timer = Evhandle{};
    (void)op_ev_cancel_if_pending(nbr.lsa_rxmt_timer);
    nbr.lsa_rxmt_timer = Evhandle{};
    (void)op_ev_cancel_if_pending(nbr.dbase_sum_free_timer);
    nbr.dbase_sum_free_timer = Evhandle{};
    if (nbr.last_message) {
        (void)op_pk_destroy(*nbr.last_message);
        nbr.last_message.reset();
    }
}

void OspfNeighborProc::attempt_enter() {
    if (nbr_ != nullptr) neighbor_state_change(*nbr_, NeighborState::Attempt, event_);
}

void OspfNeighborProc::init_enter() {
    if (nbr_ == nullptr) return;
    OspfNeighbor& nbr = *nbr_;
    neighbor_state_change(nbr, NeighborState::Init, event_);
    (void)op_ev_cancel_if_pending(nbr.lsa_rxmt_timer);
    nbr.lsa_rxmt_timer = Evhandle{};
    neighbor_rxmt_list_release(nbr);
    nbr.dbase_sum_list.clear();
    nbr.ls_request_list.clear();
    nbr.pending_req.clear();
}

void OspfNeighborProc::two_way_enter() {
    if (nbr_ != nullptr) neighbor_state_change(*nbr_, NeighborState::TwoWay, event_);
}

void OspfNeighborProc::ex_start_enter() {
    if (nbr_ == nullptr) return;
    OspfNeighbor& nbr = *nbr_;
    neighbor_state_change(nbr, NeighborState::ExStart, event_);
    (void)op_ev_cancel_if_pending(nbr.lsa_rxmt_timer);
    nbr.lsa_rxmt_timer = Evhandle{};
    neighbor_rxmt_list_release(nbr);
    nbr.dbase_sum_list.clear();
    nbr.ls_request_list.clear();
    nbr.pending_req.clear();
    nbr.master_status = true;  // always declare self master first
    nbr.sequence_num = nbr.sequence_num + 1;
    nbr.last_dd_lsa_header_index = 0;
    neighbor_send_dd(nbr, dd_flag::kInit | dd_flag::kMore, {}, true);
}

void OspfNeighborProc::exchange_enter() {
    if (nbr_ == nullptr) return;
    OspfNeighbor& nbr = *nbr_;
    OspfInterface& intf = *nbr.interface;
    OspfModuleData& md = *intf.router->module_data;
    neighbor_state_change(nbr, NeighborState::Exchange, event_);
    (void)op_ev_cancel_if_pending(nbr.lsa_rxmt_timer);
    nbr.lsa_rxmt_timer = Evhandle{};
    const double now = op_sim_time_sec().value_or(0.0);
    const double next = now + ospf_uniform(nbr.rng, 1.0) + intf.retransmit_interval;
    // Spec 6.6: with efficiency on and the stop time reached the summary list is not even built.
    if (md.sim_efficiency && next >= md.stop_time) return;
    auto h = op_intrpt_schedule_call(
        next, 0, [](void* arg) { neighbor_lsa_rxmt(*static_cast<OspfNeighbor*>(arg)); }, &nbr);
    nbr.lsa_rxmt_timer = h.value_or(Evhandle{});
    neighbor_dbase_summary_list(nbr);
}

void OspfNeighborProc::loading_enter() {
    if (nbr_ == nullptr) return;
    neighbor_state_change(*nbr_, NeighborState::Loading, event_);
    neighbor_send_ls_request(*nbr_);
}

void OspfNeighborProc::full_enter() {
    if (nbr_ == nullptr) return;
    OspfNeighbor& nbr = *nbr_;
    neighbor_state_change(nbr, NeighborState::Full, event_);
    // A zero-delay call, so the purge never runs re-entrantly inside a flood (spec 6.9).
    (void)op_intrpt_schedule_call(
        op_sim_time().value_or(SimTime{}), 0,
        [](void* arg) { neighbor_max_age_lsa_handle(*static_cast<OspfNeighbor*>(arg)); }, &nbr);
}

void OspfNeighborProc::adj_tear_action() {
    if (nbr_ != nullptr) neighbor_adj_tear(*nbr_);
}

void OspfNeighborProc::lsa_regenerate() {
    if (nbr_ == nullptr || nbr_->interface == nullptr) return;
    OspfArea* area = nbr_->interface->parent_area;
    if (area == nullptr) return;
    std::vector<LsaRef> flood;
    if (!area_router_links_lsa_originate(*area, flood, false)) return;
    FloodContext ctx;
    ctx.self_orig = true;
    area_flood(*area, std::move(flood), ctx);
}

// ---- the conditions (spec 6.2) ----------------------------------------------------------------
bool OspfNeighborProc::hello_received() const { return event_ == NeighborEvent::HelloRcvd; }
bool OspfNeighborProc::start_event() const { return event_ == NeighborEvent::Start; }
bool OspfNeighborProc::two_way_rcvd() const { return event_ == NeighborEvent::TwoWayRcvd; }
bool OspfNeighborProc::one_way_rcvd() const { return event_ == NeighborEvent::OneWayRcvd; }
bool OspfNeighborProc::neg_done() const { return event_ == NeighborEvent::NegDone; }
bool OspfNeighborProc::exchg_done() const { return event_ == NeighborEvent::ExchgDone; }
bool OspfNeighborProc::adj_ok() const { return event_ == NeighborEvent::AdjOk; }
bool OspfNeighborProc::bad_ls_req() const { return event_ == NeighborEvent::BadLsReq; }
bool OspfNeighborProc::load_done() const { return event_ == NeighborEvent::LoadDone; }
bool OspfNeighborProc::seq_num_mismatch() const { return event_ == NeighborEvent::SeqNumMismatch; }

bool OspfNeighborProc::neighbor_down() const {
    return event_ == NeighborEvent::KillNbr || event_ == NeighborEvent::InactiveTimer ||
           event_ == NeighborEvent::LlDown;
}

bool OspfNeighborProc::form_adj() const { return nbr_ != nullptr && neighbor_adj_eval(*nbr_); }
bool OspfNeighborProc::not_form_adj() const { return !form_adj(); }
bool OspfNeighborProc::adj_reset() const { return seq_num_mismatch() || bad_ls_req(); }
bool OspfNeighborProc::adj_teardown() const { return adj_ok() && !form_adj(); }
bool OspfNeighborProc::req_pending() const { return nbr_ != nullptr && !nbr_->ls_request_list.empty(); }
bool OspfNeighborProc::exchg_done_req_pending() const { return exchg_done() && req_pending(); }
bool OspfNeighborProc::exchg_done_no_req() const { return exchg_done() && !req_pending(); }

bool OspfNeighborProc::sig_change() const {
    // MPLS/TE is out of scope, so this arc is never taken (spec 17.6).
    return false;
}

}  // namespace netlab::ospf
