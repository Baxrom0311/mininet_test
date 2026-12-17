#include "netlab/apps/profile.hpp"

#include <algorithm>
#include <cmath>

#include "netlab/apps/clsvr.hpp"
#include "netlab/apps/dist.hpp"
#include "netlab/process/kp.hpp"

namespace netlab::apps {
namespace kp = netlab::process::kp;
using process::FsmDef;
using process::IntrptType;
using process::StateDef;
using process::TransitionDef;

std::string manager_model(AppKind k) {
    switch (k) {
        case AppKind::Database: return "gna_database_mgr";
        case AppKind::Email: return "gna_email_mgr";
        case AppKind::Ftp: return "gna_ftp_mgr";
        case AppKind::Http: return "gna_http_mgr";
        case AppKind::RemoteLogin: return "gna_rlogin_mgr";
        case AppKind::Print: return "gna_print_mgr";
        case AppKind::Video: return "gna_video_calling_mgr";
        case AppKind::Voice: return "gna_voice_calling_mgr";
        case AppKind::Custom: return "gna_custom_app_mgr";
    }
    return {};
}

const FsmDef& profile_mgr_table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "gna_profile_mgr";
        d.initial = "init";
        d.states = {
            StateDef{"init", true, "init", "", "scaling, death time, first application starts"},
            StateDef{"idle", false, "", "idle", "read the record the interrupt names"},
            StateDef{"spawn", true, "spawn", "", "create the application manager(s) of one row"},
            StateDef{"close", true, "close", "", "an application instance ended"},
            StateDef{"end", true, "end", "", "the profile is over"},
        };
        d.transitions = {
            TransitionDef{"init", "idle", "default", "", "tr_init"},
            TransitionDef{"idle", "spawn", "SPAWN", "", "tr_spawn"},
            TransitionDef{"idle", "end", "END", "", "tr_end"},
            TransitionDef{"idle", "close", "CLOSE", "", "tr_close"},
            TransitionDef{"idle", "idle", "default", "", "tr_idle"},
            TransitionDef{"spawn", "idle", "default", "", "tr_spawn_out"},
            TransitionDef{"close", "idle", "default", "", "tr_close_out"},
            TransitionDef{"end", "idle", "default", "", "tr_end_out"},
        };
        // Our own state, in our own names and types -- the convention is in
        // sim/docs/model-authoring.md: this field describes what the class actually holds,
        // never a transliteration of the reference's declarations.
        d.state_vars = {"EnvPtr env_",
                        "ProfileMem* mem_",
                        "Action action_",
                        "std::size_t ev_row_",
                        "SimTime death_",
                        "bool ends_with_apps_",
                        "int instances_per_spawn_",
                        "double first_scaling_",
                        "std::vector<Row> rows_",
                        "Evhandle end_ev_"};
        d.doc = "one running profile instance (spec 8)";
        return d;
    }();
    return def;
}

void ProfileMgr::bind(process::Binder& b) {
    b.exec("init", &ProfileMgr::init_enter);
    b.exec("idle", &ProfileMgr::idle_exit);
    b.exec("spawn", &ProfileMgr::spawn_enter);
    b.exec("close", &ProfileMgr::close_enter);
    b.exec("end", &ProfileMgr::end_enter);
    b.cond("SPAWN", &ProfileMgr::is_spawn);
    b.cond("CLOSE", &ProfileMgr::is_close);
    b.cond("END", &ProfileMgr::is_end);
}

void ProfileMgr::init_enter() {
    mem_ = static_cast<ProfileMem*>(parmem());
    if (!mem_ || !mem_->profile || !mem_->node) return;
    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    double duration = -1;
    if (const double* d = static_cast<const double*>(argmem())) duration = *d;

    // Traffic scaling (spec 8.2 step 1): a factor of 2.5 spawns three managers, the first of
    // which gets the fractional scaling factor 0.5 and the others 1.0.
    const double f = traffic_scaling_factor();
    double n_int = std::floor(f);
    const double frac = f - n_int;
    if (frac > 0) {
        n_int += 1;
        first_scaling_ = frac;
    } else {
        first_scaling_ = 1.0;
    }
    instances_per_spawn_ = static_cast<int>(n_int < 1 ? 1 : n_int);

    // Death time (spec 8.2 step 2).
    if (duration == kEndOfLastApplication) {
        ends_with_apps_ = true;
        death_ = SimTime::from_seconds(mem_->node->sim_duration);
    } else if (duration < 0) {
        death_ = SimTime::from_seconds(mem_->node->sim_duration);
    } else {
        death_ = now + SimTime::from_seconds(duration);
    }
    schedule_end(death_);

    rows_.resize(mem_->profile->apps.size());
    const ProfileDef& def = *mem_->profile->def;
    switch (def.mode) {
        case OperationMode::Simultaneous:
            for (std::size_t i = 0; i < rows_.size(); ++i) schedule_first_start(i);
            break;
        case OperationMode::SerialOrdered:
            if (!rows_.empty()) schedule_first_start(0);
            break;
        case OperationMode::SerialRandom:
            if (!rows_.empty()) {
                const double pick = kp::op_dist_uniform(static_cast<double>(rows_.size())).value_or(0);
                std::size_t idx = static_cast<std::size_t>(pick);
                if (idx >= rows_.size()) idx = rows_.size() - 1;
                schedule_first_start(idx);
            }
            break;
    }
}

void ProfileMgr::schedule_end(SimTime at) {
    (void)kp::op_ev_cancel_if_pending(end_ev_);
    if (auto h = kp::op_intrpt_schedule_self(at, kCodeProfileEnd)) end_ev_ = *h;
}

void ProfileMgr::schedule_first_start(std::size_t row) {
    if (row >= rows_.size()) return;
    const ProfileAppRow& ar = mem_->profile->def->apps[row];
    Row& r = rows_[row];
    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    const DistAttr reps = DistAttr::load(ar.repetitions);
    r.repetitions_left = reps.present() ? std::floor(reps.nonnegative().value_or(0)) : -1;
    const DistAttr offset = DistAttr::load(ar.start_offset);
    if (offset.never()) {
        r.finished = true;
        return;  // `Never`: the application never starts, and that is not logged
    }
    const double o = offset.present() ? offset.nonnegative().value_or(0) : 0;
    const SimTime at = now + SimTime::from_seconds(o);
    if (at <= death_) {
        start_row(row, at);
    } else {
        r.finished = true;
        (void)kp::op_sim_error(process::SimErrorKind::Warning, "application never starts",
                               mem_->profile->def->apps[row].name);
    }
}

void ProfileMgr::start_row(std::size_t row, SimTime at) {
    rows_[row].started = true;
    (void)kp::op_intrpt_schedule_self(at, static_cast<int>(row));
    // An application that starts exactly at the death time must be processed before the end of
    // the profile: the end interrupt is cancelled and scheduled again, so it is later in the
    // event order (spec 8.2).
    if (at == death_) schedule_end(death_);
}

void ProfileMgr::idle_exit() {
    action_ = Action::None;
    const auto type = kp::op_intrpt_type().value_or(IntrptType::Invalid);
    const int code = kp::op_intrpt_code().value_or(0);
    if (type != IntrptType::Self && type != IntrptType::Process) return;
    if (code == kCodeProfileEnd) {
        action_ = Action::End;
    } else if (code >= kCloseBase) {
        action_ = Action::Close;
        ev_row_ = static_cast<std::size_t>(code - kCloseBase);
    } else if (code >= 0) {
        action_ = Action::Spawn;
        ev_row_ = static_cast<std::size_t>(code);
    }
}

double ProfileMgr::application_duration(std::size_t row, double& raw) {
    const ProfileAppRow& ar = mem_->profile->def->apps[row];
    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    const double until_death = (death_ - now).seconds();
    const DistAttr dur = DistAttr::load(ar.duration);
    if (!dur.present()) {  // `End of Profile`
        raw = -1;
        return until_death;
    }
    raw = dur.outcome().value_or(-1);
    if (raw == kEndOfLastTask) return until_death;  // `End of Last Task`
    if (raw < 0) return until_death;
    return std::min(raw, until_death);
}

void ProfileMgr::spawn_enter() {
    if (ev_row_ >= rows_.size()) return;
    Row& r = rows_[ev_row_];
    const NamAppl& proto = mem_->profile->apps[ev_row_];
    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    double raw = -1;
    const double duration = application_duration(ev_row_, raw);
    const bool custom_last_task = raw == kEndOfLastTask && proto.def && proto.def->kind == AppKind::Custom;

    for (int k = 0; k < instances_per_spawn_; ++k) {
        NamAppl* inst = mem_->node->instances.add(proto);
        inst->application_duration = duration;
        inst->scaling_factor = k == 0 ? first_scaling_ : 1.0;
        inst->owner = self();
        inst->end_code = kCloseBase + static_cast<int>(ev_row_);
        const std::string model = manager_model(inst->def->kind);
        auto child = kp::op_pro_create(model, inst);
        if (!child) {
            (void)kp::op_sim_error(process::SimErrorKind::Warning, "cannot create an application manager", model);
            continue;
        }
        ++r.instances;
        (void)kp::op_pro_invoke(*child, nullptr);
    }
    // A standard application reports nothing: the profile manager schedules the close itself
    // (spec 8.3). A custom application with "End of Last Task" reports its own completion.
    if (!custom_last_task && duration >= 0) {
        const SimTime at = now + SimTime::from_seconds(duration);
        r.last_end = at;
        (void)kp::op_intrpt_schedule_self(at, kCloseBase + static_cast<int>(ev_row_));
        if (at == death_) schedule_end(death_);
    }
    // Concurrent repetition: the next instance is scheduled right away (spec 8.3).
    const ProfileAppRow& ar = mem_->profile->def->apps[ev_row_];
    if (ar.pattern == RepetitionPattern::Concurrent && (r.repetitions_left < 0 || r.repetitions_left > 0)) {
        if (r.repetitions_left > 0) r.repetitions_left -= 1;
        const DistAttr inter = DistAttr::load(ar.inter_repetition_time);
        const double gap = inter.present() ? inter.positive().value_or(0) : 0;
        const SimTime at = now + SimTime::from_seconds(gap);
        if (at <= death_) (void)kp::op_intrpt_schedule_self(at, static_cast<int>(ev_row_));
    }
}

void ProfileMgr::close_enter() {
    if (ev_row_ >= rows_.size()) return;
    Row& r = rows_[ev_row_];
    r.instances -= instances_per_spawn_;
    if (r.instances < 0) r.instances = 0;
    const ProfileAppRow& ar = mem_->profile->def->apps[ev_row_];
    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    bool advance = false;
    if (ar.pattern == RepetitionPattern::Serial) {
        if (r.repetitions_left < 0 || r.repetitions_left > 0) {
            if (r.repetitions_left > 0) r.repetitions_left -= 1;
            const DistAttr inter = DistAttr::load(ar.inter_repetition_time);
            const double gap = inter.present() ? inter.positive().value_or(0) : 0;
            const SimTime at = now + SimTime::from_seconds(gap);
            if (at <= death_)
                (void)kp::op_intrpt_schedule_self(at, static_cast<int>(ev_row_));
            else
                advance = true;
        } else {
            advance = true;
        }
    } else if (r.instances == 0) {
        advance = true;
    }
    if (advance) {
        r.finished = true;
        next_row(ev_row_);
    }
    // When the profile ends with its applications and nothing is left, the end interrupt is
    // moved to the current time (spec 8.4).
    if (ends_with_apps_ && std::all_of(rows_.begin(), rows_.end(), [](const Row& x) { return x.finished; }))
        schedule_end(now);
}

void ProfileMgr::next_row(std::size_t finished_row) {
    const ProfileDef& def = *mem_->profile->def;
    switch (def.mode) {
        case OperationMode::SerialOrdered:
            if (finished_row + 1 < rows_.size()) schedule_first_start(finished_row + 1);
            break;
        case OperationMode::SerialRandom: {
            std::vector<std::size_t> left;
            for (std::size_t i = 0; i < rows_.size(); ++i)
                if (!rows_[i].started && !rows_[i].finished) left.push_back(i);
            if (left.empty()) break;
            const double pick = kp::op_dist_uniform(static_cast<double>(left.size())).value_or(0);
            std::size_t idx = static_cast<std::size_t>(pick);
            if (idx >= left.size()) idx = left.size() - 1;
            schedule_first_start(left[idx]);
            break;
        }
        case OperationMode::Simultaneous: break;
    }
}

void ProfileMgr::end_enter() {
    if (!mem_) return;
    (void)kp::op_intrpt_schedule_process(mem_->clsvr, kp::op_sim_time().value_or(SimTime{}), mem_->end_code);
    // The managers of the standard applications are not killed here: each was given its own
    // duration and ends itself (spec 8.5). Their instance blocks are owned by the root process,
    // so they stay valid after this process is gone.
    (void)kp::op_pro_destroy(self());
}

}  // namespace netlab::apps
