// spec-bgp.md 3.2 and 4.2: the two FSM tables, the model registry and the setup store.
#include <map>
#include <mutex>

#include "netlab/bgp/processes.hpp"

namespace netlab::bgp {

using namespace netlab::process;

namespace {

std::mutex& setup_mutex() {
    static std::mutex m;
    return m;
}
std::map<ObjId, BgpSetup>& setups() {
    static std::map<ObjId, BgpSetup> m;
    return m;
}
std::map<ObjId, SpeakerRuntime*>& runtimes() {
    static std::map<ObjId, SpeakerRuntime*> m;
    return m;
}

}  // namespace

void set_bgp_setup(ObjId module, BgpSetup setup) {
    const std::lock_guard<std::mutex> lock(setup_mutex());
    setups()[module] = std::move(setup);
}

void clear_bgp_setups() {
    const std::lock_guard<std::mutex> lock(setup_mutex());
    setups().clear();
    runtimes().clear();
}

SpeakerRuntime* speaker_of(ObjId module) {
    const std::lock_guard<std::mutex> lock(setup_mutex());
    const auto it = runtimes().find(module);
    return it == runtimes().end() ? nullptr : it->second;
}

namespace detail {

std::optional<BgpSetup> take_setup(ObjId module) {
    const std::lock_guard<std::mutex> lock(setup_mutex());
    const auto it = setups().find(module);
    if (it == setups().end()) return std::nullopt;
    return it->second;
}
void publish_runtime(ObjId module, SpeakerRuntime* rt) {
    const std::lock_guard<std::mutex> lock(setup_mutex());
    if (rt == nullptr) {
        runtimes().erase(module);
    } else {
        runtimes()[module] = rt;
    }
}

}  // namespace detail

// ---- 3.2 the speaker's state table --------------------------------------------------------------

const FsmDef& Bgp::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = std::string(kModelName);
        d.initial = "Init";
        // The reference numbers the states 0..11; the order below is the state number order, so
        // that a reader can line the table up with 3.2.
        d.states = {
            {"Init", false, "init_enter", "init_exit",
             "reads the attribute tree, registers the statistics, allocates the Loc-RIB and "
             "decides whether BGP is enabled"},
            {"Create_Connection", true, "create_connection_enter", "",
             "network statements, the periodic scan, the passive listen, one child per neighbour, "
             "and only then the failure and recovery interrupts"},
            {"Active", false, "active_enter", "active_exit", "the idle/dispatch state"},
            {"Open Indication", true, "open_indication_enter", "", "an inbound active open from a peer"},
            {"Data Arrival", true, "data_arrival_enter", "", "dispatch for OPEN / KEEPALIVE / NOTIFICATION"},
            {"Init_too", false, "", "", "waits for the start interrupt; absorbs early IGP route indications"},
            {"Update Message", true, "update_message_enter", "", "dispatch for UPDATE, then propagate"},
            {"Import_rte_table", false, "", "", "the import-routing-table mode: a self-loop that never leaves"},
            {"Node failure", false, "node_failure_enter", "", "waits out the router hold time"},
            {"Open Confirm", true, "open_confirm_enter", "",
             "every other TCP indication; the only place a child is destroyed"},
            {"Disabled", false, "disabled_enter", "", "BGP not enabled on this node: a self-loop"},
            {"Receive", true, "receive_enter", "", "pulls one packet off the stream and reads its Type"},
        };
        // 25 transitions; the order inside a state is the evaluation order (3.2).
        d.transitions = {
            {"Init", "Init_too", "ENABLED_AND_NOT_IMPORT", "", "tr_50"},
            {"Init", "Import_rte_table", "ENABLED_AND_IMPORT", "", "tr_116"},
            {"Init", "Disabled", "disabled", "rtr_id_log", "tr_51"},
            {"Init_too", "Create_Connection", "BGP_START", "", "tr_52"},
            {"Init_too", "Init_too", "IP_RTE_IND", "ext_rte_ind_init_too", "tr_584"},
            {"Init_too", "Init_too", "default", "", "tr_586"},
            {"Create_Connection", "Active", "", "", "tr_7"},
            {"Active", "Open Indication", "TCP_OPEN_IND", "", "tr_69"},
            {"Active", "Open Confirm", "TCP_INTRPT", "", "tr_74"},
            {"Active", "Node failure", "NODE_FAILURE", "", "tr_569"},
            {"Active", "Active", "BGP_CHILD_IND", "", "tr_89"},
            {"Active", "Active", "IP_RTE_IND", "ext_rte_ind_active", "tr_583"},
            {"Active", "Active", "FAST_EXTERNAL_FALLOVER", "fast_fail_notify", "tr_101"},
            {"Active", "Receive", "TCP_PK_RCVD", "", "tr_51_0"},
            {"Receive", "Data Arrival", "BGP_MESSAGE", "", "tr_43"},
            {"Receive", "Update Message", "UPDATE_RCVD", "", "tr_99"},
            {"Receive", "Active", "PROCESSING_DONE", "", "tr_51_1"},
            {"Data Arrival", "Receive", "", "dec_num_pkts", "tr_44"},
            {"Update Message", "Receive", "", "dec_num_pkts", "tr_45"},
            {"Open Indication", "Active", "", "", "tr_70"},
            {"Open Confirm", "Active", "", "", "tr_594"},
            {"Node failure", "Active", "RESTART", "node_recovery_handle", "tr_577"},
            {"Node failure", "Node failure", "default", "", "tr_580"},
            {"Import_rte_table", "Import_rte_table", "", "", "tr_23"},
            {"Disabled", "Disabled", "", "", "tr_22"},
        };
        d.attributes = declare_attributes();
        // Our own state, in our own names and types -- the convention is in
        // sim/docs/model-authoring.md: this field describes what the class actually holds,
        // never a transliteration of the reference's declarations.
        d.state_vars = {"std::unique_ptr<SpeakerRuntime> rt_",
                        "process::ObjId module_, node_",
                        "int num_pkts_",
                        "std::optional<packet::Ici> transport_ici_",
                        "IntrptInfo shared_intrpt_info_",
                        "packet::Packet cur_pk_",
                        "std::optional<SimTime> failure_time_",
                        "std::shared_ptr<bool> alive_",
                        "process::Evhandle scan_event_, recovery_wait_event_"};
        d.intrpts.begsim = true;
        // 3: `Create_Connection` turns the failure and recovery interrupts on itself, last, so
        // NODE_FAILURE and RECOVERY cannot fire before BGP has started.
        // Our failure and recovery interrupts are filtered by this module attribute before they
        // are posted, so they are declared "local only" here and switched OFF in Init; the
        // reference's op_intrpt_enable pair in Create_Connection becomes the matching enable.
        d.intrpts.failure = FailMode::LocalOnly;
        d.intrpts.recovery = FailMode::LocalOnly;
        d.doc = "the BGP speaker (sim/docs/spec-bgp.md 3)";
        return d;
    }();
    return def;
}

void Bgp::bind(Binder& b) {
    b.exec("init_enter", &Bgp::init_enter);
    b.exec("init_exit", &Bgp::init_exit);
    b.exec("create_connection_enter", &Bgp::create_connection_enter);
    b.exec("active_enter", &Bgp::active_enter);
    b.exec("active_exit", &Bgp::active_exit);
    b.exec("receive_enter", &Bgp::receive_enter);
    b.exec("data_arrival_enter", &Bgp::data_arrival_enter);
    b.exec("update_message_enter", &Bgp::update_message_enter);
    b.exec("open_indication_enter", &Bgp::open_indication_enter);
    b.exec("open_confirm_enter", &Bgp::open_confirm_enter);
    b.exec("node_failure_enter", &Bgp::node_failure_enter);
    b.exec("disabled_enter", &Bgp::disabled_enter);
    b.exec("dec_num_pkts", &Bgp::dec_num_pkts);
    b.exec("rtr_id_log", &Bgp::rtr_id_log);
    b.exec("ext_rte_ind_active", &Bgp::ext_rte_ind_active);
    b.exec("ext_rte_ind_init_too", &Bgp::ext_rte_ind_init_too);
    b.exec("node_recovery_handle", &Bgp::node_recovery_handle);
    b.exec("fast_fail_notify", &Bgp::fast_fail_notify);
    b.cond("ENABLED_AND_NOT_IMPORT", &Bgp::enabled);
    b.cond("ENABLED_AND_IMPORT", &Bgp::import_table);
    b.cond("disabled", &Bgp::is_disabled);
    b.cond("BGP_START", &Bgp::bgp_start);
    b.cond("IP_RTE_IND", &Bgp::ip_rte_ind);
    b.cond("BGP_CHILD_IND", &Bgp::bgp_child_ind);
    b.cond("TCP_OPEN_IND", &Bgp::tcp_open_ind);
    b.cond("TCP_INTRPT", &Bgp::tcp_intrpt);
    b.cond("TCP_PK_RCVD", &Bgp::tcp_pk_rcvd);
    b.cond("BGP_MESSAGE", &Bgp::bgp_message);
    b.cond("UPDATE_RCVD", &Bgp::update_rcvd);
    b.cond("PROCESSING_DONE", &Bgp::processing_done);
    b.cond("NODE_FAILURE", &Bgp::node_failure);
    b.cond("RESTART", &Bgp::restart);
    b.cond("FAST_EXTERNAL_FALLOVER", &Bgp::fast_external_fallover);
}

// ---- 4.2 the child's state table ----------------------------------------------------------------

const FsmDef& BgpConn::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = std::string(kModelName);
        d.initial = "Init";
        // The FSM state numbers and the `BgpT_Connection_State` ordinals disagree (4), so
        // everything keys off the enum, which is what the parent reads out of the shared record.
        d.states = {
            {"IDLE", false, "idle_enter", "idle_exit", "the teardown state; left only on RESTART or RECOVERY"},
            {"CONNECT", false, "connect_enter", "connect_exit", "an active open is attempted here"},
            {"OPEN_CONFIRM", false, "open_confirm_enter", "open_confirm_exit",
             "a KEEPALIVE has been sent; no default transition, so an unmatched interrupt is an error"},
            {"OPEN_SENT", false, "open_sent_enter", "open_sent_exit", "the initial 240 s hold timer runs here"},
            {"ACTIVE", false, "active_enter", "active_exit",
             "the outbound open failed; waits out the ConnectRetry timer. No ERROR transition at all"},
            {"ESTABLISHED", false, "established_enter", "established_exit", "the session is up"},
            {"Init", true, "init_enter", "", "runs the state-variable initialisation once"},
        };
        // 17 transitions.
        d.transitions = {
            {"Init", "CONNECT", "", "", "tr_36"},
            {"IDLE", "CONNECT", "RESTART_OR_RECOVERY", "", "tr_50"},
            {"IDLE", "IDLE", "default", "", "tr_58"},
            {"CONNECT", "ACTIVE", "TCP_CONN_FAILURE", "", "tr_13"},
            {"CONNECT", "OPEN_SENT", "TCP_CONN_ESTABLISHED", "LOCAL_INTF_FIND", "tr_16"},
            {"CONNECT", "CONNECT", "CONNECT_RETRY_TIMER_EXPIRY", "", "tr_34"},
            {"CONNECT", "IDLE", "ERROR_OR_MAX_RETRY", "", "tr_52"},
            {"ACTIVE", "CONNECT", "CONNECT_RETRY_TIMER_EXPIRY", "", "tr_15"},
            {"ACTIVE", "OPEN_SENT", "TCP_CONN_ESTABLISHED", "LOCAL_INTF_FIND", "tr_47"},
            {"ACTIVE", "IDLE", "NODE_FAILURE", "", "tr_60"},
            {"OPEN_SENT", "OPEN_CONFIRM", "OPEN", "", "tr_9"},
            {"OPEN_SENT", "IDLE", "ERROR", "", "tr_18"},
            {"OPEN_SENT", "ACTIVE", "TCP_CONN_FAILURE", "", "tr_46"},
            {"OPEN_CONFIRM", "IDLE", "ERROR_OR_TCP_ABORT", "", "tr_10"},
            {"OPEN_CONFIRM", "ESTABLISHED", "KEEP_ALIVE", "", "tr_19"},
            {"ESTABLISHED", "IDLE", "ERROR_OR_TCP_ABORT", "", "tr_20"},
            {"ESTABLISHED", "ESTABLISHED", "default", "", "tr_21"},
        };
        // Our own state, in our own names and types -- the convention is in
        // sim/docs/model-authoring.md: this field describes what the class actually holds,
        // never a transliteration of the reference's declarations.
        d.state_vars = {"ConnInfo* conn_",
                        "tcp::TcpApi tcp_",
                        "int connect_retry_count_",
                        "TcpConnStatus transp_conn_status_",
                        "bool as_number_mismatch_, unexpected_signal_received_",
                        "bool is_connect_retry_timer_set_, is_hold_timer_set_, is_keepalive_timer_set_, is_restart_timer_set_",
                        "process::Evhandle connect_retry_event_, hold_event_, keepalive_event_, restart_event_",
                        "std::optional<SimTime> mrai_event_time_",
                        "std::size_t keepalives_sent_, opens_sent_, notifications_sent_, updates_sent_",
                        "std::size_t active_opens_, initial_hold_arms_",
                        "SimTime initial_hold_deadline_",
                        "std::shared_ptr<bool> alive_"};
        d.doc = "one BGP peer connection (sim/docs/spec-bgp.md 4)";
        return d;
    }();
    return def;
}

void BgpConn::bind(Binder& b) {
    b.exec("init_enter", &BgpConn::init_enter);
    b.exec("idle_enter", &BgpConn::idle_enter);
    b.exec("idle_exit", &BgpConn::idle_exit);
    b.exec("connect_enter", &BgpConn::connect_enter);
    b.exec("connect_exit", &BgpConn::connect_exit);
    b.exec("active_enter", &BgpConn::active_enter);
    b.exec("active_exit", &BgpConn::active_exit);
    b.exec("open_sent_enter", &BgpConn::open_sent_enter);
    b.exec("open_sent_exit", &BgpConn::open_sent_exit);
    b.exec("open_confirm_enter", &BgpConn::open_confirm_enter);
    b.exec("open_confirm_exit", &BgpConn::open_confirm_exit);
    b.exec("established_enter", &BgpConn::established_enter);
    b.exec("established_exit", &BgpConn::established_exit);
    b.exec("LOCAL_INTF_FIND", &BgpConn::local_intf_find);
    b.cond("RESTART_OR_RECOVERY", &BgpConn::c_restart_or_recovery);
    b.cond("TCP_CONN_FAILURE", &BgpConn::c_tcp_conn_failure);
    b.cond("TCP_CONN_ESTABLISHED", &BgpConn::c_tcp_conn_established);
    b.cond("CONNECT_RETRY_TIMER_EXPIRY", &BgpConn::c_connect_retry_timer_expiry);
    b.cond("ERROR_OR_MAX_RETRY", &BgpConn::c_error_or_max_retry);
    b.cond("ERROR_OR_TCP_ABORT", &BgpConn::c_error_or_tcp_abort);
    b.cond("KEEP_ALIVE", &BgpConn::c_keep_alive);
    b.cond("OPEN", &BgpConn::c_open);
    b.cond("ERROR", &BgpConn::c_error);
    b.cond("NODE_FAILURE", &BgpConn::c_node_failure);
}

void register_models(ProcessModelRegistry& reg) {
    (void)reg.add<Bgp>(std::string(Bgp::kModelName));
    (void)reg.add<BgpConn>(std::string(BgpConn::kModelName));
}

}  // namespace netlab::bgp
