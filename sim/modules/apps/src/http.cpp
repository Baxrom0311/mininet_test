#include "netlab/apps/http.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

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
constexpr const char* kGroup = "Client Http";
constexpr const char* kGlobal = "HTTP";
}  // namespace

// ---- the connection process -------------------------------------------------------------------

const FsmDef& http_cli_table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "gna_http_cli";
        d.initial = "open";
        d.states = {StateDef{"open", true, "open", "", "open the connection"},
                    StateDef{"wait", false, "", "dispatch", "requests and responses"},
                    StateDef{"closed", false, "closed", "", "the connection is gone"}};
        d.transitions = {TransitionDef{"open", "wait", "default", "", "tr_open"},
                         TransitionDef{"wait", "closed", "CLOSED", "", "tr_closed"},
                         TransitionDef{"wait", "wait", "default", "", "tr_wait"}};
        return d;
    }();
    return def;
}

void HttpClient::bind(process::Binder& b) {
    b.exec("open", &HttpClient::open_enter);
    b.exec("dispatch", &HttpClient::dispatch);
    b.exec("closed", &HttpClient::closed_enter);
    b.cond("CLOSED", &HttpClient::is_closed);
}

void HttpClient::open_enter() {
    mem_ = static_cast<HttpConnMem*>(parmem());
    if (!mem_ || !mem_->appl || !mem_->appl->node) return;
    const NamAppl& a = *mem_->appl;
    traffic_ = register_traffic_stats(kGroup, kGlobal, a.stat_dim, a.annotation());
    object_rt_ = register_stat_pair(kGroup, kGlobal, "Object Response Time (seconds)", a.stat_dim, a.annotation());
    downloaded_objects_ = register_stat_pair(kGroup, kGlobal, "Downloaded Objects", a.stat_dim, a.annotation());
    request_size_ = DistAttr::load(a.def ? a.def->http.request_size : "constant (350)");

    app_id_ = a.node->root->attach_client(self());
    tpal::OpenRequest req;
    req.active = true;
    req.remote_address = mem_->server;
    req.service = a.app_name;
    req.protocol = a.protocol;
    req.remote_port = kPortHttp;
    req.tos = a.def ? a.def->tos : 0;
    req.application_id = app_id_;
    req.application_type = static_cast<std::int32_t>(AppType::Http);
    auto open = tpal::session_open(a.node->tpal_module, req);
    if (!open || !open->ok()) {
        (void)kp::op_sim_error(process::SimErrorKind::Warning, "http: connection open failed", a.app_name);
        a.node->root->detach_client(app_id_);
        (void)kp::op_pro_destroy(self());
        return;
    }
    session_ = open->session_id;
    ici_ = open->req_ici;
    // A batch may already be waiting (the manager invokes us right after creating us).
    if (auto* batch = static_cast<HttpBatch*>(argmem())) {
        batch_ = *batch;
        have_batch_ = true;
    }
}

void HttpClient::dispatch() {
    if (!mem_) return;
    // The manager hands us a batch through argmem; the root process invokes us with a null
    // argmem when it routes one of our TPAL interrupts to us.
    if (auto* batch = static_cast<HttpBatch*>(argmem())) {
        batch_ = *batch;
        have_batch_ = true;
        if (established_) send_batch();
        return;
    }
    const auto type = kp::op_intrpt_type().value_or(IntrptType::Invalid);
    const int code = kp::op_intrpt_code().value_or(0);
    if (type == IntrptType::Remote) {
        if (code == tpal::kEvConfOpen || code == tpal::kEvIndOpen) {
            established_ = true;
            if (have_batch_) send_batch();
        } else if (code == tpal::kEvIndClose || code == tpal::kEvConfClose || code == tpal::kEvIndAbort) {
            closed_ = true;
        }
        return;
    }
    if (type == IntrptType::Process && code == kCodeClose) {
        if (!closing_) {
            closing_ = true;
            (void)tpal::session_close(mem_->appl->node->tpal_module, *ici_);
        }
        return;
    }
    if (type == IntrptType::Stream) arrival();
}

void HttpClient::send_batch() {
    have_batch_ = false;
    const NamAppl& a = *mem_->appl;
    outstanding_ = static_cast<int>(batch_.object_bytes.size());
    const bool close_cmd = batch_.command == kHttpGetClose || batch_.command == kHttpRtrvClose ||
                           batch_.command == kHttpClose;
    for (std::size_t i = 0; i < batch_.object_bytes.size(); ++i) {
        GnaRequest r;
        r.type = AppType::Http;
        r.app_name = a.app_name;
        r.bytes = std::ceil(request_size_.present() ? request_size_.positive().value_or(350) : 350);
        r.response_count = 1;
        r.response_bytes = batch_.object_bytes[i];
        r.http_command = batch_.command;
        r.http_object_name = batch_.object_group;
        r.dest_server_name = mem_->server;
        // The CLOSE command rides on the last request of the batch.
        if (close_cmd && i + 1 == batch_.object_bytes.size()) r.command = kCmdClose;
        auto pk = gna_pk_create(r);
        if (!pk) continue;
        traffic_.on_sent(kp::op_pk_total_size_get(*pk).value_or(0));
        auto segments = SegmentBuffer::split(*pk, a.node->segment_bits);
        (void)kp::op_pk_destroy(*pk);
        if (!segments) continue;
        for (auto& seg : *segments) (void)tpal::session_send(std::move(seg.pk), a.node->tpal_out_stream, *ici_);
    }
}

void HttpClient::arrival() {
    const NamAppl& a = *mem_->appl;
    auto pk = kp::op_pk_get(kp::op_intrpt_strm().value_or(0));
    if (!pk) return;
    auto head = gna_header(*pk);
    if (head && head->command == kCmdCloseConfirm) {
        // The connection close is driven by the manager and by the CLOSE command; the
        // confirmation itself is ignored (spec 9.6).
        (void)kp::op_pk_destroy(*pk);
        return;
    }
    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    auto complete = reassembly_.insert(session_, std::move(*pk), a.node->segment_bits);
    if (!complete) return;
    traffic_.on_received(kp::op_pk_total_size_get(*complete).value_or(0));
    const SimTime stamp = kp::op_pk_stamp_time_get(*complete).value_or(now);
    (void)kp::op_pk_destroy(*complete);
    object_rt_.write((now - stamp).seconds());
    downloaded_objects_.write(1.0);
    if (--outstanding_ > 0) return;
    // the batch is complete: tell the manager
    auto ici = kp::op_ici_create(kFmtHttpSessInfo);
    if (ici) {
        (void)kp::op_ici_attr_set_int32(*ici, "server_index", mem_->server_index);
        (void)kp::op_ici_attr_set_int32(*ici, "session_key", mem_->key);
        (void)kp::op_ici_attr_set_int32(*ici, "http_command", batch_.command);
        (void)kp::op_ici_install(*ici);
    }
    const int code = batch_.command == kHttpGet || batch_.command == kHttpGetClose ? HttpMgr::kCodeHeaderDone
                                                                                   : HttpMgr::kCodeBatchDone;
    (void)kp::op_intrpt_schedule_process(mem_->manager, now, code);
    (void)kp::op_ici_install(std::nullopt);
    if (mem_->close_after_batch && !closing_) {
        closing_ = true;
        (void)tpal::session_close(a.node->tpal_module, *ici_);
    }
}

void HttpClient::closed_enter() {
    if (!mem_) return;
    const NamAppl& a = *mem_->appl;
    auto ici = kp::op_ici_create(kFmtHttpSessInfo);
    if (ici) {
        (void)kp::op_ici_attr_set_int32(*ici, "server_index", mem_->server_index);
        (void)kp::op_ici_attr_set_int32(*ici, "session_key", mem_->key);
        (void)kp::op_ici_install(*ici);
    }
    (void)kp::op_intrpt_schedule_process(mem_->manager, kp::op_sim_time().value_or(SimTime{}),
                                         HttpMgr::kCodeClientClosed);
    (void)kp::op_ici_install(std::nullopt);
    a.node->root->detach_client(app_id_);
    (void)kp::op_pro_destroy(self());
}

// ---- the page manager -------------------------------------------------------------------------

const FsmDef& http_mgr_table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "gna_http_mgr";
        d.initial = "init";
        d.states = {StateDef{"init", true, "init", "", "parse the page description"},
                    StateDef{"wait", false, "", "dispatch", ""},
                    StateDef{"first_page", true, "first_page", "", "request the header object"},
                    StateDef{"inline", true, "inline", "", "request the inline objects"},
                    StateDef{"objects retrieved", true, "retrieved", "", "a batch completed"},
                    StateDef{"client closed", true, "client_closed", "", "a connection closed"},
                    StateDef{"close manager", true, "end", "", "the application instance is over"}};
        d.transitions = {TransitionDef{"init", "wait", "default", "", "tr_init"},
                         TransitionDef{"wait", "first_page", "FIRST_PAGE", "", "tr_page"},
                         TransitionDef{"wait", "inline", "INLINE", "", "tr_inline"},
                         TransitionDef{"wait", "objects retrieved", "RETRIEVED", "", "tr_retr"},
                         TransitionDef{"wait", "client closed", "CLIENT_CLOSED", "", "tr_cclosed"},
                         TransitionDef{"wait", "close manager", "END", "", "tr_end"},
                         TransitionDef{"wait", "wait", "default", "", "tr_wait"},
                         TransitionDef{"first_page", "wait", "default", "", "tr_page_out"},
                         TransitionDef{"inline", "wait", "default", "", "tr_inline_out"},
                         TransitionDef{"objects retrieved", "wait", "default", "", "tr_retr_out"},
                         TransitionDef{"client closed", "wait", "default", "", "tr_cclosed_out"},
                         TransitionDef{"close manager", "wait", "default", "", "tr_end_out"}};
        return d;
    }();
    return def;
}

void HttpMgr::bind(process::Binder& b) {
    b.exec("init", &HttpMgr::init_enter);
    b.exec("dispatch", &HttpMgr::dispatch);
    b.exec("first_page", &HttpMgr::first_page_enter);
    b.exec("inline", &HttpMgr::inline_enter);
    b.exec("retrieved", &HttpMgr::retrieved_enter);
    b.exec("client_closed", &HttpMgr::client_closed_enter);
    b.exec("end", &HttpMgr::end_enter);
    b.cond("FIRST_PAGE", &HttpMgr::is_first_page);
    b.cond("INLINE", &HttpMgr::is_inline);
    b.cond("RETRIEVED", &HttpMgr::is_retrieved);
    b.cond("CLIENT_CLOSED", &HttpMgr::is_client_closed);
    b.cond("END", &HttpMgr::is_end);
}

void HttpMgr::init_enter() {
    appl_ = static_cast<NamAppl*>(parmem());
    if (!appl_ || !appl_->def || !appl_->node) return;
    const NamAppl& a = *appl_;
    const HttpDef& h = a.def->http;
    version_ = h.version;
    max_connections_ = h.max_connections;
    pipelined_ = h.pipelined_requests;
    initial_repeat_ = h.initial_repeat_probability;
    const double inv = a.scaling_factor > 0 ? 1.0 / a.scaling_factor : 1.0;
    page_interarrival_ = DistAttr::load(h.page_interarrival, inv);
    max_idle_ = DistAttr::load(h.max_idle_period);
    pages_per_server_ = DistAttr::load(h.pages_per_server);
    request_size_ = DistAttr::load(h.request_size);
    for (std::size_t i = 0; i < h.pages.size(); ++i) {
        row_object_size_.push_back(DistAttr::load(h.pages[i].object_size));
        row_object_count_.push_back(DistAttr::load(h.pages[i].number_of_objects));
        row_group_.push_back(h.pages[i].object_group_name);
        // The row's servers come from its `Location`; a row without its own Destination
        // Preferences entry uses the application's server list (spec 9.6).
        auto it = a.node->destinations.find(h.pages[i].location);
        row_servers_[i] = it != a.node->destinations.end() ? it->second : a.servers;
    }
    page_rt_ = register_stat_pair(kGroup, kGlobal, "Page Response Time (seconds)", a.stat_dim, a.annotation());
    downloaded_pages_ = register_stat_pair(kGroup, "", "Downloaded Pages", a.stat_dim, a.annotation());
    cancelled_ = register_stat_pair(kGroup, "", "User Cancelled Connections", a.stat_dim, a.annotation());

    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    end_ = a.application_duration >= 0 ? now + SimTime::from_seconds(a.application_duration) : SimTime::max();
    if (end_ != SimTime::max()) (void)kp::op_intrpt_schedule_self(end_, kCodeEnd);
    if (row_object_size_.empty()) {
        (void)kp::op_sim_error(process::SimErrorKind::Warning, "http: no page properties", a.app_name);
        return;
    }
    (void)kp::op_intrpt_schedule_self(now, kCodeOpenPage);
}

void HttpMgr::dispatch() {
    ev_ = Ev::None;
    ev_key_ = 0;
    const auto type = kp::op_intrpt_type().value_or(IntrptType::Invalid);
    const int code = kp::op_intrpt_code().value_or(0);
    if (auto ici = kp::op_intrpt_ici(); ici && *ici)
        if (auto v = kp::op_ici_attr_get_int32(**ici, "session_key")) ev_key_ = *v;
    if (type == IntrptType::Self) {
        if (code == kCodeOpenPage)
            ev_ = Ev::FirstPage;
        else if (code == kCodeEnd)
            ev_ = Ev::End;
        else if (code == kCodeExpiry)
            ev_ = Ev::ClientClosed;  // an idle connection expired: close it
        return;
    }
    if (type == IntrptType::Process) {
        if (code == kCodeHeaderDone)
            ev_ = Ev::Inline;
        else if (code == kCodeBatchDone)
            ev_ = Ev::Retrieved;
        else if (code == kCodeClientClosed)
            ev_ = Ev::ClientClosed;
    }
}

std::string HttpMgr::pick_server(std::size_t row) {
    const auto& servers = row_servers_[row];
    if (servers.empty()) return {};  // no preference: TPAL picks a random host by popularity
    const double u = kp::op_dist_uniform(1.0).value_or(0);
    double total = 0;
    for (const auto& s : servers) total += s.weight;
    if (total <= 0) return servers.front().name;
    double acc = 0;
    for (const auto& s : servers) {
        acc += s.weight / total;
        if (u <= acc) return s.name;
    }
    return servers.back().name;
}

HttpMgr::Conn* HttpMgr::connection_for(const std::string& server, bool force_new) {
    if (!appl_) return nullptr;
    if (!force_new)
        for (Conn& c : conns_)
            if (c.open && c.server == server && !c.busy) {
                (void)kp::op_ev_cancel_if_pending(c.expiry);
                c.expiry = Evhandle{};
                c.gen = page_gen_;
                return &c;
            }
    HttpConnMem* mem = mem_.add(
        HttpConnMem{appl_->node->retain(appl_), server, next_key_, next_key_, self(), version_ == 0});
    ++next_key_;
    auto child = kp::op_pro_create("gna_http_cli", mem);
    if (!child) {
        appl_->node->release(appl_);
        mem_.release(mem);
        return nullptr;
    }
    conn_mems_.push_back(mem);
    conns_.push_back(Conn{*child, server, mem->key, true, false, 0, page_gen_, Evhandle{}});
    ++active_per_server_[server];
    return &conns_.back();
}

void HttpMgr::send_to(Conn& c, HttpBatch batch) {
    c.busy = true;
    c.batch_size = static_cast<int>(batch.object_bytes.size());
    (void)kp::op_pro_invoke(c.client, &batch);
}

void HttpMgr::first_page_enter() {
    const NamAppl& a = *appl_;
    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    // a page that is still downloading is abandoned (spec 9.6)
    if (page_active_) abandon_page();
    ++page_gen_;  // responses of the abandoned page must not count towards the new one

    // server selection with repeats
    if (repeats_left_ > 0) {
        --repeats_left_;
    } else {
        header_server_ = pick_server(0);
        const double u = kp::op_dist_uniform(1.0).value_or(0);
        if (u <= initial_repeat_)
            repeats_left_ = static_cast<int>(
                std::floor(pages_per_server_.present() ? pages_per_server_.nonnegative().value_or(0) : 0));
        else
            repeats_left_ = 0;
    }

    page_active_ = true;
    header_done_ = false;
    objects_total_ = 0;
    objects_done_ = 0;
    pending_.clear();
    page_start_ = now;

    const double header_bytes =
        row_object_size_[0].present() ? row_object_size_[0].nonnegative().value_or(0) : 0;
    HttpBatch batch;
    batch.object_bytes.push_back(header_bytes);
    batch.command = version_ == 1 ? kHttpGet : kHttpGetClose;
    batch.object_group = row_group_[0];
    Conn* c = connection_for(header_server_, version_ == 0);
    if (c) send_to(*c, std::move(batch));

    const double gap = page_interarrival_.present() ? page_interarrival_.positive().value_or(-1) : -1;
    if (gap > 0) {
        const SimTime at = now + SimTime::from_seconds(gap);
        if (at <= end_) (void)kp::op_intrpt_schedule_self(at, kCodeOpenPage);
    }
    (void)a;
}

void HttpMgr::inline_enter() {
    bool mine = false;
    for (Conn& c : conns_)
        if (c.key == ev_key_) {
            c.busy = false;
            mine = c.gen == page_gen_;
        }
    if (!mine) return;  // the header of an abandoned page
    header_done_ = true;
    if (row_object_size_.size() <= 1) {
        page_over();
        return;
    }
    for (std::size_t row = 1; row < row_object_size_.size(); ++row) {
        const std::string server = pick_server(row);
        const double k = row_object_count_[row].present() ? row_object_count_[row].nonnegative().value_or(0) : 0;
        const int count = static_cast<int>(std::floor(k));
        for (int i = 0; i < count; ++i) {
            const double size =
                row_object_size_[row].present() ? row_object_size_[row].nonnegative().value_or(0) : 0;
            pending_.emplace_back(server, size);
            ++objects_total_;
        }
    }
    if (objects_total_ == 0) {
        page_over();
        return;
    }
    start_pending();
}

void HttpMgr::start_pending() {
    if (pending_.empty()) return;
    // objects grouped by server, in the order they were queued
    std::vector<std::string> servers;
    for (const auto& item : pending_)
        if (std::find(servers.begin(), servers.end(), item.first) == servers.end()) servers.push_back(item.first);
    for (const std::string& server : servers) {
        if (version_ == 1) {
            Conn* c = connection_for(server, false);
            if (!c) continue;
            if (c->busy) continue;
            HttpBatch batch;
            batch.command = kHttpRtrv;
            std::vector<std::pair<std::string, double>> rest;
            // `Number of Pipelined Requests` <= 0 means "All Inlined Objects in a Page": the
            // attribute's own symbol is -1, and 0 is reachable through an explicit value. A
            // literal `0 < 0` test would take no object at all and stall the page for ever.
            const int limit = pipelined_ > 0 ? pipelined_ : std::numeric_limits<int>::max();
            for (const auto& item : pending_) {
                const bool take =
                    item.first == server && static_cast<int>(batch.object_bytes.size()) < limit;
                if (take)
                    batch.object_bytes.push_back(item.second);
                else
                    rest.push_back(item);
            }
            pending_ = std::move(rest);
            if (batch.object_bytes.empty()) continue;
            send_to(*c, std::move(batch));
        } else {
            // HTTP 1.0: one object per connection, at most `Max Connections` per server
            while (active_per_server_[server] < max_connections_) {
                auto it = std::find_if(pending_.begin(), pending_.end(),
                                       [&server](const auto& p) { return p.first == server; });
                if (it == pending_.end()) break;
                const double size = it->second;
                pending_.erase(it);
                Conn* c = connection_for(server, true);
                if (!c) break;
                HttpBatch batch;
                batch.command = kHttpRtrvClose;
                batch.object_bytes.push_back(size);
                send_to(*c, std::move(batch));
            }
        }
    }
}

void HttpMgr::retrieved_enter() {
    bool mine = false;
    for (Conn& c : conns_)
        if (c.key == ev_key_) {
            if (c.gen == page_gen_) {
                objects_done_ += c.batch_size;
                mine = true;
            }
            c.busy = false;
            c.batch_size = 0;
        }
    if (!mine) return;
    if (!pending_.empty()) {
        start_pending();
        return;
    }
    if (objects_done_ >= objects_total_ && header_done_) page_over();
}

void HttpMgr::page_over() {
    if (!page_active_) return;
    page_active_ = false;
    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    page_rt_.write((now - page_start_).seconds());
    downloaded_pages_.write(1.0);
    // HTTP 1.1: the connections stay open until the idle period expires (spec 9.6).
    if (version_ == 1) {
        const double idle = max_idle_.present() ? max_idle_.nonnegative().value_or(-1) : -1;
        if (idle >= 0)
            for (Conn& c : conns_)
                if (c.open && !c.busy)
                    if (auto h = kp::op_intrpt_schedule_self(now + SimTime::from_seconds(idle), kCodeExpiry))
                        c.expiry = *h;
    }
}

void HttpMgr::abandon_page() {
    cancelled_.write(1.0);
    page_active_ = false;
    pending_.clear();
    for (Conn& c : conns_)
        if (c.open) {
            (void)kp::op_intrpt_schedule_process(c.client, kp::op_sim_time().value_or(SimTime{}),
                                                 HttpClient::kCodeClose);
            c.open = false;
        }
}

void HttpMgr::client_closed_enter() {
    const SimTime now = kp::op_sim_time().value_or(SimTime{});
    if (ev_key_ == 0) {
        // an idle-period expiry: close every idle connection
        for (Conn& c : conns_)
            if (c.open && !c.busy) {
                (void)kp::op_intrpt_schedule_process(c.client, now, HttpClient::kCodeClose);
                c.open = false;
            }
        return;
    }
    for (Conn& c : conns_)
        if (c.key == ev_key_ && c.open) {
            c.open = false;
            if (active_per_server_[c.server] > 0) --active_per_server_[c.server];
        }
    conns_.erase(std::remove_if(conns_.begin(), conns_.end(), [this](const Conn& c) { return c.key == ev_key_; }),
                 conns_.end());
    release_conn(ev_key_);
    if (ending_) {
        if (conns_.empty()) end_manager();
        return;
    }
    if (!pending_.empty()) start_pending();
}

// Frees the instance block of a connection that is gone.
void HttpMgr::release_conn(int key) {
    if (!appl_) return;  // the manager already ended and freed every block
    for (auto it = conn_mems_.begin(); it != conn_mems_.end(); ++it)
        if ((*it)->key == key) {
            appl_->node->release((*it)->appl);
            mem_.release(*it);
            conn_mems_.erase(it);
            return;
        }
}

// The real model's `close manager` state frees its memory and destroys the process; ours waits
// until its connection processes are gone, because they own blocks of this store (spec 9.6).
void HttpMgr::end_manager() {
    if (!appl_) return;
    for (HttpConnMem* m : conn_mems_) {
        appl_->node->release(m->appl);
        mem_.release(m);
    }
    conn_mems_.clear();
    appl_->node->release(appl_);
    appl_ = nullptr;
    (void)kp::op_pro_destroy(self());
}

void HttpMgr::end_enter() {
    ending_ = true;
    for (Conn& c : conns_)
        if (c.open) {
            (void)kp::op_intrpt_schedule_process(c.client, kp::op_sim_time().value_or(SimTime{}),
                                                 HttpClient::kCodeClose);
            c.open = false;
        }
    if (conns_.empty()) end_manager();
}

}  // namespace netlab::apps
