#include "netlab/apps/clsvr.hpp"

#include <algorithm>
#include <cmath>

#include "netlab/apps/profile.hpp"
#include "netlab/apps/tpal.hpp"
#include "netlab/process/kp.hpp"

namespace netlab::apps {
namespace kp = netlab::process::kp;
using process::AttrValue;
using process::FsmDef;
using process::IntrptType;
using process::StateDef;
using process::TransitionDef;

// ---- statistic helpers ------------------------------------------------------------------------

void StatPair::write(double v) const {
    if (local.valid()) (void)kp::op_stat_write(local, v);
    if (global.valid()) (void)kp::op_stat_write(global, v);
}
void StatPair::write_rate(double v) const {
    write(v);
    write(0.0);
}
void TrafficStats::on_sent(std::uint64_t bits) const {
    sent_bytes.write_rate(static_cast<double>(bits) / 8.0);
    sent_packets.write_rate(1.0);
}
void TrafficStats::on_received(std::uint64_t bits) const {
    received_bytes.write_rate(static_cast<double>(bits) / 8.0);
    received_packets.write_rate(1.0);
}

StatPair register_stat_pair(std::string_view group, std::string_view global_group, std::string_view name, int dim,
                            std::string_view annotation) {
    StatPair p;
    if (dim != kNoLocalStat && !group.empty()) {
        const std::string n = std::string(group) + "." + std::string(name);
        if (auto h = kp::op_stat_reg(n, dim, process::StatScope::Local)) {
            p.local = *h;
            if (!annotation.empty()) (void)kp::op_stat_annotate(p.local, annotation);
        }
    }
    if (!global_group.empty()) {
        const std::string n = std::string(global_group) + "." + std::string(name);
        if (auto h = kp::op_stat_reg(n, process::kStatIndexNone, process::StatScope::Global)) p.global = *h;
    }
    return p;
}

TrafficStats register_traffic_stats(std::string_view group, std::string_view global_group, int dim,
                                    std::string_view annotation, bool with_received, bool with_sent) {
    TrafficStats t;
    if (with_sent) {
        t.sent_bytes = register_stat_pair(group, global_group, "Traffic Sent (bytes/sec)", dim, annotation);
        t.sent_packets = register_stat_pair(group, global_group, "Traffic Sent (packets/sec)", dim, annotation);
    }
    if (with_received) {
        t.received_bytes = register_stat_pair(group, global_group, "Traffic Received (bytes/sec)", dim, annotation);
        t.received_packets = register_stat_pair(group, global_group, "Traffic Received (packets/sec)", dim, annotation);
    }
    return t;
}

// ---- the FSM table ----------------------------------------------------------------------------

const FsmDef& clsvr_table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "gna_clsvr_mgr";
        d.initial = "init";
        // The real model synchronises with the lower layers through six self interrupts of code
        // -1 at t = 0 followed by -2 and -3 (spec 7.1). Our kernel orders simultaneous events by
        // (time, priority, module, sequence), so rounds of t = 0 self interrupts do not order
        // modules against each other; instead `init` is forced (it only reads attributes) and
        // the configuration runs on one self interrupt of code -3, which is still after every
        // begsim interrupt of the simulation, so TPAL is initialised by then.
        d.states = {
            StateDef{"init", true, "init", "", "read the node attributes"},
            StateDef{"start", false, "start", "start_exit", "configure the server and the clients"},
            StateDef{"wait", false, "", "wait", "dispatch"},
            StateDef{"open", true, "open", "", "a remote client took a passive session"},
            StateDef{"close", true, "close", "", "a server session closed"},
            StateDef{"svc_compl", true, "svc_compl", "", "a CPU job finished"},
            StateDef{"spawn_profile", true, "spawn_profile", "", "start one profile instance"},
            StateDef{"destroy_profile", true, "destroy_profile", "", "a profile instance ended"},
            StateDef{"arrival", true, "arrival", "", "a request for a server session"},
        };
        d.transitions = {
            TransitionDef{"init", "start", "default", "", "tr_init"},
            TransitionDef{"start", "wait", "default", "", "tr_start"},
            TransitionDef{"wait", "open", "IND_OPEN", "", "tr_open"},
            TransitionDef{"wait", "close", "IND_CLOSE", "", "tr_close"},
            TransitionDef{"wait", "svc_compl", "JOB_DONE", "", "tr_job"},
            TransitionDef{"wait", "spawn_profile", "SPAWN", "", "tr_spawn"},
            TransitionDef{"wait", "destroy_profile", "PROFILE_END", "", "tr_pend"},
            TransitionDef{"wait", "arrival", "ARRIVAL", "", "tr_arrival"},
            TransitionDef{"wait", "wait", "default", "", "tr_idle"},
            TransitionDef{"open", "wait", "default", "", "tr_open_out"},
            TransitionDef{"close", "wait", "default", "", "tr_close_out"},
            TransitionDef{"svc_compl", "wait", "default", "", "tr_job_out"},
            TransitionDef{"spawn_profile", "wait", "default", "", "tr_spawn_out"},
            TransitionDef{"destroy_profile", "wait", "default", "", "tr_pend_out"},
            TransitionDef{"arrival", "wait", "default", "", "tr_arrival_out"},
        };
        d.attributes = {
            process::AttrDef{"Segment Size", AttrValue{static_cast<double>(kSegmentSizeDefault)}, "bits",
                             "Application: Segment Size", {{"32,000", 32000}, {"64,000", 64000}}},
            process::AttrDef{"Cache Hit Rate", AttrValue{-1.0}, "%", "", {{"None", -1.0}}},
        };
        // Our own state, in our own names and types -- the convention is in
        // sim/docs/model-authoring.md: this field describes what the class actually holds,
        // never a transliteration of the reference's declarations.
        d.state_vars = {"EnvPtr env_",
                        "NodeInfo info_",
                        "Ev event_",
                        "std::vector<ServerService> services_",
                        "std::vector<ServerSession> sessions_",
                        "std::map<int, Job> jobs_",
                        "int next_job_",
                        "std::int64_t session_counter_",
                        "SegmentBuffer reassembly_",
                        "std::uint64_t open_server_sessions_"};
        d.intrpts.begsim = true;
        d.doc = "application client manager and generic server (spec 7)";
        return d;
    }();
    return def;
}

ClsvrMgr::ClsvrMgr(EnvPtr env) : env_(std::move(env)) {}

void ClsvrMgr::bind(process::Binder& b) {
    b.exec("init", &ClsvrMgr::init_enter);
    b.exec("start", &ClsvrMgr::start_enter);
    b.exec("start_exit", &ClsvrMgr::start_exit);
    b.exec("wait", &ClsvrMgr::wait_exit);
    b.exec("open", &ClsvrMgr::open_enter);
    b.exec("close", &ClsvrMgr::close_enter);
    b.exec("svc_compl", &ClsvrMgr::svc_compl_enter);
    b.exec("spawn_profile", &ClsvrMgr::spawn_profile_enter);
    b.exec("destroy_profile", &ClsvrMgr::destroy_profile_enter);
    b.exec("arrival", &ClsvrMgr::arrival_enter);
    b.cond("IND_OPEN", &ClsvrMgr::is_ind_open);
    b.cond("IND_CLOSE", &ClsvrMgr::is_ind_close);
    b.cond("JOB_DONE", &ClsvrMgr::is_job_done);
    b.cond("SPAWN", &ClsvrMgr::is_spawn);
    b.cond("PROFILE_END", &ClsvrMgr::is_profile_end);
    b.cond("ARRIVAL", &ClsvrMgr::is_arrival);
}

// ---- initialisation ---------------------------------------------------------------------------

void ClsvrMgr::init_enter() {
    const ObjId me = kp::op_id_self().value_or(kInvalidObjId);
    info_.env = env_;
    info_.app_module = me;
    info_.node = kp::op_id_parent(me).value_or(kInvalidObjId);
    info_.node_name = kp::op_ima_obj_hname_get(info_.node).value_or("node");
    info_.root = this;
    const double seg = kp::op_ima_obj_attr_get_dbl(me, "Segment Size").value_or(
        static_cast<double>(kSegmentSizeDefault));
    info_.segment_bits = seg > 0 ? static_cast<std::uint64_t>(seg) : kSegmentSizeDefault;
    if (auto d = kp::op_ima_sim_attr_get_dbl("duration"); d && *d > 0)
        info_.sim_duration = *d;
    else
        info_.sim_duration = env_->sim_duration();
    (void)kp::op_intrpt_schedule_self(kp::op_sim_time().value_or(SimTime{}), kCodeConfigure);
}

void ClsvrMgr::start_enter() {
    perf_load_tasks_ = register_stat_pair("Server Performance", "", "Load (tasks/sec)", kNoDim, "");
    perf_load_requests_ = register_stat_pair("Server Performance", "", "Load (requests/sec)", kNoDim, "");
    perf_task_time_ = register_stat_pair("Server Performance", "", "Task Processing Time (sec)", kNoDim, "");
}

void ClsvrMgr::start_exit() {
    const ObjId me = info_.app_module;
    if (auto t = tpal::find_tpal_module(info_.node)) info_.tpal_module = *t;
    // our output stream towards the tpal module
    if (auto* m = kp::op_kp_module()) {
        const auto& outs = m->out_streams();
        for (std::size_t i = 0; i < outs.size(); ++i)
            if (outs[i].dest_module == info_.tpal_module) info_.tpal_out_stream = static_cast<int>(i);
    }
    // `Application: Transport Protocol Specification` (spec 7.3): one transport per application
    // type; the `Default` row is TCP for everything but Voice and Video Conferencing.
    for (AppKind k : kAllAppKinds) transport_[k] = default_transport(k);
    if (auto all = kp::op_ima_obj_attr_get_str(me, "Transport Protocol"); all && !all->empty() && *all != "Default")
        for (auto& [k, v] : transport_) v = *all;
    for (AppKind k : kAllAppKinds)
        if (auto v = kp::op_ima_obj_attr_get_str(me, transport_attr_name(k)); v && !v->empty()) transport_[k] = *v;

    read_services();
    register_services();
    parse_profiles();
    start_profiles();
}

// ---- server configuration ---------------------------------------------------------------------

namespace {
std::vector<ObjId> compound_rows(ObjId owner, std::string_view name) {
    std::vector<ObjId> v;
    auto comp = kp::op_ima_obj_attr_get_objid(owner, name);
    if (!comp) return v;
    auto n = kp::op_topo_child_count(*comp, process::ObjType::Generic);
    if (!n) return v;
    for (int i = 0; i < *n; ++i)
        if (auto c = kp::op_topo_child(*comp, process::ObjType::Generic, i)) v.push_back(*c);
    return v;
}
std::string row_str(ObjId o, std::string_view n, std::string def = {}) {
    if (auto v = kp::op_ima_obj_attr_get_str(o, n)) return *v;
    return def;
}
double row_dbl(ObjId o, std::string_view n, double def) {
    if (auto v = kp::op_ima_obj_attr_get_dbl(o, n)) return *v;
    return def;
}
}  // namespace

std::string ClsvrMgr::server_group(AppKind k) const {
    switch (k) {
        case AppKind::RemoteLogin: return "Server Remote Login";
        case AppKind::Email: return "Server Email";
        case AppKind::Ftp: return "Server Ftp";
        case AppKind::Database: return "Server DB";
        case AppKind::Http: return "Server Http";
        case AppKind::Print: return "Server Print";
        default: return {};
    }
}

std::string ClsvrMgr::server_global_group(AppKind k, std::int32_t type_of_request) const {
    switch (k) {
        case AppKind::RemoteLogin: return "Remote Login";
        case AppKind::Email: return "Email";
        case AppKind::Ftp: return "Ftp";
        case AppKind::Http: return "HTTP";
        case AppKind::Print: return "Print";
        case AppKind::Database: return type_of_request == kReqEntry ? "DB Entry" : "DB Query";
        default: return {};
    }
}

void ClsvrMgr::read_services() {
    const ObjId me = info_.app_module;
    const auto rows = compound_rows(me, "Services");
    int dim = 0;
    for (ObjId row : rows) {
        const std::string name = row_str(row, "Name");
        if (name.empty()) continue;
        const std::string status = row_str(row, "Service Status", "Enabled");
        if (status == "Disabled") continue;
        std::vector<std::string> names;
        if (name == "All Services")
            names = env_->application_names();
        else
            names.push_back(name);
        for (const std::string& app_name : names) {
            auto def = env_->application(app_name);
            if (!def) {
                (void)kp::op_sim_error(process::SimErrorKind::Warning, "server: unknown application", app_name);
                continue;
            }
            // A transport specification of the form "tcp+udp" (the `Default` row of the custom
            // application, and `TCP + FC`) registers one service per protocol (spec 7.3).
            const std::string spec = transport_.count(def->kind) ? transport_[def->kind] : "tcp";
            const std::vector<std::string> protocols = split_transport_spec(spec);
            const int app_dim = dim;
            for (const std::string& protocol : protocols) {
            dim = app_dim;
            ServerService s;
            s.name = app_name;
            s.kind = def->kind;
            s.protocol = protocol;
            s.port = service_port(def->kind);
            if (def->kind == AppKind::Custom) s.port = def->custom.port;
            s.speed = row_dbl(row, "Processing Speed", kServerSpeedDefault);
            // `Overhead` is a double attribute. Reading it as a distribution string and
            // rebuilding the distribution from `std::to_string` lost every value below 5e-7 and
            // rounded the rest to six decimals, so the mean is kept as a double and the
            // normal(m, m^2/100) the service time draws from is built once, numerically.
            s.overhead_mean = row_dbl(row, "Overhead", kServerOverheadDefault);
            if (DistAttr d = DistAttr::load(row_str(row, "Overhead")); d.present())
                s.overhead_mean = d.mean();  // a distribution string, if a scenario wrote one
            s.overhead = s.overhead_mean > 0
                             ? DistAttr::make_normal(s.overhead_mean, s.overhead_mean * s.overhead_mean / 100.0)
                             : DistAttr{};
            s.popularity = row_dbl(row, "Selection Weight", kSelectionWeightDefault);
            const std::string tos = row_str(row, "Type of Service", "As Requested by Client");
            s.tos = tos == "As Requested by Client" ? -1 : static_cast<std::int32_t>(row_dbl(row, "Type of Service", 0));
            const std::string group = server_group(def->kind);
            const std::string gglobal = server_global_group(def->kind, kReqQuery);
            s.traffic = register_traffic_stats(group, gglobal, dim, app_name, true,
                                               /*with_sent=*/def->kind != AppKind::Print);
            s.load_sessions = register_stat_pair(group, "", "Load (sessions/sec)", dim, app_name);
            s.load_requests = register_stat_pair(group, "", "Load (requests/sec)", dim, app_name);
            s.task_time = register_stat_pair(group, "", "Task Processing Time (sec)", dim, app_name);
            services_.push_back(std::move(s));
            }
            dim = app_dim + 1;
        }
    }
}

void ClsvrMgr::register_services() {
    if (info_.tpal_module == kInvalidObjId) return;
    std::vector<std::pair<std::string, std::int32_t>> opened;
    for (std::size_t i = 0; i < services_.size(); ++i) {
        const ServerService& s = services_[i];
        ServiceRecord r;
        r.protocol = s.protocol;
        r.service = s.name;
        r.port = s.port;
        r.popularity = s.popularity;
        r.server_type = 0;
        (void)tpal::service_register(info_.tpal_module, r);
        // Only one passive session per distinct (protocol, port), even when several application
        // names map to it (spec 7.3). Port 103 (custom) is skipped: the custom application opens
        // its own connections.
        if (s.kind == AppKind::Custom) {
            // the custom application has no generic server session: a passive phase client
            // answers its requests instead (spec 7.3, 11)
            spawn_passive_phase(s.name);
            continue;
        }
        if (s.kind == AppKind::Voice || s.kind == AppKind::Video) {
            // voice and video have no standing server session: a passive called-party client
            // waits for the call instead (spec 7.1, 10.1)
            spawn_passive_media(s.kind, s.name);
            continue;
        }
        const std::pair<std::string, std::int32_t> key{s.protocol, s.port};
        if (std::find(opened.begin(), opened.end(), key) != opened.end()) continue;
        opened.push_back(key);
        open_passive(i);
    }
}

void ClsvrMgr::open_passive(std::size_t service) {
    if (service >= services_.size()) return;
    const ServerService& s = services_[service];
    ServerSession rec;
    if (++session_counter_ > kMaxSessionId) session_counter_ = 1;
    rec.app_id = next_app_id_++;
    rec.service = service;
    tpal::OpenRequest req;
    req.active = false;
    req.service = s.name;
    req.protocol = s.protocol;
    req.local_port = s.port;
    req.remote_port = tpal::kPortUnspec;
    req.tos = s.tos;
    req.application_id = rec.app_id;
    req.application_type = static_cast<std::int32_t>(default_app_type(s.kind));
    auto open = tpal::session_open(info_.tpal_module, req);
    if (!open || !open->ok()) {
        (void)kp::op_sim_error(process::SimErrorKind::Warning, "server: passive open failed", s.name);
        return;
    }
    rec.id = open->session_id;
    rec.ici = open->req_ici;
    sessions_.push_back(std::move(rec));
}

std::vector<ClsvrMgr::ServiceInfo> ClsvrMgr::server_services() const {
    std::vector<ServiceInfo> v;
    for (const ServerService& s : services_) v.push_back(ServiceInfo{s.name, s.protocol, s.port, s.popularity});
    return v;
}

void ClsvrMgr::spawn_passive_phase(const std::string& app_name) {
    auto def = env_->application(app_name);
    if (!def) return;
    NamAppl a;
    a.app_name = app_name;
    a.def = def;
    a.protocol = transport_.count(AppKind::Custom) ? transport_[AppKind::Custom] : "tcp";
    a.node = &info_;
    a.stat_dim = 0;
    a.application_duration = -1;
    NamAppl* inst = info_.instances.add(a);
    PhaseMem* pm = info_.phase_instances.add(PhaseMem{inst, nullptr, nullptr, ProHandle{}, {}, 0, 0, true});
    auto child = kp::op_pro_create("gna_phase_cli", pm);
    if (!child) {
        (void)kp::op_sim_error(process::SimErrorKind::Warning, "cannot create a passive phase client", app_name);
        info_.phase_instances.release(pm);
        info_.release(inst);
        return;
    }
    (void)kp::op_pro_invoke(*child, nullptr);
}

void ClsvrMgr::spawn_passive_media(AppKind kind, const std::string& app_name) {
    auto def = env_->application(app_name);
    if (!def) return;
    NamAppl a;
    a.app_name = app_name;
    a.def = def;
    a.protocol = transport_.count(kind) ? transport_[kind] : "udp";
    a.node = &info_;
    a.stat_dim = 0;
    a.application_duration = -1;  // the called party takes its duration from the caller
    NamAppl* inst = info_.instances.add(a);
    const char* model = kind == AppKind::Voice ? "gna_voice_called_mgr" : "gna_video_called_mgr";
    auto child = kp::op_pro_create(model, inst);
    if (!child) {
        (void)kp::op_sim_error(process::SimErrorKind::Warning, "cannot create a called party", model);
        info_.release(inst);
        return;
    }
    (void)kp::op_pro_invoke(*child, nullptr);
}

ClsvrMgr::ServerSession* ClsvrMgr::session_by_app_id(std::int64_t app_id) {
    auto it = std::find_if(sessions_.begin(), sessions_.end(), [app_id](const ServerSession& s) {
        return s.app_id == app_id;
    });
    return it == sessions_.end() ? nullptr : &*it;
}
ClsvrMgr::ServerSession* ClsvrMgr::session_by_id(std::int64_t id) {
    auto it = std::find_if(sessions_.begin(), sessions_.end(), [id](const ServerSession& s) { return s.id == id; });
    return it == sessions_.end() ? nullptr : &*it;
}

// ---- client bookkeeping -----------------------------------------------------------------------

std::int64_t ClsvrMgr::attach_client(ProHandle child) {
    const std::int64_t id = next_app_id_++;
    clients_[id] = child;
    return id;
}
void ClsvrMgr::detach_client(std::int64_t app_id) { clients_.erase(app_id); }

// ---- dispatch ---------------------------------------------------------------------------------

void ClsvrMgr::wait_exit() {
    event_ = Ev::None;
    ev_ici_.reset();
    ev_app_id_ = 0;
    ev_strm_ = -1;
    const auto type = kp::op_intrpt_type().value_or(IntrptType::Invalid);
    ev_code_ = kp::op_intrpt_code().value_or(0);
    const packet::Ici* ici = kp::op_intrpt_ici().value_or(nullptr);
    if (ici) ev_ici_ = *ici;
    std::int32_t sess_type = 0;
    if (ici) {
        if (auto v = kp::op_ici_attr_get_int64(*ici, "Application ID")) ev_app_id_ = *v;
        if (auto v = kp::op_ici_attr_get_int32(*ici, "Sess Type")) sess_type = *v;
    }

    if (type == IntrptType::Self) {
        if (ev_code_ >= kJobBase) {
            event_ = Ev::JobDone;
        } else if (ev_code_ >= 0 && ev_code_ < kProfileEndOffset) {
            event_ = Ev::Spawn;
        }
        return;
    }
    if (type == IntrptType::Process) {
        if (ev_code_ >= kProfileEndOffset) event_ = Ev::ProfileEnd;
        return;
    }
    if (type == IntrptType::Stream) ev_strm_ = kp::op_intrpt_strm().value_or(-1);

    // Interrupts that belong to a client child process are handed to it directly (spec 7.2).
    if (ev_app_id_ != 0) {
        auto it = clients_.find(ev_app_id_);
        if (it != clients_.end()) {
            if (kp::op_pro_valid(it->second)) {
                (void)kp::op_pro_invoke(it->second, nullptr);
            } else if (type == IntrptType::Stream && ev_strm_ >= 0) {
                if (auto pk = kp::op_pk_get(ev_strm_)) (void)kp::op_pk_destroy(*pk);
            }
            return;
        }
    }
    // Otherwise it belongs to a server session.
    if (type == IntrptType::Remote) {
        if (ev_code_ == tpal::kEvIndOpen)
            event_ = Ev::IndOpen;
        else if (ev_code_ == tpal::kEvIndClose || ev_code_ == tpal::kEvIndAbort)
            event_ = Ev::IndClose;
        return;
    }
    if (type == IntrptType::Stream && sess_type != tpal::kSessTypeActive) event_ = Ev::Arrival;
}

// ---- server behaviour -------------------------------------------------------------------------

void ClsvrMgr::open_enter() {
    ServerSession* s = session_by_app_id(ev_app_id_);
    if (!s) return;
    ++open_server_sessions_;
    perf_load_tasks_.write(static_cast<double>(open_server_sessions_));
    if (s->service < services_.size())
        services_[s->service].load_sessions.write(static_cast<double>(open_server_sessions_));
    // A standing passive session has been taken: open a fresh one for the same service.
    const std::size_t service = s->service;
    if (service < services_.size() && services_[service].kind != AppKind::Voice &&
        services_[service].kind != AppKind::Video)
        open_passive(service);
}

void ClsvrMgr::close_enter() {
    ServerSession* s = session_by_app_id(ev_app_id_);
    if (!s) return;
    // `gna_clsvr_mgr_session_cleanup` writes the per-application `Load (sessions/sec)` with the
    // *undecremented* count and only afterwards decrements and writes the global
    // `Server Performance.Load (tasks/sec)`, so on a close the per-application gauge lags by
    // one (spec 7.6, acceptance test 21d).
    if (s->service < services_.size())
        services_[s->service].load_sessions.write(static_cast<double>(open_server_sessions_));
    if (open_server_sessions_ > 0) --open_server_sessions_;
    perf_load_tasks_.write(static_cast<double>(open_server_sessions_));
    reassembly_.clear(s->id);
    const std::int64_t id = s->id;
    sessions_.erase(std::remove_if(sessions_.begin(), sessions_.end(),
                                   [id](const ServerSession& o) { return o.id == id; }),
                    sessions_.end());
}

void ClsvrMgr::arrival_enter() {
    if (ev_strm_ < 0) return;
    auto pk = kp::op_pk_get(ev_strm_);
    if (!pk) return;
    ServerSession* s = session_by_app_id(ev_app_id_);
    if (!s) {
        (void)kp::op_pk_destroy(*pk);
        return;
    }
    // The arrival statistics count the complete application packet, after reassembly: only the
    // response path counts packets per segment (spec 7.6, verified in the installation).
    auto complete = reassembly_.insert(s->id, std::move(*pk), info_.segment_bits);
    if (!complete) return;
    if (s->service < services_.size())
        services_[s->service].traffic.on_received(kp::op_pk_total_size_get(*complete).value_or(0));
    process_request(*s, std::move(*complete));
}

double ClsvrMgr::service_time_compute(const ServerService& svc, AppKind, double bytes, bool) {
    // `Overhead` is a mean: the service time uses normal(overhead, overhead^2/100) when the
    // overhead is positive, and a constant 0 otherwise (spec 7.6). The distribution is built
    // once per service row in read_services(), so nothing is formatted or parsed per request;
    // it is drawn from the same process RNG stream in the same order.
    const double overhead =
        svc.overhead.present() ? svc.overhead.outcome().value_or(svc.overhead_mean) : 0.0;
    return overhead + bytes / svc.speed;
}

void ClsvrMgr::process_request(ServerSession& s, packet::Packet pk) {
    auto head = gna_header(pk);
    if (!head) {
        (void)kp::op_pk_destroy(pk);
        return;
    }
    ServerService& svc = services_[s.service];

    const std::uint64_t bits = head->bits;
    // A one-byte packet carrying CLOSE is an explicit application close (spec 7.6).
    if (head->command == kCmdClose && bits <= 8) {
        (void)kp::op_pk_destroy(pk);
        send_close_confirm(s);
        return;
    }
    if (head->command == kCmdClose) s.close_received = true;

    // response generation
    std::optional<packet::Packet> response;
    double response_bytes = 0;
    int responses_left = 0;
    std::vector<double> sizes = head->list_of_sizes;
    std::size_t size_index = 0;
    if (head->echo_required) {
        auto copy = kp::op_pk_copy(pk);
        if (copy) {
            response = std::move(*copy);
            response_bytes = static_cast<double>(bits) / 8.0;
        }
        responses_left = head->response_count;
    } else if (head->response_count > 0) {
        auto copy = kp::op_pk_copy(pk);
        if (copy) {
            response = std::move(*copy);
            response_bytes = !sizes.empty() ? sizes[0] : head->response_bits / 8.0;
            if (!sizes.empty()) size_index = 1;
        }
        responses_left = head->response_count - 1;
    }
    const std::int32_t command = head->command;
    const AppKind kind = svc.kind;
    const std::int32_t type_of_request = head->type_of_request;
    const double request_bytes = static_cast<double>(bits) / 8.0;
    (void)kp::op_pk_destroy(pk);

    if (!response) {
        if (command == kCmdClose) send_close_confirm(s);
        return;
    }
    // The service time is based on the response size for the download-type applications and on
    // the request size otherwise (spec 7.6).
    const bool by_response = kind == AppKind::Ftp ? head->type == AppType::FtpGet
                             : kind == AppKind::Email ? head->type == AppType::EmailRecv
                             : kind == AppKind::Database ? type_of_request == kReqQuery
                             : kind == AppKind::Http;
    const double size_bytes = by_response ? response_bytes : request_bytes;
    Job job;
    job.id = next_job_++;
    job.session = s.id;
    job.service = s.service;
    job.responses_left = responses_left;
    job.response_bytes = response_bytes;
    job.sizes = std::move(sizes);
    job.size_index = size_index;
    job.command = command;
    job.arrival = kp::op_sim_time().value_or(SimTime{});
    job.response = std::move(response);
    const double service_time = service_time_compute(svc, kind, size_bytes, by_response);
    // `Load (requests/sec)` is a job-occupancy step, written 1.0 when the job is created and
    // 0.0 when it is destroyed, not an instantaneous pair at the request instant (spec 7.6).
    svc.load_requests.write(1.0);
    perf_load_requests_.write(1.0);
    ++s.jobs;
    const int job_id = job.id;
    jobs_[job_id] = std::move(job);
    (void)kp::op_intrpt_schedule_self(kp::op_sim_time().value_or(SimTime{}) + SimTime::from_seconds(service_time),
                                      kJobBase + job_id);
}

void ClsvrMgr::send_close_confirm(ServerSession& s) {
    GnaRequest r;
    r.type = AppType::Custom;
    r.bytes = static_cast<double>(kCloseConfirmBits) / 8.0;
    r.command = kCmdCloseConfirm;
    auto pk = gna_pk_create(r);
    if (!pk) return;
    (void)tpal::session_send(std::move(*pk), info_.tpal_out_stream, s.ici);
}

void ClsvrMgr::svc_compl_enter() {
    const int id = ev_code_ - kJobBase;
    auto it = jobs_.find(id);
    if (it == jobs_.end()) return;
    Job job = std::move(it->second);
    jobs_.erase(it);
    ServerSession* s = session_by_id(job.session);
    if (!s) {
        if (job.response) (void)kp::op_pk_destroy(*job.response);
        return;
    }
    ServerService& svc = services_[job.service];
    packet::Packet resp = std::move(*job.response);
    std::uint64_t size_bits = static_cast<std::uint64_t>(job.response_bytes * 8.0);
    if (size_bits <= 0) size_bits = 16;
    (void)kp::op_pk_total_size_set(resp, size_bits);
    (void)kp::op_pk_nfd_set_int32(resp, "response count", 0);
    (void)kp::op_pk_nfd_set_int32(resp, "command", kCmdNone);

    // further responses of the same request: a copy with the next size from `list of sizes`,
    // service time = size/(8 P) without the overhead (spec 7.6)
    if (job.responses_left > 0) {
        Job next = job;
        next.id = next_job_++;
        next.responses_left = job.responses_left - 1;
        if (next.size_index < next.sizes.size()) {
            next.response_bytes = next.sizes[next.size_index];
            ++next.size_index;
        }
        auto copy = kp::op_pk_copy(resp);
        if (copy) {
            next.response = std::move(*copy);
            const double st = next.response_bytes / svc.speed;
            const int next_id = next.id;
            jobs_[next_id] = std::move(next);
            (void)kp::op_intrpt_schedule_self(
                kp::op_sim_time().value_or(SimTime{}) + SimTime::from_seconds(st), kJobBase + next_id);
        }
    } else {
        --s->jobs;
        if (s->jobs < 0) s->jobs = 0;
    }

    svc.traffic.sent_bytes.write_rate(static_cast<double>(size_bits) / 8.0);
    auto segments = SegmentBuffer::split(resp, info_.segment_bits);
    (void)kp::op_pk_destroy(resp);
    if (segments)
        for (auto& seg : *segments) {
            svc.traffic.sent_packets.write_rate(1.0);
            (void)tpal::session_send(std::move(seg.pk), info_.tpal_out_stream, s->ici);
        }

    if (job.responses_left <= 0) {
        // The job is over: one `Task Processing Time (sec)` sample per job, not per response
        // packet, and the `Load (requests/sec)` occupancy drops back to zero (spec 7.6).
        const double processing = (kp::op_sim_time().value_or(SimTime{}) - job.arrival).seconds();
        perf_task_time_.write(processing);
        svc.task_time.write(processing);
        perf_load_requests_.write(0.0);
        svc.load_requests.write(0.0);
        if (s->close_received || job.command == kCmdClose)
            if (s->jobs == 0) send_close_confirm(*s);
    }
}

// ---- client side: profiles --------------------------------------------------------------------

void ClsvrMgr::parse_profiles() {
    const ObjId me = info_.app_module;
    // `Application: Destination Preferences`: rows {Symbolic Name, Application, Actual Name
    // rows {Name, Selection Weight}} (spec 7.4 step 4).
    for (ObjId row : compound_rows(me, "Destination Preferences")) {
        const std::string sym = row_str(row, "Symbolic Name");
        const std::string app = row_str(row, "Application", "All Applications");
        std::vector<tpal::ActualServer> servers;
        for (ObjId a : compound_rows(row, "Actual Name")) {
            tpal::ActualServer s;
            s.name = row_str(a, "Name");
            s.weight = row_dbl(a, "Selection Weight", 1.0);
            if (!s.name.empty()) servers.push_back(std::move(s));
        }
        if (!sym.empty() && !servers.empty()) {
            destination_preferences_[sym + "\n" + app] = servers;
            info_.destinations[sym] = servers;
        }
    }

    for (ObjId row : compound_rows(me, "Supported Profiles")) {
        const std::string name = row_str(row, "Profile Name");
        if (name.empty() || name == "None") continue;
        const double traffic_type = row_dbl(row, "Traffic Type", 100);
        if (traffic_type != 100) continue;  // background-only rows are skipped
        auto def = env_->profile(name);
        if (!def) {
            (void)kp::op_sim_error(process::SimErrorKind::Warning, "missing profile", name);
            continue;
        }
        NamProfile p;
        p.def = def;
        p.index = static_cast<int>(profiles_.size());
        for (const ProfileAppRow& ar : def->apps) {
            auto app = env_->application(ar.name);
            if (!app) {
                (void)kp::op_sim_error(process::SimErrorKind::Warning, "missing application", ar.name);
                continue;
            }
            NamAppl a;
            a.profile_name = name;
            a.app_name = ar.name;
            a.def = app;
            a.protocol = transport_.count(app->kind) ? transport_[app->kind] : "tcp";
            a.symbolic_server = app->symbolic_server;
            a.node = &info_;
            a.stat_dim = stat_dim_[app->kind]++;
            if (a.stat_dim >= stat_dim_limit(app->kind) && app->kind != AppKind::Http) a.stat_dim = kNoLocalStat;
            // Destination Preferences: a row for this symbolic name and this application (or
            // "All Applications") gives the actual server list with normalised weights.
            for (const std::string& key : {a.symbolic_server + "\n" + ar.name,
                                           a.symbolic_server + "\nAll Applications"}) {
                auto it = destination_preferences_.find(key);
                if (it != destination_preferences_.end()) {
                    a.servers = it->second;
                    break;
                }
            }
            p.apps.push_back(std::move(a));
        }
        profiles_.push_back(std::move(p));
        profile_state_.emplace_back();
    }
}

void ClsvrMgr::start_profiles() {
    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    for (std::size_t i = 0; i < profiles_.size(); ++i) {
        const ProfileDef& def = *profiles_[i].def;
        const DistAttr start = DistAttr::load(def.start_time);
        double t = 0;
        if (start.present()) t = start.nonnegative().value_or(0);
        const DistAttr reps = DistAttr::load(def.repetitions);
        ProfileState& st = profile_state_[i];
        if (!reps.present()) {
            st.unlimited = true;
            st.rep_index = -1;
        } else {
            st.rep_index = std::floor(reps.nonnegative().value_or(0)) + 1;
        }
        if (t < info_.sim_duration)
            (void)kp::op_intrpt_schedule_self(now + SimTime::from_seconds(t), static_cast<int>(i));
    }
}

void ClsvrMgr::next_profile_schedule(std::size_t i) {
    ProfileState& st = profile_state_[i];
    const ProfileDef& def = *profiles_[i].def;
    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    const DistAttr duration = DistAttr::load(def.duration);
    if (duration.present())
        st.duration = duration.outcome().value_or(-1);
    else
        st.duration = info_.sim_duration - now.seconds();  // `End of Simulation`
    if (!st.unlimited && st.rep_index > 0) st.rep_index -= 1;
    if (def.pattern == RepetitionPattern::Concurrent && (st.unlimited || st.rep_index > 0)) {
        const DistAttr inter = DistAttr::load(def.inter_repetition_time);
        const double gap = inter.present() ? inter.positive().value_or(0) : 0;
        if (now.seconds() + gap < info_.sim_duration)
            (void)kp::op_intrpt_schedule_self(now + SimTime::from_seconds(gap), static_cast<int>(i));
    }
}

void ClsvrMgr::spawn_profile_enter() {
    const std::size_t i = static_cast<std::size_t>(ev_code_);
    if (i >= profiles_.size()) return;
    next_profile_schedule(i);
    spawn_profile(i);
}

void ClsvrMgr::spawn_profile(std::size_t i) {
    ProfileState& st = profile_state_[i];
    ProfileMem* mem = profile_mem_.add(ProfileMem{&profiles_[i], &info_, info_.node_name,
                                                  static_cast<int>(i), kProfileEndOffset + static_cast<int>(i),
                                                  self()});
    auto child = kp::op_pro_create("gna_profile_mgr", mem);
    if (!child) {
        (void)kp::op_sim_error(process::SimErrorKind::Warning, "cannot create a profile manager", "");
        profile_mem_.release(mem);
        return;
    }
    st.mem = mem;
    st.manager = *child;
    st.running = true;
    profile_duration_ = st.duration;
    (void)kp::op_pro_invoke(*child, &profile_duration_);
}

void ClsvrMgr::destroy_profile_enter() {
    const std::size_t i = static_cast<std::size_t>(ev_code_ - kProfileEndOffset);
    if (i >= profiles_.size()) return;
    ProfileState& st = profile_state_[i];
    st.running = false;
    // The profile manager destroyed itself before sending this interrupt (spec 8.5), so its
    // instance block can go.
    profile_mem_.release(st.mem);
    st.mem = nullptr;
    const ProfileDef& def = *profiles_[i].def;
    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    if (def.pattern == RepetitionPattern::Serial && (st.unlimited || st.rep_index > 0)) {
        const DistAttr inter = DistAttr::load(def.inter_repetition_time);
        const double gap = inter.present() ? inter.positive().value_or(0) : 0;
        if (now.seconds() + gap < info_.sim_duration)
            (void)kp::op_intrpt_schedule_self(now + SimTime::from_seconds(gap), static_cast<int>(i));
    }
}

}  // namespace netlab::apps
