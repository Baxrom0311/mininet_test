#include "netlab/tcp/manager.hpp"

#include <algorithm>
#include <format>
#include <utility>

#include "netlab/process/kp.hpp"
#include "netlab/tcp/api.hpp"
#include "statw.hpp"

namespace netlab::tcp {

using namespace netlab::process;
using namespace netlab::process::kp;
using detail::reg_global;
using detail::reg_local;
using detail::stat_write;
using detail::stat_write_rate;

namespace {

// Application name derived from the port number (section 3.5; the port values are the model
// library's application ports: Ftp 20, Rlogin 23, Email 25, Http 80, then 100 upwards).
std::string_view appl_name_from_port(int port) {
    switch (port) {
        case 20: return "Ftp";
        case 23: return "Telnet";
        case 25: return "E-mail";
        case 80: return "HTTP";
        case 100: return "Video Conf";
        case 101: return "Database";
        case 102: return "Print";
        case 103: return "Custom Application";
        case 104: return "Voice Application";
        default: return "Unknown";
    }
}

int ici_int(const packet::Ici& ici, std::string_view field, int fallback = 0) {
    auto v = ici.get_int(field);
    return v ? static_cast<int>(*v) : fallback;
}
// An address out of an ICI. The module's own ICIs (`tcp_open_command` and friends) carry one as a
// 32-bit unsigned integer; the two ICIs shared with ip_encap carry it the way the reference does,
// as the canonical text of an address of either family. Both forms are read here so that one
// helper serves both, and so that a peer writing the other form is understood rather than read as
// 0.0.0.0.
netaddr::Ipv4Address ici_addr(const packet::Ici& ici, std::string_view field) {
    if (auto v = ici.get_uint(field)) return netaddr::Ipv4Address{static_cast<std::uint32_t>(*v)};
    if (auto v = ici.get_int(field)) return netaddr::Ipv4Address{static_cast<std::uint32_t>(*v)};
    if (auto t = ici.get_string(field); t && !t->empty()) {
        if (auto a = netaddr::Ipv4Address::parse(*t)) return *a;
    }
    return netaddr::Ipv4Address{0u};
}

}  // namespace

const FsmDef& TcpManager::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "tcp_manager_v3";
        d.initial = "init";
        d.states = {
            {"init", false, "mgr_init", "", "reads TCP Parameters, registers in the process registry"},
            {"active", false, "active_enter", "active_exit", "steady state: one event per invocation"},
            {"OPEN", true, "do_open", "", ""},
            {"SEND", true, "do_send", "", ""},
            {"RECEIVE", true, "do_receive", "", ""},
            {"CLOSE", true, "do_close", "", ""},
            {"ABORT", true, "do_abort", "", ""},
            {"SEG_RCV", true, "do_seg_rcv", "", ""},
            {"STATUS", true, "do_status", "", ""},
        };
        d.transitions = {
            {"init", "init", "FAIL_RECOVER", "", "tr_0"},
            {"init", "active", "default", "", "tr_1"},
            {"active", "OPEN", "OPEN_CMD", "", "tr_2"},
            {"active", "SEND", "APP_STREAM", "", "tr_3"},
            {"active", "RECEIVE", "RECEIVE_CMD", "", "tr_4"},
            {"active", "CLOSE", "CLOSE_CMD", "", "tr_5"},
            {"active", "ABORT", "ABORT_CMD", "", "tr_6"},
            {"active", "SEG_RCV", "NET_STREAM", "", "tr_7"},
            {"active", "STATUS", "STATUS_CMD", "", "tr_8"},
            {"active", "active", "ENDSIM", "", "tr_9"},
            {"active", "active", "default", "", "tr_10"},
            {"OPEN", "active", "", "", "tr_11"},
            {"SEND", "active", "", "", "tr_12"},
            {"RECEIVE", "active", "", "", "tr_13"},
            {"CLOSE", "active", "", "", "tr_14"},
            {"ABORT", "active", "", "", "tr_15"},
            {"SEG_RCV", "active", "", "", "tr_16"},
            {"STATUS", "active", "", "", "tr_17"},
        };
        d.attributes = {
            AttrDef{"TCP Parameters", AttrValue{std::string("Default")}, "", "preset of the TCP Parameters compound",
                    {}},
        };
        d.intrpts.begsim = true;
        d.intrpts.endsim = true;
        // The manager tracks the failure state of its own node: while the node is down every
        // timer expiry of every connection is a no-op (section 5.6).
        d.intrpts.failure = FailMode::LocalOnly;
        d.intrpts.recovery = FailMode::LocalOnly;
        d.doc = "OPNET-style TCP manager: connection table, port allocation, segment demultiplexing";
        return d;
    }();
    return def;
}

void TcpManager::bind(Binder& b) {
    b.exec("mgr_init", &TcpManager::init_enter);
    b.exec("active_enter", &TcpManager::active_enter);
    b.exec("active_exit", &TcpManager::active_exit);
    b.exec("do_open", &TcpManager::do_open);
    b.exec("do_send", &TcpManager::do_send);
    b.exec("do_receive", &TcpManager::do_receive);
    b.exec("do_close", &TcpManager::do_close);
    b.exec("do_abort", &TcpManager::do_abort);
    b.exec("do_seg_rcv", &TcpManager::do_seg_rcv);
    b.exec("do_status", &TcpManager::do_status);
    b.cond("FAIL_RECOVER", &TcpManager::is_fail_recover);
    b.cond("OPEN_CMD", &TcpManager::is_open_cmd);
    b.cond("APP_STREAM", &TcpManager::is_app_stream);
    b.cond("RECEIVE_CMD", &TcpManager::is_receive_cmd);
    b.cond("CLOSE_CMD", &TcpManager::is_close_cmd);
    b.cond("ABORT_CMD", &TcpManager::is_abort_cmd);
    b.cond("NET_STREAM", &TcpManager::is_net_stream);
    b.cond("STATUS_CMD", &TcpManager::is_status_cmd);
    b.cond("ENDSIM", &TcpManager::is_endsim);
}

// ---- conditions --------------------------------------------------------------------------------

bool TcpManager::is_fail_recover() const {
    const Interrupt& in = intrpt();
    return (in.type == IntrptType::Fail || in.type == IntrptType::Recover) && in.source == node_;
}
bool TcpManager::is_open_cmd() const {
    const Interrupt& in = intrpt();
    return in.type == IntrptType::Remote &&
           (in.code == TCPC_COMMAND_OPEN_ACTIVE || in.code == TCPC_COMMAND_OPEN_PASSIVE);
}
bool TcpManager::is_app_stream() const {
    const Interrupt& in = intrpt();
    return in.type == IntrptType::Stream && in.strm > TCPC_INSTRM_NETWORK;
}
bool TcpManager::is_receive_cmd() const {
    const Interrupt& in = intrpt();
    return in.type == IntrptType::Remote && in.code == TCPC_COMMAND_RECEIVE;
}
bool TcpManager::is_close_cmd() const {
    const Interrupt& in = intrpt();
    return in.type == IntrptType::Remote && in.code == TCPC_COMMAND_CLOSE;
}
bool TcpManager::is_abort_cmd() const {
    const Interrupt& in = intrpt();
    return in.type == IntrptType::Remote && in.code == TCPC_COMMAND_ABORT;
}
bool TcpManager::is_net_stream() const {
    const Interrupt& in = intrpt();
    return in.type == IntrptType::Stream && in.strm == TCPC_INSTRM_NETWORK;
}
bool TcpManager::is_status_cmd() const {
    const Interrupt& in = intrpt();
    return in.type == IntrptType::Remote && in.code == TCPC_COMMAND_STATUS_IND;
}
bool TcpManager::is_endsim() const { return intrpt().type == IntrptType::EndSim; }

// ---- states ------------------------------------------------------------------------------------

void TcpManager::log(const std::string& text) {
    ProcessorModule* m = op_kp_module();
    if (m) m->network().log_at(*m, "tcp_manager_v3: " + text);
}

void TcpManager::publish_next_port() {
    (void)oms::oms_pr_attr_set(self(), "Local Port", AttrValue{static_cast<std::int64_t>(shared_->next_port)});
}

void TcpManager::init_enter() {
    ProcessorModule* m = op_kp_module();
    if (!m) return;
    node_ = m->node();
    shared_->manager = m->objid();
    shared_->node = node_;

    // TCP Parameters: the preset named by the attribute, then explicit row overrides.
    std::string preset = "Default";
    if (auto v = op_ima_obj_attr_get_str(m->objid(), "TCP Parameters")) preset = *v;
    if (auto pr = tcp_preset(preset)) {
        shared_->params = pr->params;
        for (const std::string& w : pr->warnings) log("TCP Parameters preset '" + preset + "': " + w);
    } else {
        log("unknown TCP Parameters preset '" + preset + "': using the base defaults");
    }
    // The `Retransmission Thresholds` compound can be set as a whole (by preset name); it is
    // applied before the individual rows so that an explicit row still wins.
    if (op_ima_obj_attr_exists(m->objid(), "TCP Parameters.Retransmission Thresholds").value_or(false)) {
        if (auto v = op_ima_obj_attr_get(m->objid(), "TCP Parameters.Retransmission Thresholds"))
            if (auto err = apply_tcp_attr(shared_->params, "Retransmission Thresholds", *v)) log(*err);
    }
    for (std::string_view row : tcp_attr_rows()) {
        const std::string name = "TCP Parameters." + std::string(row);
        if (!op_ima_obj_attr_exists(m->objid(), name).value_or(false)) continue;
        auto v = op_ima_obj_attr_get(m->objid(), name);
        if (!v) continue;
        if (auto err = apply_tcp_attr(shared_->params, row, *v)) log(*err);
    }
    if (shared_->params.accelerated_open)
        log("Acceleration.Accelerated Open is Enabled but tcp_conn_tao_v3 is not implemented: using tcp_conn_v3");

    NodeStats& s = shared_->stats;
    s.load_bytes = reg_local("TCP.Load (bytes)");
    s.load_pkts = reg_local("TCP.Load (packets)");
    s.load_bytes_sec = reg_local("TCP.Load (bytes/sec)");
    s.load_pkts_sec = reg_local("TCP.Load (packets/sec)");
    s.traffic_bytes = reg_local("TCP.Traffic Received (bytes)");
    s.traffic_pkts = reg_local("TCP.Traffic Received (packets)");
    s.traffic_bytes_sec = reg_local("TCP.Traffic Received (bytes/sec)");
    s.traffic_pkts_sec = reg_local("TCP.Traffic Received (packets/sec)");
    s.delay = reg_local("TCP.Delay (sec)");
    s.seg_delay = reg_local("TCP.Segment Delay (sec)");
    s.retrans = reg_local("TCP.Retransmission Count");
    s.aborts = reg_local("TCP.Connection Aborts");
    s.aborts_rst_sent = reg_local("TCP.Connection Aborts (RST Sent)");
    s.aborts_rst_rcvd = reg_local("TCP.Connection Aborts (RST Rcvd)");
    s.active_conns = reg_local("TCP.Active Connection Count");
    s.blocked_conns = reg_local("TCP.Blocked Connection Count");
    s.g_delay = reg_global("TCP.Delay (sec)");
    s.g_seg_delay = reg_global("TCP.Segment Delay (sec)");
    s.g_retrans = reg_global("TCP.Retransmission Count");

    (void)op_pro_registry_register("tcp_manager_v3");
    (void)oms::oms_pr_attr_set(self(), "protocol", AttrValue{std::string("tcp")});
    (void)oms::oms_pr_attr_set(self(), "Dt Handle", AttrValue{static_cast<std::int64_t>(0)});
    publish_next_port();
    // Let the lower layers register before continuing (section 1).
    (void)op_intrpt_schedule_self(m->now(), 0);
}

void TcpManager::active_enter() {
    event_ = TcpEvent{};
}

void TcpManager::active_exit() {
    const Interrupt& in = intrpt();
    if (in.type == IntrptType::EndSim) {
        if (shared_->params.print_connection_info)
            for (const auto& tcb : tcbs_)
                log(std::format("connection {} port {} <-> {}:{} state {}", tcb->conn_id, tcb->local_port,
                                tcb->rem_addr.to_string(), tcb->rem_port, tcb->state_name));
        for (const std::string& n : shared_->notifications) log(n);
        shared_->notifications.clear();
        return;
    }
    if (in.type == IntrptType::Fail && in.source == node_) shared_->node_failed = true;
    if (in.type == IntrptType::Recover && in.source == node_) shared_->node_failed = false;
    if (in.type == IntrptType::Remote && !in.ici) log("command interrupt without an ICI");
}

// ---- dispatch table and lookups ----------------------------------------------------------------

int TcpManager::insert_dispatch(std::shared_ptr<TcpTcb> tcb) {
    for (std::size_t i = 0; i < dispatch_.size(); ++i)
        if (!dispatch_[i]) {
            dispatch_[i] = std::move(tcb);
            return static_cast<int>(i);
        }
    dispatch_.push_back(std::move(tcb));
    return static_cast<int>(dispatch_.size() - 1);
}

void TcpManager::remove_dispatch(int key) {
    if (key >= 0 && static_cast<std::size_t>(key) < dispatch_.size()) dispatch_[static_cast<std::size_t>(key)].reset();
}

TcpTcb* TcpManager::tcb_from_id(int conn_id, int local_key) {
    if (conn_id == 0) return nullptr;
    if (local_key < 0 || static_cast<std::size_t>(local_key) >= dispatch_.size()) return nullptr;
    TcpTcb* tcb = dispatch_[static_cast<std::size_t>(local_key)].get();
    if (!tcb || tcb->conn_id != conn_id) return nullptr;
    return tcb;
}

TcpTcb* TcpManager::tcb_from_addrs(int local_key, int remote_key, int local_port, netaddr::Ipv4Address rem_addr,
                                   int rem_port) {
    if (local_key >= 0 && static_cast<std::size_t>(local_key) < dispatch_.size()) {
        TcpTcb* tcb = dispatch_[static_cast<std::size_t>(local_key)].get();
        if (tcb && tcb->remote_key == kInvalidKey) tcb->remote_key = remote_key;
        return tcb;
    }
    for (const auto& tcb : tcbs_)
        if (tcb->local_port == local_port && tcb->rem_port == rem_port && tcb->rem_addr == rem_addr) return tcb.get();
    return nullptr;
}

TcpTcb* TcpManager::tcb_listen_from_addrs(int local_port, netaddr::Ipv4Address rem_addr, int rem_port) {
    for (const auto& tcb : tcbs_)
        if (tcb->local_port == local_port && tcb->rem_port == rem_port && tcb->rem_addr == rem_addr &&
            tcb->state_name == "LISTEN")
            return tcb.get();
    return nullptr;
}

TcpTcb* TcpManager::tcb_best_match(int local_port, netaddr::Ipv4Address rem_addr, int rem_port) {
    TcpTcb* best = nullptr;
    int best_score = -1;
    for (const auto& tcb : tcbs_) {
        if (tcb->local_port != local_port) continue;
        if (tcb->strm_index < 0) continue;  // left by a passive reset, not re-bound yet
        int score = 0;
        if (!tcb->rem_addr.is_unspecified()) {
            if (tcb->rem_addr != rem_addr) continue;
            ++score;
        }
        if (tcb->rem_port != TCPC_PORT_UNSPEC) {
            if (tcb->rem_port != rem_port) continue;
            ++score;
        }
        if (score > best_score) {
            best_score = score;
            best = tcb.get();
        }
    }
    return best;
}

void TcpManager::advance_next_port(int local_port) {
    if (!shared_->ports_wrapped) {
        if (local_port >= kEphemeralPortBase && local_port >= shared_->next_port)
            shared_->next_port = local_port + 1;
        if (shared_->next_port >= 0x7FFF'FFFE) shared_->ports_wrapped = true;
    }
    if (shared_->ports_wrapped) {
        int p = kEphemeralPortBase;
        bool found = false;
        for (; p < 0x7FFF'FFFE; ++p) {
            bool used = false;
            for (const auto& tcb : tcbs_)
                if (tcb->local_port == p) {
                    used = true;
                    break;
                }
            if (!used) {
                found = true;
                break;
            }
        }
        shared_->next_port = found ? p : TCPC_NO_AVAIL_PORT;
    }
    publish_next_port();
}

void TcpManager::register_conn_stats(TcpTcb& tcb, bool passive) {
    if (tcb.conn_id <= 0 || tcb.conn_id >= kConnStatDim) return;
    auto s = std::make_shared<ConnStats>();
    const int i = tcb.conn_id;
    s->load_bytes = reg_local("TCP Connection.Load (bytes)", i);
    s->load_pkts = reg_local("TCP Connection.Load (packets)", i);
    s->load_bytes_sec = reg_local("TCP Connection.Load (bytes/sec)", i);
    s->load_pkts_sec = reg_local("TCP Connection.Load (packets/sec)", i);
    s->delay = reg_local("TCP Connection.Delay (sec)", i);
    s->seg_delay = reg_local("TCP Connection.Segment Delay (sec)", i);
    s->rcv_seq = reg_local("TCP Connection.Received Segment Sequence Number", i);
    s->rcv_ack = reg_local("TCP Connection.Received Segment Ack Number", i);
    s->snd_seq = reg_local("TCP Connection.Sent Segment Sequence Number", i);
    s->snd_ack = reg_local("TCP Connection.Sent Segment Ack Number", i);
    s->cwnd = reg_local("TCP Connection.Congestion Window Size (bytes)", i);
    s->srtt = reg_local("TCP Connection.Segment Round Trip Time (sec)", i);
    s->rttdev = reg_local("TCP Connection.Segment Round Trip Time Deviation", i);
    s->rto = reg_local("TCP Connection.Retransmission Timeout (seconds)", i);
    s->flight = reg_local("TCP Connection.Flight Size (bytes)", i);
    s->sacked = reg_local("TCP Connection.Selectively ACKed Data (bytes)", i);
    s->rem_win = reg_local("TCP Connection.Remote Receive Window Size (bytes)", i);
    s->traffic_bytes = reg_local("TCP Connection.Traffic Received (bytes)", i);
    s->traffic_pkts = reg_local("TCP Connection.Traffic Received (packets)", i);
    s->traffic_bytes_sec = reg_local("TCP Connection.Traffic Received (bytes/sec)", i);
    s->traffic_pkts_sec = reg_local("TCP Connection.Traffic Received (packets/sec)", i);
    s->delay_nagle = reg_local("TCP Connection.Send Delay (Nagle's) (sec)", i);
    s->delay_rcvwnd = reg_local("TCP Connection.Send Delay (RCV-WND) (sec)", i);
    s->delay_cwnd = reg_local("TCP Connection.Send Delay (CWND) (sec)", i);
    s->retrans = reg_local("TCP Connection.Retransmission Count", i);
    const int app_port = passive ? tcb.local_port : tcb.rem_port;
    const std::string annotation =
        std::format("Conn {} [{}]: (Port {}) <-> {} (Port {})", tcb.conn_id, appl_name_from_port(app_port),
                    tcb.local_port, tcb.rem_addr.to_string(), tcb.rem_port);
    for (const Stathandle* h : {&s->load_bytes, &s->delay, &s->cwnd, &s->flight})
        if (h->valid()) (void)op_stat_annotate(*h, annotation);
    tcb.stats = std::move(s);
}

void TcpManager::invoke_child(TcpTcb& tcb, TcpEvent& e) {
    if (!tcb.child.valid()) return;
    (void)op_pro_invoke(tcb.child, &e);
}

void TcpManager::drop_tcb(const TcpTcb* tcb) {
    if (!tcb) return;
    remove_dispatch(tcb->local_key);
    std::erase_if(tcbs_, [tcb](const std::shared_ptr<TcpTcb>& t) { return t.get() == tcb; });
}

void TcpManager::write_load_stats(std::uint64_t bytes, const TcpTcb* tcb) {
    NodeStats& s = shared_->stats;
    stat_write(s.load_bytes, static_cast<double>(bytes));
    stat_write(s.load_pkts, 1);
    stat_write_rate(s.load_bytes_sec, static_cast<double>(bytes));
    stat_write_rate(s.load_pkts_sec, 1);
    if (tcb && tcb->stats) {
        stat_write(tcb->stats->load_bytes, static_cast<double>(bytes));
        stat_write(tcb->stats->load_pkts, 1);
        stat_write_rate(tcb->stats->load_bytes_sec, static_cast<double>(bytes));
        stat_write_rate(tcb->stats->load_pkts_sec, 1);
    }
}

// ---- OPEN --------------------------------------------------------------------------------------

void TcpManager::do_open() {
    const Interrupt& in = intrpt();
    if (!in.ici) return;
    const packet::Ici& ici = *in.ici;
    const bool active = in.code == TCPC_COMMAND_OPEN_ACTIVE;
    int conn_id = ici_int(ici, "conn_id", 0);
    int local_port = ici_int(ici, "local_port", TCPC_PORT_UNSPEC);
    int strm_index = ici_int(ici, "strm_index", 0);
    int rem_port = ici_int(ici, "rem_port", TCPC_PORT_UNSPEC);
    const int tos = ici_int(ici, "Type of Service", 0);
    const int vrf = ici_int(ici, "routing instance", -1);
    const bool inet_support = ici_int(ici, "inet_support", 1) != 0;
    netaddr::Ipv4Address rem_addr = ici_addr(ici, "rem_addr");
    netaddr::Ipv4Address local_addr = ici_addr(ici, "local_addr");

    const auto fail = [&](const std::string& why) {
        log("open failed: " + why);
        ici_reply_int(ici, "conn_id", kInvalidConnId);
    };

    // 1. Active Connection Threshold (passive opens are never blocked).
    if (active && rem_port != TCPC_PORT_UNSPEC && shared_->params.active_conn_threshold >= 0) {
        std::int64_t specified = 0;
        for (const auto& tcb : tcbs_)
            if (tcb->rem_port != TCPC_PORT_UNSPEC) ++specified;
        if (specified >= shared_->params.active_conn_threshold) {
            stat_write(shared_->stats.blocked_conns, 1);
            if (!threshold_logged_) {
                log("active connection threshold reached: open refused");
                threshold_logged_ = true;
            }
            ici_reply_int(ici, "conn_id", kInvalidConnId);
            return;
        }
    }
    // 2. Derive the stream back to the requesting application.
    if (strm_index == 0) {
        ProcessorModule* m = op_kp_module();
        int found = -1;
        if (m)
            for (std::size_t i = 0; i < m->out_streams().size(); ++i)
                if (m->out_streams()[i].dest_module == in.source) {
                    found = static_cast<int>(i);
                    break;
                }
        if (found <= 0) {
            fail("no stream back to the requesting application module");
            return;
        }
        strm_index = found;
        ici_reply_int(ici, "strm_index", strm_index);
    }

    TcpTcb* tcb = nullptr;
    if (conn_id == 0) {
        if (local_port == TCPC_PORT_UNSPEC) {
            fail("a local port is required for a new connection");
            return;
        }
        if (local_port > kEphemeralPortBase && local_port < shared_->next_port && !shared_->ports_wrapped) {
            for (const auto& t : tcbs_)
                if (t->local_port == local_port) {
                    fail(std::format("local port {} is held by another connection", local_port));
                    return;
                }
        }
        if (active && rem_port == TCPC_PORT_UNSPEC) {
            for (const auto& t : tcbs_)
                if (t->local_port == local_port && t->rem_port == rem_port && t->rem_addr == rem_addr) {
                    fail("a connection with the same address pair already exists");
                    return;
                }
        }
        if (!active) {
            if (TcpTcb* listener = tcb_listen_from_addrs(local_port, rem_addr, rem_port)) {
                // Re-bind a listener left behind by a passive reset: new connection id, same TCB.
                listener->conn_id = conn_id_new_++;
                // The per-connection statistic handles belong to the previous incarnation's id;
                // drop them so the next SYN registers a fresh set under the new id.
                listener->stats.reset();
                listener->strm_index = strm_index;
                listener->routing_instance = vrf;
                listener->app_objid = in.source;
                ici_reply_int(ici, "conn_id", listener->conn_id);
                ici_reply_int(ici, "local_key", listener->local_key);
                return;
            }
        }
        auto fresh = std::make_shared<TcpTcb>();
        fresh->state_name = "OPEN";
        fresh->conn_id = conn_id_new_++;
        fresh->local_key = insert_dispatch(fresh);
        fresh->remote_key = kInvalidKey;
        fresh->ecn_status = 0;
        fresh->local_port = local_port;
        fresh->rem_port = rem_port;
        fresh->rem_addr = rem_addr;
        fresh->local_addr = local_addr;
        fresh->spec_rem_addr = rem_addr;
        fresh->spec_rem_port = rem_port;
        fresh->type_of_service = tos;
        fresh->inet_support = inet_support;
        fresh->routing_instance = vrf;
        fresh->app_objid = in.source;
        fresh->strm_index = strm_index;
        ProcessorModule* m = op_kp_module();
        fresh->start_time = m ? m->now() : SimTime{};
        advance_next_port(local_port);
        if (active) {
            stat_write(shared_->stats.active_conns, 1);
            fresh->counted = true;
            register_conn_stats(*fresh, false);
        }
        tcbs_.push_back(fresh);
        tcb = fresh.get();
    } else {
        tcb = tcb_from_id(conn_id, ici_int(ici, "local_key", kInvalidKey));
        if (tcb) log("open of an existing connection");
    }
    if (!tcb) {
        fail("no transmission control block");
        return;
    }
    if (tcb->rem_port == TCPC_PORT_UNSPEC && rem_port != TCPC_PORT_UNSPEC) tcb->rem_port = rem_port;
    if (tcb->rem_addr.is_unspecified() && !rem_addr.is_unspecified()) tcb->rem_addr = rem_addr;
    if (active && tcb->rem_addr.is_unspecified()) {
        drop_tcb(tcb);
        fail("active open without a remote address");
        return;
    }
    // Parent memory {TCB, parameters}; the child copies both out of it in its init state.
    child_mem_.tcb = dispatch_[static_cast<std::size_t>(tcb->local_key)];
    child_mem_.shared = shared_.get();
    auto child = op_pro_create("tcp_conn_v3", &child_mem_);
    if (!child) {
        drop_tcb(tcb);
        fail("unable to create the connection process");
        return;
    }
    tcb->child = *child;
    ici_reply_int(ici, "conn_id", tcb->conn_id);
    ici_reply_int(ici, "local_key", tcb->local_key);
    ici_reply_int(ici, "local_port", tcb->local_port);
    event_.event = active ? ev::OPEN_ACTIVE : ev::OPEN_PASSIVE;
    if (auto s = op_pro_invoke(tcb->child, &event_); !s) {
        drop_tcb(tcb);
        fail("unable to invoke the connection process");
    }
}

// ---- SEND / RECEIVE / CLOSE / ABORT ------------------------------------------------------------

void TcpManager::do_send() {
    const Interrupt& in = intrpt();
    auto pk = op_pk_get(in.strm);
    if (!pk) {
        log("SEND without a packet");
        return;
    }
    if (!in.ici) {
        (void)op_pk_destroy(*pk);
        return;
    }
    const packet::Ici& ici = *in.ici;
    TcpTcb* tcb = tcb_from_id(ici_int(ici, "conn_id", 0), ici_int(ici, "local_key", kInvalidKey));
    if (!tcb) {
        (void)op_pk_destroy(*pk);
        log("SEND on an unknown connection");
        ici_reply_int(ici, "conn_id", kInvalidConnId);
        return;
    }
    const std::uint64_t bits = pk->size_bits();
    write_load_stats((bits + 7) / 8, tcb);
    const int flags = ici_int(ici, "flags", 0);
    const int urgent = ici_int(ici, "urgent", 0);
    event_.event = ev::SEND;
    event_.flags = (flags & (TCPC_OPT_FIN | TCPC_OPT_URG)) | (urgent != 0 ? TCPC_OPT_URG : 0);
    event_.pk = std::move(*pk);
    invoke_child(*tcb, event_);
}

void TcpManager::do_receive() {
    const Interrupt& in = intrpt();
    if (!in.ici) return;
    const packet::Ici& ici = *in.ici;
    TcpTcb* tcb = tcb_from_id(ici_int(ici, "conn_id", 0), ici_int(ici, "local_key", kInvalidKey));
    if (!tcb) {
        log("RECEIVE on an unknown connection");
        ici_reply_int(ici, "conn_id", kInvalidConnId);
        return;
    }
    event_.event = ev::RECEIVE;
    event_.num_pks = ici_int(ici, "num_pks", 0);
    invoke_child(*tcb, event_);
}

void TcpManager::do_close() {
    const Interrupt& in = intrpt();
    if (!in.ici) return;
    const packet::Ici& ici = *in.ici;
    TcpTcb* tcb = tcb_from_id(ici_int(ici, "conn_id", 0), ici_int(ici, "local_key", kInvalidKey));
    if (!tcb) {
        log("CLOSE on an unknown connection");
        ici_reply_int(ici, "conn_id", kInvalidConnId);
        return;
    }
    event_.event = ev::CLOSE;
    invoke_child(*tcb, event_);
}

void TcpManager::do_abort() {
    const Interrupt& in = intrpt();
    stat_write(shared_->stats.aborts, 1);
    if (!in.ici) return;
    const packet::Ici& ici = *in.ici;
    TcpTcb* tcb = tcb_from_id(ici_int(ici, "conn_id", 0), ici_int(ici, "local_key", kInvalidKey));
    if (!tcb) {
        log("ABORT on an unknown connection");
        auto status = op_ici_create(kStatusIci);
        if (status) {
            (void)status->set_int("conn_id", ici_int(ici, "conn_id", 0));
            (void)status->set_int("status", TCPC_IND_ABORTED);
            (void)status->set_int("ICI type", 2);
            (void)op_ici_install(*status);
            (void)op_intrpt_force_remote(0, in.source);
            (void)op_ici_install(std::nullopt);
            (void)op_ici_destroy(*status);
        }
        return;
    }
    event_.event = ev::ABORT;
    invoke_child(*tcb, event_);
}

// ---- segment arrival ---------------------------------------------------------------------------

void TcpManager::send_rst(const SegFields& in_seg, netaddr::Ipv4Address local_addr, netaddr::Ipv4Address rem_addr,
                          Seq seq, bool with_ack, Seq ack) {
    SegFields f;
    f.src_port = in_seg.dest_port;
    f.dest_port = in_seg.src_port;
    f.seq = seq;
    f.flags = flag::rst;
    if (with_ack) {
        f.flags |= flag::ack;
        f.ack = ack;
    }
    f.data_len = 0;
    f.local_key = in_seg.remote_key;
    f.remote_key = in_seg.local_key;
    auto seg = create_segment(f);
    if (!seg) return;
    auto req = op_ici_create(kEncapReqIci);
    if (!req) {
        (void)op_pk_destroy(*seg);
        return;
    }
    (void)req->set_string("dest_addr", rem_addr.to_string());
    (void)req->set_string("src_addr", local_addr.to_string());
    (void)req->set_int("Type of Service", 0);
    (void)req->set_int("vrf_index", -1);
    (void)req->set_int("ECN", 0);
    (void)op_ici_install(*req);
    (void)op_pk_send_forced(std::move(*seg), TCPC_OUTSTRM_NETWORK);
    (void)op_ici_install(std::nullopt);
    (void)op_ici_destroy(*req);
}

void TcpManager::do_seg_rcv() {
    const Interrupt& in = intrpt();
    auto pk = op_pk_get(in.strm);
    if (!pk) return;
    SegFields f = read_segment(*pk);
    netaddr::Ipv4Address rem_addr{}, local_addr{};
    int congestion = 0;
    if (in.ici) {
        rem_addr = ici_addr(*in.ici, "src_addr");
        local_addr = ici_addr(*in.ici, "dest_addr");
        congestion = ici_int(*in.ici, "congestion_experienced", 0);
    }
    if (rem_addr.is_unspecified()) {
        log("segment with an invalid source address dropped");
        (void)op_pk_destroy(*pk);
        return;
    }
    const int rem_port = f.src_port;
    const int local_port = f.dest_port;
    const int local_key = f.remote_key;
    const int remote_key = f.local_key;

    if (TcpTcb* tcb = tcb_from_addrs(local_key, remote_key, local_port, rem_addr, rem_port)) {
        event_.event = ev::SEG_ARRIVAL;
        event_.congestion_experienced = congestion != 0;
        if (tcb->local_addr.is_unspecified()) tcb->local_addr = local_addr;
        if (tcb->rem_addr.is_unspecified()) tcb->rem_addr = rem_addr;
        if (tcb->rem_port == TCPC_PORT_UNSPEC) tcb->rem_port = rem_port;
        tcb->remote_key = remote_key;
        event_.pk = std::move(*pk);
        invoke_child(*tcb, event_);
        return;
    }
    if (f.has(flag::rst)) {
        log("RST for an unknown connection dropped");
        (void)op_pk_destroy(*pk);
        return;
    }
    if (f.has(flag::ack)) {
        log("ACK for an unknown connection: sending RST");
        send_rst(f, local_addr, rem_addr, f.ack, false, 0);
        (void)op_pk_destroy(*pk);
        return;
    }
    if (f.has(flag::syn)) {
        bool blocked = false;
        if (shared_->params.active_conn_threshold >= 0) {
            std::int64_t specified = 0;
            for (const auto& t : tcbs_)
                if (t->rem_port != TCPC_PORT_UNSPEC) ++specified;
            blocked = specified >= shared_->params.active_conn_threshold;
        }
        TcpTcb* listener = blocked ? nullptr : tcb_best_match(local_port, rem_addr, rem_port);
        if (listener) {
            listener->remote_key = remote_key;
            listener->rem_addr = rem_addr;
            listener->rem_port = rem_port;
            if (listener->local_addr.is_unspecified()) listener->local_addr = local_addr;
            if (listener->type_of_service == -1 && in.ici)
                listener->type_of_service = ici_int(*in.ici, "Type of Service", 0);
            if (!listener->stats) register_conn_stats(*listener, true);
            stat_write(shared_->stats.active_conns, 1);
            listener->counted = true;
            event_.event = ev::SEG_ARRIVAL;
            event_.congestion_experienced = congestion != 0;
            event_.pk = std::move(*pk);
            invoke_child(*listener, event_);
            return;
        }
        if (blocked) stat_write(shared_->stats.blocked_conns, 1);
        send_rst(f, local_addr, rem_addr, 0, true, f.seq + f.data_len);
        (void)op_pk_destroy(*pk);
        return;
    }
    send_rst(f, local_addr, rem_addr, 0, true, f.seq + f.data_len);
    (void)op_pk_destroy(*pk);
}

void TcpManager::do_status() {
    const Interrupt& in = intrpt();
    if (!in.ici) return;
    const packet::Ici& ici = *in.ici;
    const int conn_id = ici_int(ici, "conn_id", 0);
    const int status = ici_int(ici, "status", 0);
    if (status != TCPC_IND_CLOSED && status != TCPC_IND_ABORTED) {
        log("unknown indication from a connection process");
        return;
    }
    const TcpTcb* found = nullptr;
    for (const auto& t : tcbs_)
        if (t->conn_id == conn_id) {
            found = t.get();
            break;
        }
    if (!found) return;
    // A passive open that no peer ever reached was never counted (and a passive reset already
    // wrote its -1), so the statistic must not be decremented for it.
    if (found->counted) stat_write(shared_->stats.active_conns, -1);
    ProcessorModule* m = op_kp_module();
    const_cast<TcpTcb*>(found)->end_time = m ? m->now() : SimTime{};
    drop_tcb(found);
}

}  // namespace netlab::tcp
