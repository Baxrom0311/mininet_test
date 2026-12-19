#include "netlab/apps/std_apps.hpp"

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

namespace {

// The FSM shape every gna_*_cli shares: open (forced) -> send (unforced) -> close (forced).
FsmDef client_table(const char* model) {
    FsmDef d;
    d.model = model;
    d.initial = "open";
    d.states = {StateDef{"open", true, "open", "", "open the active session"},
                StateDef{"send", false, "", "dispatch", "send and receive"},
                // `close` is unforced and has no outgoing transition: its enter executive
                // writes the response time and destroys the process (spec 9.1).
                StateDef{"close", false, "close", "", "write the response time and die"}};
    d.transitions = {TransitionDef{"open", "send", "default", "", "tr_open"},
                     TransitionDef{"send", "close", "CLOSED", "", "tr_closed"},
                     TransitionDef{"send", "send", "default", "", "tr_data"}};
    d.doc = "one application session (spec 9)";
    return d;
}

FsmDef manager_table(const char* model, bool two_timers) {
    FsmDef d;
    d.model = model;
    d.initial = "init";
    d.states = {StateDef{"init", true, "init", "", "read the application parameters"},
                StateDef{"idle", false, "", "dispatch", ""},
                StateDef{"spawn", true, "spawn", "", "create one session"},
                StateDef{"end", true, "end", "", "the application instance is over"}};
    d.transitions = {TransitionDef{"init", "idle", "default", "", "tr_init"},
                     TransitionDef{"idle", "spawn", "SPAWN", "", "tr_spawn"},
                     TransitionDef{"idle", "end", "END", "", "tr_end"},
                     TransitionDef{"idle", "idle", "default", "", "tr_idle"},
                     TransitionDef{"spawn", "idle", "default", "", "tr_spawn_out"},
                     TransitionDef{"end", "idle", "default", "", "tr_end_out"}};
    // Our own state, in our own names and types -- the convention is in
    // sim/docs/model-authoring.md: this field describes what the class actually holds,
    // never a transliteration of the reference's declarations.
    d.state_vars = {"const process::FsmDef* table_", "ClientMem* mem_",
                    "std::int64_t app_id_, session_", "std::optional<packet::Ici> ici_",
                    "SimTime open_time_",
                    "bool established_, finished_, closing_, clean_close_",
                    "SegmentBuffer reassembly_", "TrafficStats traffic_",
                    two_timers ? "StatPair rt_download_, rt_upload_, size_download_, size_upload_"
                               : "StatPair rt_download_, size_download_, size_print_"};
    return d;
}

// Statistic group names of spec 9.
constexpr const char* kGroupFtp = "Client Ftp";
constexpr const char* kGroupEmail = "Client Email";
constexpr const char* kGroupPrint = "Client Print";

double positive_outcome(const DistAttr& d, double fallback) {
    if (!d.present()) return fallback;
    return d.positive().value_or(fallback);
}

}  // namespace

// ---- StdClient --------------------------------------------------------------------------------

const FsmDef& ftp_cli_table() {
    static const FsmDef d = client_table("gna_ftp_cli");
    return d;
}
const FsmDef& email_cli_table() {
    static const FsmDef d = client_table("gna_email_cli");
    return d;
}
const FsmDef& print_cli_table() {
    static const FsmDef d = client_table("gna_print_cli");
    return d;
}

void StdClient::bind(process::Binder& b) {
    b.exec("open", &StdClient::open_enter);
    b.exec("dispatch", &StdClient::dispatch);
    b.exec("close", &StdClient::close_enter);
    b.cond("CLOSED", &StdClient::finished);
}

void StdClient::open_enter() {
    mem_ = static_cast<ClientMem*>(parmem());
    if (!mem_ || !mem_->appl || !mem_->appl->node) return;
    const NamAppl& a = *mem_->appl;
    traffic_ = register_traffic_stats(mem_->group, mem_->global_group, a.stat_dim, a.annotation(),
                                      mem_->group != kGroupPrint);
    if (mem_->response_time == ClientMem::ResponseTime::Download || mem_->group == kGroupEmail)
        rt_download_ = register_stat_pair(mem_->group, mem_->global_group, "Download Response Time (sec)", a.stat_dim,
                                          a.annotation());
    if (mem_->response_time == ClientMem::ResponseTime::Upload || mem_->group == kGroupEmail)
        rt_upload_ = register_stat_pair(mem_->group, mem_->global_group, "Upload Response Time (sec)", a.stat_dim,
                                        a.annotation());
    if (mem_->group == kGroupFtp) {
        size_download_ = register_stat_pair(mem_->group, "", "Download File Size (bytes)", a.stat_dim, a.annotation());
        size_upload_ = register_stat_pair(mem_->group, "", "Upload File Size (bytes)", a.stat_dim, a.annotation());
    }
    if (mem_->group == kGroupPrint)
        size_print_ = register_stat_pair(mem_->group, "", "File Size (bytes)", a.stat_dim, a.annotation());

    app_id_ = a.node->root->attach_client(self());
    open_time_ = kp::op_sim_time().value_or(SimTime{});
    tpal::OpenRequest req;
    req.active = true;
    req.remote_address = mem_->server;
    req.service = a.app_name;
    req.protocol = a.protocol;
    req.remote_port = mem_->port;
    req.tos = a.def ? a.def->tos : 0;
    req.application_id = app_id_;
    req.application_type = static_cast<std::int32_t>(mem_->type);
    auto open = tpal::session_open(a.node->tpal_module, req);
    if (!open || !open->ok()) {
        (void)kp::op_sim_error(process::SimErrorKind::Warning, "application session open failed", a.app_name);
        a.node->root->detach_client(app_id_);
        release_mem();
        (void)kp::op_pro_destroy(self());
        return;
    }
    session_ = open->session_id;
    ici_ = open->req_ici;
}

void StdClient::dispatch() {
    if (!mem_) return;
    const auto type = kp::op_intrpt_type().value_or(IntrptType::Invalid);
    const int code = kp::op_intrpt_code().value_or(0);
    if (type == IntrptType::Remote) {
        if (code == tpal::kEvConfOpen || code == tpal::kEvIndOpen) {
            if (!established_) {
                established_ = true;
                established();
            }
        } else if (code == tpal::kEvIndClose || code == tpal::kEvConfClose) {
            clean_close_ = true;
            finished_ = true;
        } else if (code == tpal::kEvIndAbort) {
            finished_ = true;
        }
        return;
    }
    if (type == IntrptType::Stream) arrival();
}

void StdClient::established() {
    const NamAppl& a = *mem_->appl;
    if (mem_->size_stat == ClientMem::SizeStat::UploadFile) size_upload_.write(mem_->file_size);
    if (mem_->size_stat == ClientMem::SizeStat::PrintFile) size_print_.write(mem_->file_size);
    for (const GnaRequest& r : mem_->requests) {
        auto pk = gna_pk_create(r);
        if (!pk) continue;
        // The traffic statistics count the whole application packet, once, before it is
        // segmented (spec 9.1); only the server counts packets per segment.
        traffic_.on_sent(kp::op_pk_total_size_get(*pk).value_or(0));
        auto segments = SegmentBuffer::split(*pk, a.node->segment_bits);
        (void)kp::op_pk_destroy(*pk);
        if (!segments) continue;
        for (auto& seg : *segments) (void)tpal::session_send(std::move(seg.pk), a.node->tpal_out_stream, *ici_);
    }
}

void StdClient::arrival() {
    const NamAppl& a = *mem_->appl;
    auto pk = kp::op_pk_get(kp::op_intrpt_strm().value_or(0));
    if (!pk) return;
    auto head = gna_header(*pk);
    const bool close_confirm = head && head->command == kCmdCloseConfirm;
    // Statistics are written for the complete application packet, after reassembly (spec 9.1).
    auto complete = reassembly_.insert(session_, std::move(*pk), a.node->segment_bits);
    if (!complete) return;
    if (close_confirm && !closing_) {
        closing_ = true;
        (void)kp::op_pk_destroy(*complete);
        (void)tpal::session_close(a.node->tpal_module, *ici_);
        return;
    }
    const std::uint64_t bits = kp::op_pk_total_size_get(*complete).value_or(0);
    if (!close_confirm) {
        traffic_.on_received(bits);
        if (mem_->size_stat == ClientMem::SizeStat::DownloadFile)
            size_download_.write(static_cast<double>(bits) / 8.0);
    }
    (void)kp::op_pk_destroy(*complete);
}

void StdClient::close_enter() {
    if (!mem_) return;
    const NamAppl& a = *mem_->appl;
    if (clean_close_) {
        const double rt = (kp::op_sim_time().value_or(SimTime{}) - open_time_).seconds();
        if (mem_->response_time == ClientMem::ResponseTime::Download) rt_download_.write(rt);
        if (mem_->response_time == ClientMem::ResponseTime::Upload) rt_upload_.write(rt);
    }
    a.node->root->detach_client(app_id_);
    release_mem();
    (void)kp::op_pro_destroy(self());
}

// Hands the instance block back to the manager (which frees it) and destroys the manager when
// it was only waiting for this last client.
void StdClient::release_mem() {
    if (!mem_) return;
    StdManager* owner = mem_->owner;
    const ProHandle owner_handle = mem_->owner_handle;
    ClientMem* m = mem_;
    mem_ = nullptr;
    if (!owner) return;
    if (owner->client_finished(m)) (void)kp::op_pro_destroy(owner_handle);
}

// ---- StdManager -------------------------------------------------------------------------------

const FsmDef& ftp_mgr_table() {
    static const FsmDef d = manager_table("gna_ftp_mgr", false);
    return d;
}
const FsmDef& email_mgr_table() {
    static const FsmDef d = manager_table("gna_email_mgr", true);
    return d;
}
const FsmDef& print_mgr_table() {
    static const FsmDef d = manager_table("gna_print_mgr", false);
    return d;
}

void StdManager::bind(process::Binder& b) {
    b.exec("init", &StdManager::init_enter);
    b.exec("dispatch", &StdManager::dispatch);
    b.exec("spawn", &StdManager::spawn_enter);
    b.exec("end", &StdManager::end_enter);
    b.cond("SPAWN", &StdManager::is_spawn);
    b.cond("END", &StdManager::is_end);
}

void StdManager::init_enter() {
    appl_ = static_cast<NamAppl*>(parmem());
    if (!appl_ || !appl_->def) return;
    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    const double dur = appl_->application_duration;
    end_ = dur >= 0 ? now + SimTime::from_seconds(dur) : SimTime::max();
    // Interarrival distributions are loaded scaled by 1/scaling_factor (spec 6.4).
    const double inv = appl_->scaling_factor > 0 ? 1.0 / appl_->scaling_factor : 1.0;
    switch (kind_) {
        case Kind::Ftp:
            interarrival_ = DistAttr::load(appl_->def->ftp.inter_request, inv);
            size_ = DistAttr::load(appl_->def->ftp.file_size);
            mix_ = appl_->def->ftp.command_mix;
            (void)kp::op_intrpt_schedule_self(now, kCodeFirst);
            break;
        case Kind::Email:
            interarrival_ = DistAttr::load(appl_->def->email.send_interarrival, inv);
            interarrival2_ = DistAttr::load(appl_->def->email.recv_interarrival, inv);
            size_ = DistAttr::load(appl_->def->email.email_size);
            group_size_ = DistAttr::load(appl_->def->email.send_group_size);
            group_size2_ = DistAttr::load(appl_->def->email.recv_group_size);
            if (interarrival_.present()) (void)kp::op_intrpt_schedule_self(now, kCodeFirst);
            // The `None` symbol of the receive interarrival time is the constant
            // 100000000000000; an absent distribution means the same (spec 9.2).
            if (interarrival2_.present() && interarrival2_.mean() < 1e13)
                (void)kp::op_intrpt_schedule_self(now, kCodeSecond);
            break;
        case Kind::Print:
            interarrival_ = DistAttr::load(appl_->def->print.interarrival, inv);
            size_ = DistAttr::load(appl_->def->print.file_size);
            (void)kp::op_intrpt_schedule_self(now, kCodeFirst);
            break;
    }
    schedule_end();
}

void StdManager::schedule_end() {
    if (end_ == SimTime::max()) return;
    (void)kp::op_ev_cancel_if_pending(end_ev_);
    if (auto h = kp::op_intrpt_schedule_self(end_, kCodeEnd)) end_ev_ = *h;
}

// The reference schedules the spawn unconditionally and then, when it lands exactly on the end of
// the application, cancels the ending interrupt and schedules it again -- its own comment says
// "The interrupt can be then cancelled and scheduled again so this ending interrupt occurs last".
// Four managers carry that block verbatim: gna_ftp_mgr.pr.c:319-328, gna_email_mgr.pr.c:312-321
// and :415-424, gna_print_mgr.pr.c:287-296, gna_rlogin_mgr.pr.c:523-531. Without it the manager
// dies first and the request is never spawned, so an interarrival that divides the application
// duration produces one session fewer than the reference's. Finding P6.
void StdManager::schedule_next(SimTime at, int code) {
    if (at > end_) return;
    (void)kp::op_intrpt_schedule_self(at, code);
    if (at == end_) schedule_end();
}

void StdManager::dispatch() {
    action_ = Action::None;
    const auto type = kp::op_intrpt_type().value_or(IntrptType::Invalid);
    if (type != IntrptType::Self) return;
    code_ = kp::op_intrpt_code().value_or(0);
    if (code_ == kCodeEnd)
        action_ = Action::End;
    else if (code_ == kCodeFirst || code_ == kCodeSecond)
        action_ = Action::Spawn;
}

std::string StdManager::pick_server() {
    if (appl_->servers.empty()) return {};
    return tpal::server_name_select(appl_->servers).value_or(std::string{});
}

void StdManager::create_client(const char* model, ClientMem mem) {
    mem.owner = this;
    mem.owner_handle = self();
    appl_->node->retain(mem.appl);
    ClientMem* m = mem_.add(std::move(mem));
    auto child = kp::op_pro_create(model, m);
    if (!child) {
        (void)kp::op_sim_error(process::SimErrorKind::Warning, "cannot create an application client", model);
        appl_->node->release(m->appl);
        mem_.release(m);
        return;
    }
    ++live_clients_;
    (void)kp::op_pro_invoke(*child, nullptr);
}

bool StdManager::client_finished(ClientMem* m) {
    if (!m) return false;
    NodeInfo* node = m->appl ? m->appl->node : nullptr;
    if (node) node->release(m->appl);
    mem_.release(m);
    if (live_clients_ > 0) --live_clients_;
    return ended_ && live_clients_ == 0;
}

void StdManager::spawn_enter() {
    if (!appl_) return;
    switch (kind_) {
        case Kind::Ftp: spawn_ftp(); break;
        case Kind::Email: spawn_email(code_ == kCodeFirst); break;
        case Kind::Print: spawn_print(); break;
    }
}

void StdManager::spawn_ftp() {
    const double u = kp::op_dist_uniform(1.0).value_or(0);
    const bool get = u < mix_;  // `Command Mix (Get/Total)` is the GET fraction
    const double file_size = std::ceil(positive_outcome(size_, 1));
    ClientMem mem;
    mem.appl = appl_;
    mem.type = get ? AppType::FtpGet : AppType::FtpPut;
    mem.server = pick_server();
    mem.port = kPortFtp;
    mem.group = kGroupFtp;
    mem.global_group = "Ftp";
    mem.file_size = file_size;
    GnaRequest r;
    r.type = mem.type;
    r.app_name = appl_->app_name;
    r.command = kCmdClose;
    r.response_count = 1;
    if (get) {
        r.bytes = kFtpGetRequestBytes;
        r.response_bytes = file_size;
        mem.response_time = ClientMem::ResponseTime::Download;
        mem.size_stat = ClientMem::SizeStat::DownloadFile;
    } else {
        r.bytes = file_size;
        r.response_bytes = kFtpPutResponseBytes;
        mem.response_time = ClientMem::ResponseTime::Upload;
        mem.size_stat = ClientMem::SizeStat::UploadFile;
    }
    mem.requests.push_back(r);
    create_client("gna_ftp_cli", std::move(mem));

    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    const double gap = positive_outcome(interarrival_, -1);
    if (gap > 0) {
        const SimTime at = now + SimTime::from_seconds(gap);
        schedule_next(at, kCodeFirst);
    }
}

void StdManager::spawn_email(bool send) {
    const DistAttr& group = send ? group_size_ : group_size2_;
    const double count_raw = group.present() ? group.nonnegative().value_or(0) : 0;
    const int count = static_cast<int>(std::floor(count_raw));
    ClientMem mem;
    mem.appl = appl_;
    mem.type = send ? AppType::EmailSend : AppType::EmailRecv;
    mem.server = pick_server();
    mem.port = kPortEmail;
    mem.group = kGroupEmail;
    mem.global_group = "Email";
    if (send) {
        mem.response_time = ClientMem::ResponseTime::Upload;
        // n - 1 plain mails, then one that asks for the 16-byte acknowledgement and closes.
        for (int i = 0; i < count; ++i) {
            GnaRequest r;
            r.type = AppType::EmailSend;
            r.app_name = appl_->app_name;
            r.bytes = std::ceil(positive_outcome(size_, 1));
            if (i + 1 == count) {
                r.response_count = 1;
                r.response_bytes = kEmailResponseBytes;
                r.command = kCmdClose;
            } else {
                r.response_count = 0;
                r.response_bytes = 1;
            }
            mem.requests.push_back(r);
        }
    } else {
        mem.response_time = ClientMem::ResponseTime::Download;
        GnaRequest r;
        r.type = AppType::EmailRecv;
        r.app_name = appl_->app_name;
        r.bytes = kEmailRequestBytes;
        r.response_count = count;
        r.command = kCmdClose;
        for (int i = 0; i < count; ++i) r.list_of_sizes.push_back(std::ceil(positive_outcome(size_, 1)));
        if (!r.list_of_sizes.empty()) r.response_bytes = r.list_of_sizes.front();
        mem.requests.push_back(r);
    }
    // A send group of zero mails is not started; a receive group of zero is (spec 9.2).
    if (send && count == 0) {
        // nothing to send
    } else {
        create_client("gna_email_cli", std::move(mem));
    }
    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    const DistAttr& inter = send ? interarrival_ : interarrival2_;
    const double gap = positive_outcome(inter, -1);
    if (gap > 0) {
        const SimTime at = now + SimTime::from_seconds(gap);
        schedule_next(at, send ? kCodeFirst : kCodeSecond);
    }
}

void StdManager::spawn_print() {
    const double file_size = std::ceil(positive_outcome(size_, 1));
    ClientMem mem;
    mem.appl = appl_;
    mem.type = AppType::Print;
    mem.server = pick_server();
    mem.port = kPortPrint;
    mem.group = kGroupPrint;
    mem.global_group = "Print";
    mem.file_size = file_size;
    mem.size_stat = ClientMem::SizeStat::PrintFile;
    GnaRequest r;
    r.type = AppType::Print;
    r.app_name = appl_->app_name;
    r.bytes = file_size;
    r.response_count = 0;
    r.response_bytes = kPrinterAckBytes;
    r.command = kCmdClose;
    mem.requests.push_back(r);
    create_client("gna_print_cli", std::move(mem));

    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    const double gap = positive_outcome(interarrival_, -1);
    if (gap > 0) {
        const SimTime at = now + SimTime::from_seconds(gap);
        schedule_next(at, kCodeFirst);
    }
}

void StdManager::end_enter() {
    // The real model's `end` state frees its memory and destroys the process (spec 9.1); ours
    // can only go once its client processes are gone, because they own blocks of this store.
    ended_ = true;
    if (appl_) {
        appl_->node->release(appl_);
        appl_ = nullptr;
    }
    if (live_clients_ == 0) (void)kp::op_pro_destroy(self());
}

// ---- TransactionMgr ---------------------------------------------------------------------------

namespace {
FsmDef transaction_table(const char* model) {
    FsmDef d;
    d.model = model;
    d.initial = "open";
    d.states = {StateDef{"open", true, "open", "", "open the session"},
                StateDef{"idle", false, "", "dispatch", ""},
                StateDef{"transaction", true, "transaction", "", "send one request"},
                StateDef{"get response", true, "response", "", "a response arrived"},
                StateDef{"send close", true, "send_close", "", "send the application close"},
                StateDef{"close session", false, "close", "", "the session is over"}};
    d.transitions = {TransitionDef{"open", "idle", "default", "", "tr_open"},
                     TransitionDef{"idle", "transaction", "TRANSACTION", "", "tr_tx"},
                     TransitionDef{"idle", "get response", "RESPONSE", "", "tr_resp"},
                     TransitionDef{"idle", "send close", "SEND_CLOSE", "", "tr_sclose"},
                     TransitionDef{"idle", "close session", "CLOSED", "", "tr_closed"},
                     TransitionDef{"idle", "idle", "default", "", "tr_idle"},
                     TransitionDef{"transaction", "idle", "default", "", "tr_tx_out"},
                     TransitionDef{"get response", "idle", "default", "", "tr_resp_out"},
                     TransitionDef{"send close", "idle", "default", "", "tr_sclose_out"}};
    return d;
}
}  // namespace

const FsmDef& database_mgr_table() {
    static const FsmDef d = transaction_table("gna_database_mgr");
    return d;
}
const FsmDef& rlogin_mgr_table() {
    static const FsmDef d = transaction_table("gna_rlogin_mgr");
    return d;
}

void TransactionMgr::bind(process::Binder& b) {
    b.exec("open", &TransactionMgr::open_enter);
    b.exec("dispatch", &TransactionMgr::dispatch);
    b.exec("transaction", &TransactionMgr::transaction_enter);
    b.exec("response", &TransactionMgr::response_enter);
    b.exec("send_close", &TransactionMgr::send_close_enter);
    b.exec("close", &TransactionMgr::close_enter);
    b.cond("TRANSACTION", &TransactionMgr::is_transaction);
    b.cond("RESPONSE", &TransactionMgr::is_response);
    b.cond("SEND_CLOSE", &TransactionMgr::is_send_close);
    b.cond("CLOSED", &TransactionMgr::is_closed);
}

void TransactionMgr::open_enter() {
    appl_ = static_cast<NamAppl*>(parmem());
    if (!appl_ || !appl_->def || !appl_->node) return;
    const NamAppl& a = *appl_;
    const double inv = a.scaling_factor > 0 ? 1.0 / a.scaling_factor : 1.0;
    const char* group = kind_ == Kind::Database ? "Client DB" : "Client Remote Login";
    const char* gglobal = kind_ == Kind::Database ? "" : "Remote Login";
    traffic_ = register_traffic_stats(group, gglobal, a.stat_dim, a.annotation());
    if (kind_ == Kind::Database) {
        traffic_entry_ = register_traffic_stats("Client DB Entry", "DB Entry", a.stat_dim, a.annotation());
        traffic_query_ = register_traffic_stats("Client DB Query", "DB Query", a.stat_dim, a.annotation());
        rt_entry_ = register_stat_pair("Client DB Entry", "DB Entry", "Response Time (sec)", a.stat_dim,
                                       a.annotation());
        rt_query_ = register_stat_pair("Client DB Query", "DB Query", "Response Time (sec)", a.stat_dim,
                                       a.annotation());
        tx_size_entry_ = register_stat_pair("Client DB Entry", "", "Transaction Size (bytes)", a.stat_dim,
                                            a.annotation());
        tx_size_query_ = register_stat_pair("Client DB Query", "", "Transaction Size (bytes)", a.stat_dim,
                                            a.annotation());
        interarrival_ = DistAttr::load(a.def->database.interarrival, inv);
        size_ = DistAttr::load(a.def->database.size);
        mix_ = a.def->database.transaction_mix;
    } else {
        rt_ = register_stat_pair(group, gglobal, "Response Time (sec)", a.stat_dim, a.annotation());
        interarrival_ = DistAttr::load(a.def->rlogin.inter_command, inv);
        size_ = DistAttr::load(a.def->rlogin.terminal_traffic);
        second_ = DistAttr::load(a.def->rlogin.host_traffic);
    }

    app_id_ = a.node->root->attach_client(self());
    tpal::OpenRequest req;
    req.active = true;
    req.remote_address = a.servers.empty() ? std::string{} : tpal::server_name_select(a.servers).value_or("");
    req.service = a.app_name;
    req.protocol = a.protocol;
    req.remote_port = kind_ == Kind::Database ? kPortDatabase : kPortRemoteLogin;
    req.tos = a.def->tos;
    req.application_id = app_id_;
    req.application_type = static_cast<std::int32_t>(kind_ == Kind::Database ? AppType::Database
                                                                             : AppType::RemoteLogin);
    auto open = tpal::session_open(a.node->tpal_module, req);
    if (!open || !open->ok()) {
        (void)kp::op_sim_error(process::SimErrorKind::Warning, "application session open failed", a.app_name);
        a.node->root->detach_client(app_id_);
        a.node->release(appl_);
        appl_ = nullptr;
        (void)kp::op_pro_destroy(self());
        return;
    }
    session_ = open->session_id;
    ici_ = open->req_ici;
    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    death_ = a.application_duration >= 0 ? now + SimTime::from_seconds(a.application_duration) : SimTime::max();
    schedule_end();
}

void TransactionMgr::schedule_end() {
    if (death_ == SimTime::max()) return;
    (void)kp::op_ev_cancel_if_pending(end_ev_);
    if (auto h = kp::op_intrpt_schedule_self(death_, kCodeEnd)) end_ev_ = *h;
}

// gna_rlogin_mgr.pr.c:523-531 only. See StdManager::schedule_next and the Database note below.
void TransactionMgr::schedule_next(SimTime at, int code) {
    if (at > death_) return;
    (void)kp::op_intrpt_schedule_self(at, code);
    if (at == death_) schedule_end();
}

void TransactionMgr::dispatch() {
    ev_ = Ev::None;
    const auto type = kp::op_intrpt_type().value_or(IntrptType::Invalid);
    const int code = kp::op_intrpt_code().value_or(0);
    if (type == IntrptType::Self) {
        if (code == kCodeTransaction)
            ev_ = Ev::Transaction;
        else if (code == kCodeEnd)
            ev_ = Ev::SendClose;
        return;
    }
    if (type == IntrptType::Remote) {
        if (code == tpal::kEvConfOpen || code == tpal::kEvIndOpen) {
            // the first transaction is scheduled at the current simulation time (spec 9.4, 9.5)
            (void)kp::op_intrpt_schedule_self(kp::op_sim_time().value_or(SimTime{}), kCodeTransaction);
        } else if (code == tpal::kEvIndClose || code == tpal::kEvConfClose || code == tpal::kEvIndAbort) {
            ev_ = Ev::Closed;
        }
        return;
    }
    if (type == IntrptType::Stream) ev_ = Ev::Response;
}

void TransactionMgr::transaction_enter() {
    const NamAppl& a = *appl_;
    GnaRequest r;
    r.app_name = a.app_name;
    if (kind_ == Kind::Database) {
        const double u = kp::op_dist_uniform(1.0).value_or(0);
        const bool query = u < mix_;  // `Transaction Mix` is the query fraction
        const double tx = std::ceil(positive_outcome(size_, 1));
        r.type = AppType::Database;
        r.response_count = 1;
        if (query) {
            r.bytes = kDbFixedBytes;
            r.response_bytes = tx;
            r.type_of_request = kReqQuery;
        } else {
            r.bytes = tx;
            r.response_bytes = kDbFixedBytes;
            r.type_of_request = kReqEntry;
            tx_size_entry_.write(tx);
        }
    } else {
        const double cmd = std::ceil(positive_outcome(size_, 1));
        const double host = std::ceil(positive_outcome(second_, 1));
        r.type = AppType::RemoteLogin;
        r.bytes = cmd;
        r.echo_required = true;
        r.response_count = 1;
        r.response_bytes = cmd;
        r.list_of_sizes = {host};
    }
    auto pk = gna_pk_create(r);
    if (!pk) return;
    const std::uint64_t bits = kp::op_pk_total_size_get(*pk).value_or(0);
    traffic_.on_sent(bits);
    if (kind_ == Kind::Database)
        (r.type_of_request == kReqEntry ? traffic_entry_ : traffic_query_).on_sent(bits);
    auto segments = SegmentBuffer::split(*pk, a.node->segment_bits);
    (void)kp::op_pk_destroy(*pk);
    if (segments)
        for (auto& seg : *segments) (void)tpal::session_send(std::move(seg.pk), a.node->tpal_out_stream, *ici_);
    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    const double gap = positive_outcome(interarrival_, -1);
    if (gap > 0) {
        const SimTime at = now + SimTime::from_seconds(gap);
        if (kind_ == Kind::RemoteLogin) {
            schedule_next(at, kCodeTransaction);
        } else if (at <= death_) {
            // Database keeps the old behaviour on purpose: gna_database_mgr.pr.c has no
            // cancel-and-reschedule block and no "occurs last" comment -- its only two
            // op_ev_cancel calls are on the data and close handles -- so a transaction falling
            // exactly on the end of the application is lost there as well. Finding P6.
            (void)kp::op_intrpt_schedule_self(at, kCodeTransaction);
        }
    }
}

void TransactionMgr::response_enter() {
    const NamAppl& a = *appl_;
    auto pk = kp::op_pk_get(kp::op_intrpt_strm().value_or(0));
    if (!pk) return;
    auto head = gna_header(*pk);
    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    if (head && head->command == kCmdCloseConfirm) {
        (void)kp::op_pk_destroy(*pk);
        if (!closing_) {
            closing_ = true;
            (void)tpal::session_close(a.node->tpal_module, *ici_);
        }
        return;
    }
    // Everything is measured on the complete application packet (spec 9.4, 9.5).
    auto complete = reassembly_.insert(session_, std::move(*pk), a.node->segment_bits);
    if (!complete) return;
    const std::uint64_t bits = kp::op_pk_total_size_get(*complete).value_or(0);
    traffic_.on_received(bits);
    const SimTime stamp = kp::op_pk_stamp_time_get(*complete).value_or(now);
    const double rt = (now - stamp).seconds();
    if (kind_ == Kind::Database) {
        const bool entry = head && head->type_of_request == kReqEntry;
        (entry ? traffic_entry_ : traffic_query_).on_received(bits);
        (entry ? rt_entry_ : rt_query_).write(rt);
        if (!entry) tx_size_query_.write(static_cast<double>(bits) / 8.0);
    } else {
        rt_.write(rt);
    }
    (void)kp::op_pk_destroy(*complete);
}

void TransactionMgr::send_close_enter() {
    const NamAppl& a = *appl_;
    GnaRequest r;
    r.type = kind_ == Kind::Database ? AppType::Database : AppType::RemoteLogin;
    r.app_name = a.app_name;
    r.bytes = static_cast<double>(kCloseBytes);
    r.response_count = 0;
    r.command = kCmdClose;
    auto pk = gna_pk_create(r);
    if (!pk) return;
    (void)tpal::session_send(std::move(*pk), a.node->tpal_out_stream, *ici_);
}

void TransactionMgr::close_enter() {
    if (!appl_) return;
    appl_->node->root->detach_client(app_id_);
    appl_->node->release(appl_);
    appl_ = nullptr;
    (void)kp::op_pro_destroy(self());
}

}  // namespace netlab::apps
