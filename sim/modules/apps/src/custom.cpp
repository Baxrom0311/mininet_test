#include "netlab/apps/custom.hpp"

#include <algorithm>
#include <cmath>

#include "netlab/apps/clsvr.hpp"
#include "netlab/apps/tpal.hpp"
#include "netlab/process/kp.hpp"

namespace netlab::apps {
namespace kp = netlab::process::kp;
using process::FsmDef;
using process::IntrptType;
using process::StateDef;
using process::TransitionDef;

// ---- gna_custom_app_mgr -----------------------------------------------------------------------

const FsmDef& custom_app_mgr_table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "gna_custom_app_mgr";
        d.initial = "init";
        d.states = {StateDef{"init", true, "init", "", "task ordering"},
                    StateDef{"wait", false, "", "dispatch", ""},
                    StateDef{"nxt_task", true, "nxt_task", "", "a task completed"},
                    StateDef{"complete", true, "complete", "", "every used task completed"},
                    StateDef{"abort", true, "abort", "", "the application duration expired"},
                    StateDef{"end", false, "", "", "terminal"}};
        d.transitions = {TransitionDef{"init", "wait", "default", "", "tr_init"},
                         TransitionDef{"wait", "nxt_task", "TASK_DONE", "", "tr_task"},
                         TransitionDef{"wait", "abort", "ABORT", "", "tr_abort"},
                         TransitionDef{"wait", "wait", "default", "", "tr_wait"},
                         TransitionDef{"nxt_task", "complete", "COMPLETE", "", "tr_complete"},
                         TransitionDef{"nxt_task", "wait", "default", "", "tr_task_out"},
                         TransitionDef{"complete", "end", "default", "", "tr_end"},
                         TransitionDef{"abort", "end", "default", "", "tr_abort_end"}};
        return d;
    }();
    return def;
}

void CustomAppMgr::bind(process::Binder& b) {
    b.exec("init", &CustomAppMgr::init_enter);
    b.exec("dispatch", &CustomAppMgr::dispatch);
    b.exec("nxt_task", &CustomAppMgr::next_task_enter);
    b.exec("complete", &CustomAppMgr::complete_enter);
    b.exec("abort", &CustomAppMgr::abort_enter);
    b.cond("TASK_DONE", &CustomAppMgr::is_next_task);
    b.cond("COMPLETE", &CustomAppMgr::is_complete);
    b.cond("ABORT", &CustomAppMgr::is_abort);
}

void CustomAppMgr::init_enter() {
    appl_ = static_cast<NamAppl*>(parmem());
    if (!appl_ || !appl_->def || !appl_->node) return;
    const NamAppl& a = *appl_;
    start_ = kp::op_sim_time().value_or(SimTime{});
    response_time_ = register_stat_pair("Custom Application", "Custom Application",
                                        "Application Response Time (seconds)", a.stat_dim, a.annotation());
    instances_ = register_stat_pair("Custom Application", "", "Active Custom Application Instance Count", kNoDim, "");
    instances_.write(1.0);

    const CustomDef& c = a.def->custom;
    const std::size_t n = c.tasks.size();
    used_tasks_ = c.used_tasks >= 0 ? std::min(static_cast<std::size_t>(c.used_tasks), n) : n;
    started_.assign(n, false);
    // Task Ordering (spec 11): Serial (Ordered) runs the rows in order, Serial (Random) picks a
    // weighted permutation, Concurrent starts every task at once.
    order_.clear();
    if (c.ordering == TaskOrdering::SerialRandom) {
        std::vector<std::size_t> left;
        std::vector<double> weights;
        for (std::size_t i = 0; i < n; ++i) {
            left.push_back(i);
            weights.push_back(c.tasks[i].weight);
        }
        while (!left.empty()) {
            double total = 0;
            for (double w : weights) total += w;
            double draw = kp::op_dist_uniform(total > 0 ? total : 1.0).value_or(0);
            std::size_t pick = 0;
            double acc = 0;
            for (std::size_t i = 0; i < left.size(); ++i) {
                acc += weights[i];
                if (draw <= acc) {
                    pick = i;
                    break;
                }
            }
            order_.push_back(left[pick]);
            left.erase(left.begin() + static_cast<std::ptrdiff_t>(pick));
            weights.erase(weights.begin() + static_cast<std::ptrdiff_t>(pick));
        }
    } else {
        for (std::size_t i = 0; i < n; ++i) order_.push_back(i);
    }
    if (order_.size() > used_tasks_) order_.resize(used_tasks_);

    // An application duration other than "End of Last Task" schedules the abort (spec 11).
    if (a.application_duration >= 0)
        (void)kp::op_intrpt_schedule_self(start_ + SimTime::from_seconds(a.application_duration), kCodeAbort);

    if (order_.empty()) {
        ev_ = Ev::None;
        return;
    }
    if (c.ordering == TaskOrdering::Concurrent)
        for (std::size_t i : order_) start_task(i);
    else
        start_task(order_.front());
}

// A task that cannot be started counts as finished *and* drives the chain: the completion is
// scheduled to ourselves with the task's own code, so a serial order continues with the next
// task and the instance still reaches `complete`. Marking it started is what keeps
// next_task_enter from picking the same task again.
void CustomAppMgr::task_failed(std::size_t index) {
    started_[index] = true;
    (void)kp::op_intrpt_schedule_process(self(), kp::op_sim_time().value_or(SimTime{}),
                                         kTaskDoneBase + static_cast<int>(index));
}

void CustomAppMgr::start_task(std::size_t index) {
    const NamAppl& a = *appl_;
    const CustomDef& c = a.def->custom;
    if (index >= c.tasks.size()) return;
    auto task = a.node->env->task(c.tasks[index].task_name);
    if (!task) {
        (void)kp::op_sim_error(process::SimErrorKind::Warning, "custom application: unknown task",
                               c.tasks[index].task_name);
        task_failed(index);
        return;
    }
    started_[index] = true;
    // The task blocks live in the root process, not in this manager: an application `Duration`
    // that expires aborts the manager while its task managers are still running.
    TaskMem* mem = a.node->task_instances.add(TaskMem{a.node->retain(appl_), task, self(), static_cast<int>(index)});
    auto child = kp::op_pro_create("gna_task_mgr", mem);
    if (!child) {
        a.node->release(appl_);
        a.node->task_instances.release(mem);
        (void)kp::op_sim_error(process::SimErrorKind::Warning, "custom application: cannot create a task manager",
                               c.tasks[index].task_name);
        task_failed(index);
        return;
    }
    (void)kp::op_pro_invoke(*child, nullptr);
}

void CustomAppMgr::dispatch() {
    ev_ = Ev::None;
    const auto type = kp::op_intrpt_type().value_or(IntrptType::Invalid);
    const int code = kp::op_intrpt_code().value_or(0);
    if (type == IntrptType::Self && code == kCodeAbort) {
        ev_ = Ev::Abort;
        return;
    }
    if (type == IntrptType::Process && code >= kTaskDoneBase) {
        ev_ = Ev::NextTask;
        ev_task_ = static_cast<std::size_t>(code - kTaskDoneBase);
    }
}

void CustomAppMgr::next_task_enter() {
    ++tasks_done_;
    if (tasks_done_ >= order_.size()) {
        ev_ = Ev::Complete;
        return;
    }
    ev_ = Ev::None;
    const CustomDef& c = appl_->def->custom;
    if (c.ordering != TaskOrdering::Concurrent) {
        // start the next task of the order
        for (std::size_t i : order_)
            if (!started_[i]) {
                start_task(i);
                break;
            }
    }
}

void CustomAppMgr::complete_enter() {
    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    response_time_.write((now - start_).seconds());
    instances_.write(0.0);
    // the profile manager is told that this instance is over (an "End of Last Task" duration
    // has no end interrupt of its own, spec 8.3)
    if (appl_->owner.valid()) (void)kp::op_intrpt_schedule_process(appl_->owner, now, appl_->end_code);
    appl_->node->release(appl_);
    appl_ = nullptr;
    (void)kp::op_pro_destroy(self());
}

void CustomAppMgr::abort_enter() {
    instances_.write(0.0);
    if (appl_) {
        appl_->node->release(appl_);
        appl_ = nullptr;
    }
    (void)kp::op_pro_destroy(self());
}

// ---- gna_task_mgr -----------------------------------------------------------------------------

const FsmDef& task_mgr_table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "gna_task_mgr";
        d.initial = "init";
        d.states = {StateDef{"init", true, "init", "", "start the first phase"},
                    StateDef{"wait", false, "", "dispatch", ""},
                    StateDef{"nxt_phase", true, "nxt_phase", "", "a phase completed"},
                    StateDef{"complete", true, "complete", "", "every phase completed"},
                    StateDef{"end", false, "", "", "terminal"}};
        d.transitions = {TransitionDef{"init", "wait", "default", "", "tr_init"},
                         TransitionDef{"wait", "nxt_phase", "PHASE_DONE", "", "tr_phase"},
                         TransitionDef{"wait", "wait", "default", "", "tr_wait"},
                         TransitionDef{"nxt_phase", "complete", "COMPLETE", "", "tr_complete"},
                         TransitionDef{"nxt_phase", "wait", "default", "", "tr_phase_out"},
                         TransitionDef{"complete", "end", "default", "", "tr_end"}};
        return d;
    }();
    return def;
}

void TaskMgr::bind(process::Binder& b) {
    b.exec("init", &TaskMgr::init_enter);
    b.exec("dispatch", &TaskMgr::dispatch);
    b.exec("nxt_phase", &TaskMgr::next_phase_enter);
    b.exec("complete", &TaskMgr::complete_enter);
    b.cond("PHASE_DONE", &TaskMgr::is_next_phase);
    b.cond("COMPLETE", &TaskMgr::is_complete);
}

void TaskMgr::init_enter() {
    mem_ = static_cast<TaskMem*>(parmem());
    if (!mem_ || !mem_->task || !mem_->appl) return;
    start_ = kp::op_sim_time().value_or(SimTime{});
    const NamAppl& a = *mem_->appl;
    task_response_time_ =
        register_stat_pair(mem_->task->name, "", "Task Response Time (seconds)", a.stat_dim, a.annotation());
    if (mem_->task->phases.empty()) {
        // A task row with no phases is done at once: report it, hand the block back and go.
        if (mem_->manager.valid())
            (void)kp::op_intrpt_schedule_process(mem_->manager, start_,
                                                 CustomAppMgr::kTaskDoneBase + mem_->index);
        release_mem();
        (void)kp::op_pro_destroy(self());
        return;
    }
    // Every phase whose `Start Phase After` is `Application Starts` begins with the task; the
    // others follow the previous phase (spec 12.3).
    phase_started_.assign(mem_->task->phases.size(), false);
    phase_done_.assign(mem_->task->phases.size(), false);
    start_phase(0);
    for (std::size_t i = 1; i < mem_->task->phases.size(); ++i)
        if (mem_->task->phases[i].start_after == "Application Starts") start_phase(i);
}

void TaskMgr::start_phase(std::size_t index) {
    if (index >= mem_->task->phases.size()) return;
    if (index < phase_started_.size()) phase_started_[index] = true;
    NodeInfo* node = mem_->appl->node;
    PhaseMem* pm = node->phase_instances.add(PhaseMem{node->retain(mem_->appl), mem_->task,
                                                      &mem_->task->phases[index], self(), mem_->task->name,
                                                      mem_->index, static_cast<int>(index), false});
    auto child = kp::op_pro_create("gna_phase_cli", pm);
    if (!child) {
        node->release(mem_->appl);
        node->phase_instances.release(pm);
        // nothing will report this phase: treat it as finished so the chain continues
        (void)kp::op_sim_error(process::SimErrorKind::Warning, "custom application: cannot create a phase client",
                               mem_->task->name);
        (void)kp::op_intrpt_schedule_process(self(), kp::op_sim_time().value_or(SimTime{}),
                                             kPhaseDoneBase + static_cast<int>(index));
        return;
    }
    (void)kp::op_pro_invoke(*child, nullptr);
}

void TaskMgr::dispatch() {
    ev_ = Ev::None;
    const auto type = kp::op_intrpt_type().value_or(IntrptType::Invalid);
    const int code = kp::op_intrpt_code().value_or(0);
    if (type == IntrptType::Process && code >= kPhaseDoneBase) {
        ev_ = Ev::NextPhase;
        ev_phase_ = static_cast<std::size_t>(code - kPhaseDoneBase);
    }
}

void TaskMgr::next_phase_enter() {
    // Per-phase state, not a count of finished phases: with a layout such as
    // {0: Previous Phase, 1: Previous Phase, 2: Application Starts} phase 2 can finish first,
    // and a counter would then start phase 1 while phase 0 is still running (spec 12.3).
    if (ev_phase_ < phase_done_.size()) phase_done_[ev_phase_] = true;
    // Start every phase whose `Start Phase After` is `Previous Phase` and whose immediate
    // predecessor has just become done.
    for (std::size_t i = 1; i < mem_->task->phases.size(); ++i) {
        if (i < phase_started_.size() && phase_started_[i]) continue;
        if (mem_->task->phases[i].start_after == "Application Starts") continue;
        if (phase_done_[i - 1]) start_phase(i);
    }
    if (std::all_of(phase_done_.begin(), phase_done_.end(), [](bool b) { return b; })) {
        ev_ = Ev::Complete;
        return;
    }
    ev_ = Ev::None;
}

void TaskMgr::complete_enter() {
    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    task_response_time_.write((now - start_).seconds());
    if (mem_->manager.valid())
        (void)kp::op_intrpt_schedule_process(mem_->manager, now, CustomAppMgr::kTaskDoneBase + mem_->index);
    release_mem();
    (void)kp::op_pro_destroy(self());
}

// Hands this task's instance block back to the root process.
void TaskMgr::release_mem() {
    if (!mem_) return;
    TaskMem* mem = mem_;
    mem_ = nullptr;
    NodeInfo* node = mem->appl ? mem->appl->node : nullptr;
    if (!node) return;
    node->release(mem->appl);
    node->task_instances.release(mem);
}

// ---- gna_phase_cli ----------------------------------------------------------------------------

const FsmDef& phase_cli_table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "gna_phase_cli";
        d.initial = "open";
        d.states = {StateDef{"open", true, "open", "", "open the connection"},
                    StateDef{"wait", false, "", "dispatch", ""},
                    StateDef{"send", true, "send", "", "send one packet"},
                    StateDef{"receive", true, "receive", "", "a packet arrived"},
                    StateDef{"complete?", true, "complete", "", "the phase is over"},
                    StateDef{"end", false, "", "", "terminal"}};
        d.transitions = {TransitionDef{"open", "wait", "default", "", "tr_open"},
                         TransitionDef{"wait", "send", "SEND", "", "tr_send"},
                         TransitionDef{"wait", "receive", "RECEIVE", "", "tr_recv"},
                         TransitionDef{"wait", "complete?", "COMPLETE", "", "tr_complete"},
                         TransitionDef{"wait", "wait", "default", "", "tr_wait"},
                         TransitionDef{"send", "complete?", "COMPLETE", "", "tr_send_done"},
                         TransitionDef{"send", "wait", "default", "", "tr_send_out"},
                         TransitionDef{"receive", "complete?", "COMPLETE", "", "tr_recv_done"},
                         TransitionDef{"receive", "wait", "default", "", "tr_recv_out"},
                         TransitionDef{"complete?", "end", "default", "", "tr_end"}};
        return d;
    }();
    return def;
}

void PhaseCli::bind(process::Binder& b) {
    b.exec("open", &PhaseCli::open_enter);
    b.exec("dispatch", &PhaseCli::dispatch);
    b.exec("send", &PhaseCli::send_enter);
    b.exec("receive", &PhaseCli::receive_enter);
    b.exec("complete", &PhaseCli::complete_enter);
    b.cond("SEND", &PhaseCli::is_send);
    b.cond("RECEIVE", &PhaseCli::is_receive);
    b.cond("COMPLETE", &PhaseCli::is_complete);
}

// The passive responder has no phase of its own (see PhaseMem): the defaults stand in.
static const PhaseDef& default_phase() {
    static const PhaseDef p{};
    return p;
}

void PhaseCli::open_enter() {
    mem_ = static_cast<PhaseMem*>(parmem());
    if (!mem_ || !mem_->appl) return;
    const NamAppl& a = *mem_->appl;
    const PhaseDef& p = mem_->phase ? *mem_->phase : default_phase();
    const std::string annotation = a.annotation() + " / " + mem_->task_name;
    (void)p;
    auto reg = [&](const char* name) { return register_stat_pair(p.name, "", name, a.stat_dim, annotation); };
    gen_time_ = reg("Request Generation Time (seconds)");
    req_size_ = reg("Request Size (bytes)");
    resp_size_ = reg("Response Size (bytes)");
    req_delay_ = reg("Request Packet Network Delay (seconds)");
    resp_delay_ = reg("Response Packet Network Delay (seconds)");
    pkt_delay_ = reg("Packet Network Delay (seconds)");
    proc_time_ = reg("Request Processing Time (seconds)");
    rtt_ = reg("Request Response Round Trip Time (seconds)");

    init_time_ = DistAttr::load(p.src_dest.initialization_time);
    request_count_ = DistAttr::load(p.src_dest.request_count);
    interrequest_ = DistAttr::load(p.src_dest.interrequest_time);
    request_size_ = DistAttr::load(p.src_dest.packet_size);
    packets_per_request_ = DistAttr::load(p.src_dest.packets_per);
    interpacket_ = DistAttr::load(p.src_dest.interpacket_time);
    response_size_ = DistAttr::load(p.dest_src.packet_size);
    packets_per_response_ = DistAttr::load(p.dest_src.packets_per);
    response_interpacket_ = DistAttr::load(p.dest_src.interpacket_time);
    processing_time_ = DistAttr::load(p.dest_src.processing_time);

    app_id_ = a.node->root->attach_client(self());
    tpal::OpenRequest req;
    req.service = a.app_name;
    req.protocol = a.protocol;
    req.application_id = app_id_;
    req.application_type = static_cast<std::int32_t>(AppType::Custom);
    req.tos = a.def->tos;
    const std::int32_t port = a.def->custom.port;
    if (mem_->destination) {
        req.active = false;
        req.local_port = port;
        req.remote_port = tpal::kPortUnspec;
    } else {
        req.active = true;
        req.remote_port = port;
        req.remote_address = a.servers.empty() ? std::string{} : tpal::server_name_select(a.servers).value_or("");
    }
    auto open = tpal::session_open(a.node->tpal_module, req);
    if (!open || !open->ok()) {
        (void)kp::op_sim_error(process::SimErrorKind::Warning, "custom application: open failed", a.app_name);
        a.node->root->detach_client(app_id_);
        release_mem();
        (void)kp::op_pro_destroy(self());
        return;
    }
    session_ = open->session_id;
    ici_ = open->req_ici;
}

void PhaseCli::start_phase() {
    const PhaseDef& p = mem_->phase ? *mem_->phase : default_phase();
    const double init = init_time_.present() ? init_time_.nonnegative().value_or(0) : 0;
    // `constant (0)` as the request count means no requests at all (spec 11).
    const bool zero = p.src_dest.request_count == "constant (0)";
    total_requests_ = zero ? 0 : static_cast<int>(std::ceil(request_count_.present()
                                                                ? request_count_.positive().value_or(1)
                                                                : 1));
    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    if (p.destination == "Not Applicable" || total_requests_ == 0) {
        // a processing-only phase completes after its initialisation time
        (void)kp::op_intrpt_schedule_self(now + SimTime::from_seconds(init), kCodeRequest);
        total_requests_ = 0;
        return;
    }
    gen_time_.write(init);
    (void)kp::op_intrpt_schedule_self(now + SimTime::from_seconds(init), kCodeRequest);
}

void PhaseCli::dispatch() {
    ev_ = Ev::None;
    if (!mem_) return;
    const auto type = kp::op_intrpt_type().value_or(IntrptType::Invalid);
    ev_code_ = kp::op_intrpt_code().value_or(0);
    if (type == IntrptType::Remote) {
        if ((ev_code_ == tpal::kEvConfOpen || ev_code_ == tpal::kEvIndOpen) && !established_) {
            established_ = true;
            if (mem_->destination) {
                // a remote phase took our standing session: a fresh one replaces it
                mem_->appl->node->root->spawn_passive_phase(mem_->appl->app_name);
            } else {
                start_phase();
            }
        } else if (ev_code_ == tpal::kEvIndClose || ev_code_ == tpal::kEvIndAbort) {
            if (!mem_->destination) ev_ = Ev::Complete;
        }
        return;
    }
    if (type == IntrptType::Self) {
        if (ev_code_ <= kCodeRespondBase) {
            const int offset = kCodeRespondBase - ev_code_;
            ev_response_token_ = offset / 2;
            ev_response_start_ = offset % 2 == 0;
            ev_ = Ev::Send;
            return;
        }
        if (ev_code_ == kCodeRequest || ev_code_ == kCodePacket) ev_ = Ev::Send;
        return;
    }
    if (type == IntrptType::Stream) ev_ = Ev::Receive;
}

void PhaseCli::send_enter() {
    if (ev_code_ <= kCodeRespondBase) {
        send_response_packet();
        return;
    }
    if (total_requests_ == 0) {  // processing-only phase
        finish_phase();
        return;
    }
    if (ev_code_ == kCodeRequest) {
        // start a new request
        request_packets_ = static_cast<int>(
            std::ceil(packets_per_request_.present() ? packets_per_request_.positive().value_or(1) : 1));
        packet_index_ = 0;
        request_bytes_ = 0;
        request_start_ = kp::op_sim_time().value_or(SimTime{});
    }
    send_request_packet();
}

void PhaseCli::send_request_packet() {
    const NamAppl& a = *mem_->appl;
    const PhaseDef& p = mem_->phase ? *mem_->phase : default_phase();
    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    const double bytes = std::ceil(request_size_.present() ? request_size_.positive().value_or(1) : 1);
    auto pk = kp::op_pk_create_fmt(kFmtPhasePacket);
    if (!pk) return;
    (void)kp::op_pk_total_size_set(*pk, app_bits_from_bytes(bytes));
    (void)kp::op_pk_nfd_set_int32(*pk, "task index", mem_->task_index);
    (void)kp::op_pk_nfd_set_int32(*pk, "phase index", mem_->phase_index);
    (void)kp::op_pk_nfd_set_int32(*pk, "request index", request_index_);
    (void)kp::op_pk_nfd_set_int32(*pk, "packet index", packet_index_);
    (void)kp::op_pk_nfd_set_int32(*pk, "request packets", request_packets_);
    (void)kp::op_pk_nfd_set_int32(*pk, "is response", 0);
    const int resp_packets = p.dest_src.packet_size == "constant (0)" || p.dest_src.packets_per == "constant (0)"
                                 ? 0
                                 : static_cast<int>(std::ceil(packets_per_response_.present()
                                                                  ? packets_per_response_.positive().value_or(1)
                                                                  : 1));
    (void)kp::op_pk_nfd_set_int32(*pk, "packets per response", resp_packets);
    (void)kp::op_pk_nfd_set_dbl(*pk, "response packet bytes",
                                std::ceil(response_size_.present() ? response_size_.positive().value_or(1) : 1));
    (void)kp::op_pk_nfd_set_dbl(*pk, "request processing time",
                                processing_time_.present() ? processing_time_.nonnegative().value_or(0) : 0);
    (void)kp::op_pk_nfd_set_dbl(*pk, "interpacket time",
                                response_interpacket_.present()
                                    ? response_interpacket_.nonnegative().value_or(0)
                                    : 0);
    (void)kp::op_pk_nfd_set(*pk, "phase name", packet::Value{p.name});
    (void)kp::op_pk_stamp(*pk);
    request_bytes_ += bytes;
    ++packet_index_;
    const bool last_packet = packet_index_ >= request_packets_;
    (void)kp::op_pk_nfd_set_int32(*pk, "end marker", last_packet ? 1 : 0);
    (void)tpal::session_send(std::move(*pk), a.node->tpal_out_stream, *ici_);

    if (!last_packet) {
        const double gap = interpacket_.present() ? interpacket_.nonnegative().value_or(0) : 0;
        (void)kp::op_intrpt_schedule_self(now + SimTime::from_seconds(gap), kCodePacket);
        return;
    }
    // the request is fully sent
    req_size_.write(request_bytes_);
    ++request_index_;
    expected_responses_ = resp_packets;
    if (request_index_ >= total_requests_) {
        if (p.end_when == PhaseEnd::FinalRequestLeavesSource) {
            ev_ = Ev::Complete;
            return;
        }
        if (resp_packets == 0 && p.end_when != PhaseEnd::FinalResponseArrivesAtSource) {
            ev_ = Ev::Complete;
            return;
        }
        if (resp_packets == 0) {
            // nothing will come back: the phase is over once the last request left
            ev_ = Ev::Complete;
            return;
        }
        return;
    }
    if (p.pattern == ReqRespPattern::Concurrent) {
        const double gap = interrequest_.present() ? interrequest_.nonnegative().value_or(0) : 0;
        gen_time_.write(gap);
        (void)kp::op_intrpt_schedule_self(now + SimTime::from_seconds(gap), kCodeRequest);
    } else if (resp_packets == 0) {
        // serial pattern without a response: pace the requests by the interrequest time
        const double gap = interrequest_.present() ? interrequest_.nonnegative().value_or(0) : 0;
        (void)kp::op_intrpt_schedule_self(now + SimTime::from_seconds(gap), kCodeRequest);
    }
}

void PhaseCli::send_response_packet() {
    const NamAppl& a = *mem_->appl;
    auto it = responses_.find(ev_response_token_);
    if (it == responses_.end()) return;
    Pending& r = it->second;
    if (ev_response_start_) r.sent = 0;
    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    auto pk = kp::op_pk_create_fmt(kFmtPhasePacket);
    if (!pk) return;
    (void)kp::op_pk_total_size_set(*pk, app_bits_from_bytes(r.bytes));
    (void)kp::op_pk_nfd_set_int32(*pk, "is response", 1);
    (void)kp::op_pk_nfd_set_int32(*pk, "request index", r.request_index);
    (void)kp::op_pk_nfd_set_int32(*pk, "packet index", r.sent);
    (void)kp::op_pk_nfd_set_int32(*pk, "request packets", r.packets);
    (void)kp::op_pk_stamp(*pk);
    ++r.sent;
    const bool last = r.sent >= r.packets;
    (void)kp::op_pk_nfd_set_int32(*pk, "end marker", last ? 1 : 0);
    (void)tpal::session_send(std::move(*pk), a.node->tpal_out_stream, *ici_);
    if (!last) {
        (void)kp::op_intrpt_schedule_self(now + SimTime::from_seconds(r.interpacket),
                                          resp_packet_code(ev_response_token_));
        return;
    }
    resp_size_.write(r.bytes * r.packets);
    responses_.erase(it);
}

void PhaseCli::receive_enter() {
    const NamAppl& a = *mem_->appl;
    auto pk = kp::op_pk_get(kp::op_intrpt_strm().value_or(0));
    if (!pk) return;
    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    const SimTime stamp = kp::op_pk_stamp_time_get(*pk).value_or(now);
    const double delay = (now - stamp).seconds();
    const bool is_response = kp::op_pk_nfd_get_int32(*pk, "is response").value_or(0) != 0;
    if (mem_->destination && !is_response && !mem_->phase) {
        // The passive responder learns the phase its statistics belong to from the request: the
        // phase statistics are grouped by phase name on both ends (spec 11).
        std::string phase_name;
        if (auto v = kp::op_pk_nfd_get(*pk, "phase name"); v && std::holds_alternative<std::string>(*v))
            phase_name = std::get<std::string>(*v);
        if (!phase_name.empty()) {
            auto reg = [&](const char* name) {
                return register_stat_pair(phase_name, "", name, a.stat_dim, a.annotation());
            };
            req_delay_ = reg("Request Packet Network Delay (seconds)");
            resp_size_ = reg("Response Size (bytes)");
            pkt_delay_ = reg("Packet Network Delay (seconds)");
            proc_time_ = reg("Request Processing Time (seconds)");
        }
    }
    pkt_delay_.write(delay);
    if (mem_->destination && !is_response) {
        req_delay_.write(delay);
        std::int64_t peer = 0;
        if (auto ici = kp::op_intrpt_ici(); ici && *ici)
            if (auto v = kp::op_ici_attr_get_int64(**ici, "Session ID")) peer = *v;
        const int req_index = kp::op_pk_nfd_get_int32(*pk, "request index").value_or(0);
        const std::pair<std::int64_t, int> key{peer, req_index};
        Incoming& in = incoming_[key];
        if (in.packets == 0) in.first_arrival = now;
        ++in.packets;
        in.expected = kp::op_pk_nfd_get_int32(*pk, "request packets").value_or(1);
        in.processing = kp::op_pk_nfd_get_dbl(*pk, "request processing time").value_or(0);
        in.response_packets = kp::op_pk_nfd_get_int32(*pk, "packets per response").value_or(0);
        in.response_bytes = kp::op_pk_nfd_get_dbl(*pk, "response packet bytes").value_or(0);
        in.interpacket = kp::op_pk_nfd_get_dbl(*pk, "interpacket time").value_or(0);
        (void)kp::op_pk_destroy(*pk);
        if (in.packets < in.expected) return;
        // The complete request arrived: wait the processing time, then respond. The response
        // parameters are copied out of the request record right away, so a later request
        // cannot change the response that is already on its way.
        proc_time_.write(in.processing);
        const double processing = in.processing;
        const int response_packets = in.response_packets;
        const Pending pending{req_index, response_packets, 0, in.response_bytes, in.interpacket};
        incoming_.erase(key);
        if (response_packets <= 0) return;
        const int token = next_response_token_++;
        responses_[token] = pending;
        (void)kp::op_intrpt_schedule_self(now + SimTime::from_seconds(processing), respond_code(token));
        return;
    }
    // the source side: a response packet
    resp_delay_.write(delay);
    (void)kp::op_pk_destroy(*pk);
    ++responses_received_;
    const PhaseDef& p = mem_->phase ? *mem_->phase : default_phase();
    if (responses_received_ < expected_responses_) return;
    rtt_.write((now - request_start_).seconds());
    responses_received_ = 0;
    if (request_index_ >= total_requests_) {
        if (p.end_when == PhaseEnd::FinalResponseArrivesAtSource ||
            p.end_when == PhaseEnd::FinalResponseLeavesDestination ||
            p.end_when == PhaseEnd::FinalRequestArrivesAtDestination)
            ev_ = Ev::Complete;
        return;
    }
    if (p.pattern == ReqRespPattern::Serial) {
        const double gap = interrequest_.present() ? interrequest_.nonnegative().value_or(0) : 0;
        gen_time_.write(gap);
        (void)kp::op_intrpt_schedule_self(now + SimTime::from_seconds(gap), kCodeRequest);
    }
}

void PhaseCli::finish_phase() { ev_ = Ev::Complete; }

void PhaseCli::complete_enter() {
    if (!mem_ || done_) return;
    done_ = true;
    const NamAppl& a = *mem_->appl;
    if (mem_->task_mgr.valid())
        (void)kp::op_intrpt_schedule_process(mem_->task_mgr, kp::op_sim_time().value_or(SimTime{}),
                                             TaskMgr::kPhaseDoneBase + mem_->phase_index);
    a.node->root->detach_client(app_id_);
    release_mem();
    (void)kp::op_pro_destroy(self());
}

// Hands this phase's instance block back to the root process.
void PhaseCli::release_mem() {
    if (!mem_) return;
    PhaseMem* mem = mem_;
    mem_ = nullptr;
    NodeInfo* node = mem->appl ? mem->appl->node : nullptr;
    if (!node) return;
    node->release(mem->appl);
    node->phase_instances.release(mem);
}

}  // namespace netlab::apps
