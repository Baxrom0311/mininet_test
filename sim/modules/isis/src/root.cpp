// The `isis` root process (spec-isis.md section 4): the six-state table, the start-up, the PDU
// intake, the link-state-change damping, the route-calculation scheduling, failure and recovery
// and the redistribution intake.
#include <algorithm>
#include <format>

#include "netlab/ip/formats.hpp"
#include "netlab/isis/formats.hpp"
#include "netlab/isis/interface.hpp"
#include "netlab/isis/ls.hpp"
#include "netlab/isis/processes.hpp"
#include "netlab/isis/system.hpp"

namespace netlab::isis {

using namespace netlab::process;
using namespace netlab::process::kp;

// ---- the state table ---------------------------------------------------------------------------

const FsmDef& Isis::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = std::string(kModelName);
        d.initial = "Init";
        d.states = {
            {"Init", false, "init_enter", "init_exit", "registry and protocol registration"},
            {"Wait", false, "", "wait_exit", "waiting out the IS-IS start time"},
            {"Idle", false, "", "idle_exit", "the steady state: every event is a self loop"},
            {"import_rte_table", false, "import_enter", "", "the forwarding table is imported"},
            {"NET_check", true, "net_check_enter", "", "isis_proc_init"},
            {"Stop", false, "", "stop_exit", "a configuration error: IS-IS is dead on this node"},
        };
        d.transitions = {
            {"Init", "import_rte_table", "IMPORT_TABLE", "", "tr_10"},
            {"Init", "NET_check", "IP_NOTIFICATION", "", "IP Notification"},
            {"Init", "Init", "default", "", "default_transition"},
            {"Wait", "Idle", "ISIS_START", "start_processing", "Start"},
            {"Wait", "Wait", "default", "park_interrupt", "default_transition_0"},
            {"Idle", "Idle", "ISIS_MESSAGE_RCVD", "message_receive", "message"},
            {"Idle", "Idle", "ROUTING_TABLE_CALC", "routing_table_calc_wrapper", "Route Calc"},
            {"Idle", "Idle", "FAILURE_RECOVERY", "failure_recovery", "Failure Recovery"},
            {"Idle", "Idle", "EXT_ROUTE", "ext_route", "External Route"},
            {"Idle", "Idle", "SIG_CHANGE", "sig_change", "Significant Change"},
            {"Idle", "Idle", "LS_CHANGE", "ls_change", "tr_13"},
            {"import_rte_table", "import_rte_table", "default", "", "tr_11"},
            {"NET_check", "Stop", "CONFIG_ERROR", "", "tr_16"},
            {"NET_check", "Wait", "default", "", "IP Notification_0"},
            // OPNET's `Stop` has no outgoing transition at all, so an event there aborts the
            // simulation. We discard instead: the node stays as dead as the model's, and one
            // misconfigured node cannot destroy a whole run (sim/docs/isis.md).
            {"Stop", "Stop", "default", "", "tr_stop"},
        };
        // Spec 16: the whole `IS-IS Parameters` tree, the six simulation attributes and this
        // port's two own module attributes. `read_config` / `read_sim_attrs` (src/config.cpp) are
        // the readers, and every declared default is the value they fall back to.
        d.attributes = attribute_defs();
        d.intrpts.begsim = true;
        // Our own state, in our own names and types -- the convention is in
        // sim/docs/model-authoring.md: this field describes what the class actually holds,
        // never a transliteration of the reference's declarations.
        d.state_vars = {"std::unique_ptr<System> sys_",
                        "process::ObjId module_, node_",
                        "bool config_error_",
                        "process::IntrptType ev_type_",
                        "int ev_code_, ev_strm_",
                        "std::int32_t ev_iface_",
                        "std::vector<Parked> parked_",
                        "bool replaying_"};
        d.doc = "IS-IS root process: attribute intake, PDU dispatch, LSP generation and SPF scheduling.";
        return d;
    }();
    return def;
}

void Isis::bind(Binder& b) {
    b.exec("init_enter", &Isis::init_enter);
    b.exec("init_exit", &Isis::init_exit);
    b.exec("wait_exit", &Isis::wait_exit);
    b.exec("idle_exit", &Isis::idle_exit);
    b.exec("net_check_enter", &Isis::net_check_enter);
    b.exec("import_enter", &Isis::import_enter);
    b.exec("stop_exit", &Isis::stop_exit);
    b.cond("IP_NOTIFICATION", &Isis::ip_notification);
    b.cond("IMPORT_TABLE", &Isis::import_table);
    b.cond("ISIS_START", &Isis::isis_start);
    b.cond("ISIS_MESSAGE_RCVD", &Isis::isis_message_rcvd);
    b.cond("ROUTING_TABLE_CALC", &Isis::routing_table_calc_cond);
    b.cond("EXT_ROUTE", &Isis::ext_route_cond);
    b.cond("SIG_CHANGE", &Isis::sig_change_cond);
    b.cond("FAILURE_RECOVERY", &Isis::failure_recovery_cond);
    b.cond("LS_CHANGE", &Isis::ls_change_cond);
    b.cond("CONFIG_ERROR", &Isis::config_error_cond);
    b.exec("start_processing", &Isis::start_processing);
    b.exec("park_interrupt", &Isis::park_interrupt);
    b.exec("message_receive", &Isis::message_receive);
    b.exec("routing_table_calc_wrapper", &Isis::routing_table_calc_wrapper);
    b.exec("failure_recovery", &Isis::failure_recovery);
    b.exec("ext_route", &Isis::ext_route);
    b.exec("sig_change", &Isis::sig_change);
    b.exec("ls_change", &Isis::ls_change);
}

// ---- conditions --------------------------------------------------------------------------------

bool Isis::ip_notification() const {
    return ev_type_ == IntrptType::Remote && ev_code_ == ip::kCodeRoutingWakeOperate;
}

bool Isis::import_table() const {
    return ev_type_ == IntrptType::Remote && ev_code_ == ip::kCodeRoutingWakeImport;
}

bool Isis::isis_start() const { return ev_type_ == IntrptType::Self && ev_code_ == code::kStart; }

bool Isis::isis_message_rcvd() const { return ev_type_ == IntrptType::Stream; }

bool Isis::routing_table_calc_cond() const {
    if (ev_type_ != IntrptType::Self && ev_type_ != IntrptType::Process) return false;
    return ev_code_ == code::kL1RteTableCalc || ev_code_ == code::kL2RteTableCalc ||
           ev_code_ == code::kL1Ipv4RteTableCalc || ev_code_ == code::kL1Ipv6RteTableCalc;
}

bool Isis::ext_route_cond() const {
    return ev_type_ == IntrptType::Process && ev_code_ == ip::kCodeRedistribute;
}

bool Isis::sig_change_cond() const { return false; }  // the TE significant-change path is not ported

bool Isis::failure_recovery_cond() const {
    if (ev_type_ == IntrptType::Fail || ev_type_ == IntrptType::Recover) return true;
    // Our IP module's observer relays link and node events as forced remote interrupts with the
    // codes -9001..-9004 (spec 21.4).
    return ev_type_ == IntrptType::Remote &&
           (ev_code_ == ip::kCodeLinkFail || ev_code_ == ip::kCodeLinkRecover ||
            ev_code_ == ip::kCodeNodeFail || ev_code_ == ip::kCodeNodeRecover);
}

bool Isis::ls_change_cond() const {
    if (ev_type_ == IntrptType::Process) {
        return ev_code_ >= code::kLsL1FailRecover && ev_code_ <= code::kLsL2NbrChange;
    }
    if (ev_type_ == IntrptType::Self) {
        return ev_code_ == code::kLsL1SigChange || ev_code_ == code::kLsL2ExtRoute;
    }
    return false;
}

bool Isis::config_error_cond() const { return config_error_; }

// ---- states ------------------------------------------------------------------------------------

void Isis::init_enter() {
    if (op_intrpt_type().value_or(IntrptType::Invalid) != IntrptType::BeginSim) return;
    module_ = op_id_self().value_or(kInvalidObjId);
    node_ = op_id_parent(module_).value_or(kInvalidObjId);
    sys_ = std::make_unique<System>();
    sys_->module = module_;
    sys_->node = node_;
    sys_->node_name = op_ima_obj_hname_get(node_).value_or("node");
    sys_->root = self();
    (void)op_pro_modmem_install(sys_.get());
    // Registry and protocol registration (spec 1.1): ip_encap finds the module by the
    // `protocol` attribute, which is the discovery contract of sim/docs/ip.md.
    (void)oms::oms_pr_process_register(node_, module_, self(), name::kRegistryName);
    (void)oms::oms_pr_attr_set(self(), "protocol", AttrValue{std::string(name::kRegistryName)});
    (void)oms::oms_pr_attr_set(self(), "module ID", AttrValue{static_cast<std::int64_t>(module_)});
    // Failure and recovery interrupts are disabled until IS-IS actually starts (spec 1.1 step 5).
    (void)op_intrpt_disable(IntrptType::Fail, -1);
    (void)op_intrpt_disable(IntrptType::Recover, -1);
}

void Isis::latch_event() {
    ev_type_ = op_intrpt_type().value_or(IntrptType::Invalid);
    ev_code_ = op_intrpt_code().value_or(0);
    ev_strm_ = ev_type_ == IntrptType::Stream ? op_intrpt_strm().value_or(-1) : -1;
    ev_iface_ = kIntfIndexInvalid;
    if (ev_type_ != IntrptType::Stream) return;
    if (const packet::Ici* ici = op_intrpt_ici().value_or(nullptr); ici != nullptr) {
        if (auto v = ici->get_int("incoming_intf_index")) ev_iface_ = static_cast<std::int32_t>(*v);
    }
}

void Isis::init_exit() {
    latch_event();
    // A packet that arrives before IS-IS is active is destroyed (spec 1.1).
    if (ev_type_ == IntrptType::Stream && ev_strm_ >= 0) {
        if (auto pk = op_pk_get(ev_strm_)) (void)op_pk_destroy(*pk);
    }
}

void Isis::wait_exit() {
    latch_event();
}

void Isis::idle_exit() {
    latch_event();
}

void Isis::net_check_enter() { config_error_ = !proc_init(); }

void Isis::import_enter() {
    // Spec 4: disable failure and recovery interrupts; nothing else.
    (void)op_intrpt_disable(IntrptType::Fail, -1);
    (void)op_intrpt_disable(IntrptType::Recover, -1);
}

void Isis::stop_exit() {
    // IS-IS is dead on this node; a PDU that still arrives is destroyed rather than left in the
    // input stream.
    if (op_intrpt_type().value_or(IntrptType::Invalid) != IntrptType::Stream) return;
    const int strm = op_intrpt_strm().value_or(-1);
    if (strm < 0) return;
    if (auto pk = op_pk_get(strm)) (void)op_pk_destroy(*pk);
}

// ---- start-up ----------------------------------------------------------------------------------

bool Isis::proc_init() {
    if (sys_ == nullptr) return false;
    sys_->cfg = read_config(module_);
    sys_->sim = read_sim_attrs();
    sys_->log.init(sys_->sim);
    sys_->stats.register_all(sys_->cfg.write_traffic_stats);
    // Exactly one outgoing stream, to ip_encap (spec 1.2): anything else is fatal.
    const int out_streams = op_topo_assoc_count(module_, TopoAssoc::Out, ObjType::Stream).value_or(0);
    if (out_streams != 1) {
        (void)op_sim_end("IS-IS: the isis module must have exactly one outgoing stream to ip_encap",
                         std::format("node {} has {}", sys_->node_name, out_streams));
        return false;
    }
    sys_->ip_outstrm = op_strm_max_index_out().value_or(0);
    sys_->ip = ip::RouteApi::attach(node_);
    if (!sys_->ip.attached()) return false;
    if (!sv_init()) return false;
    redist_init();
    // The self interrupt at the IS-IS start time (spec 1.1 step 5).
    (void)op_intrpt_schedule_self(SimTime::from_seconds(sys_->start_time), code::kStart);
    return true;
}

bool Isis::sv_init() {
    System& sys = *sys_;
    const ProcessConfig& p = sys.cfg.process;
    sys.system_id_len = p.system_id_len == 0 ? kDefaultSystemIdLen : p.system_id_len;
    sys.max_area_addrs = p.max_area_addrs == 0 ? static_cast<std::uint8_t>(kDefaultMaxAreaAddrs) : p.max_area_addrs;
    sys.system_type = p.system_type;
    sys.rte_table.admin_weight = p.admin_weight;
    sys.lsp_gen_time = p.min_generation_interval;
    sys.node_ip_support = IpSupport::Ipv4;
    sys.options = 0;
    // `Metric Style` sets a bit only for the value `Wide`, so `Both` behaves as `Narrow`
    // (spec 14.3).
    if (p.metric_style[index_of(IntfLevel::L1)] == kMetricStyleWide) sys.options |= sys_opt::kWideMetricsL1;
    if (p.metric_style[index_of(IntfLevel::L2)] == kMetricStyleWide) sys.options |= sys_opt::kWideMetricsL2;
    if (p.hello_padding) sys.options |= sys_opt::kHelloPadding;  // set, never tested
    if (p.sticky_dr) sys.options |= sys_opt::kStickyDr;          // set, never tested
    // The start time, floored at ISISC_DEFAULT_START_TIME (spec 16.1, T-1).
    double start = 0;
    if (auto dist = op_dist_load_from_string(p.start_time)) start = op_dist_outcome(*dist).value_or(0.0);
    sys.start_time = std::max(start, kDefaultStartTime);
    for (std::size_t k = 0; k < kIntfLevelMax; ++k) {
        LevelControl& lc = sys.level_control[k];
        lc.level = level_of(static_cast<IntfLevel>(k));
        lc.next_lsp_seq_num = 1;  // our port reserves 0 for the placeholder (spec 11.3, T-18)
        lc.next_psn_seq_num = 1;
    }
    // A level-1-2 system uses the MINIMUM of the two configured minimum intervals at both
    // levels (spec 4.3).
    const double l1 = p.spf_min_interval[index_of(IntfLevel::L1)];
    const double l2 = p.spf_min_interval[index_of(IntfLevel::L2)];
    const double both = std::min(l1, l2);
    for (std::size_t k = 0; k < kIntfLevelMax; ++k) {
        const double v = sys.system_type == Level::L1L2 ? both : (k == 0 ? l1 : l2);
        for (std::size_t t = 0; t < kNumTopology; ++t) {
            sys.level_control[k].rt_calc_time[t] = v;
            // The initial stamp is minus the interval, so the very first calculation runs with
            // delay 0 (spec 4.3).
            sys.level_control[k].last_rt_calc_time[t] = SimTime{} - SimTime::from_seconds(v);
        }
    }
    if (!net_list_parse()) return false;
    intf_info_parse();
    return true;
}

bool Isis::net_list_parse() {
    System& sys = *sys_;
    const std::vector<std::string>& rows = sys.cfg.process.nets;
    if (rows.empty()) {
        isisnl_no_net_configured(sys.log, sys.node_name);
        return false;
    }
    // More rows than `Maximum Area Addresses`: a warning, and the surplus rows are not read at
    // all (spec 3.2).
    std::size_t count = rows.size();
    if (count > sys.max_area_addrs) {
        isisnl_too_many_nets(sys.log, sys.node_name, count, sys.max_area_addrs);
        count = sys.max_area_addrs;
    }
    const auto add_area = [&](const Id& area) {
        const bool known = std::any_of(sys.areas.begin(), sys.areas.end(),
                                       [&](const Id& a) { return Id::compare_with_length(a, area) == 0; });
        if (!known) sys.areas.push_back(area);
    };
    // The first valid NET decides the system id; an unset row is skipped silently and an
    // unparsable one is logged and skipped.
    std::size_t index = 0;
    bool found = false;
    std::string first_net;
    while (!found && index < count) {
        const std::string& row = rows[index];
        ++index;
        if (row == "Specify...") continue;
        const auto parsed = net_parse(row, sys.system_id_len);
        if (parsed) {
            sys.system_id = parsed->system;
            add_area(parsed->area);
            first_net = row;
            found = true;
            break;
        }
        if (parsed.error() == NetError::BadNet) isisnl_invalid_net(sys.log, sys.node_name, row);
    }
    // IS-IS needs one valid NET to run at all; without one `isis_sv_init` fails and the node
    // ends in `Stop` (spec 1.1, 3.2).
    if (!found) {
        isisnl_no_net_configured(sys.log, sys.node_name);
        return false;
    }
    for (; index < count; ++index) {
        const std::string& row = rows[index];
        if (row == "Specify...") continue;
        const auto parsed = net_parse(row, sys.system_id_len);
        if (!parsed) {
            if (parsed.error() == NetError::BadNet) isisnl_invalid_net(sys.log, sys.node_name, row);
            continue;
        }
        if (Id::compare_with_length(sys.system_id, parsed->system) != 0) {
            // The system id of the FIRST NET wins and this row is ignored (spec 3.2).
            isisnl_nets_with_different_system_id(sys.log, sys.node_name, first_net, row,
                                                 sys.system_id_len * 2);
            continue;
        }
        add_area(parsed->area);
    }
    return true;
}

void Isis::intf_info_parse() {
    System& sys = *sys_;
    const ip::IfaceTable& ifaces = sys.ip.interfaces();
    sys.intf_table.clear();
    sys.intf_table.resize(ifaces.size());
    for (std::size_t k = 0; k < ifaces.size(); ++k) {
        const auto index = static_cast<std::int32_t>(k);
        const ip::Iface& f = ifaces.at(index);
        if ((f.routing_protocols & ip::rte_proto_bit::isis) == 0) continue;
        if (f.status == ip::IfaceStatus::Shutdown) continue;
        if (!f.has_address) continue;
        const IfaceInfoConfig* row = nullptr;
        for (const IfaceInfoConfig& r : sys.cfg.interfaces) {
            if (r.name == f.name) {
                row = &r;
                break;
            }
        }
        auto intf = std::make_unique<Interface>();
        intf->system = &sys;
        intf->index = index;
        intf->name = f.name;
        intf->ip_address = f.primary.addr;
        intf->prefix = f.primary.prefix;
        for (const ip::AddressRange& r : f.secondary) {
            intf->secondary_addresses.push_back(r.addr);
            intf->secondary_prefixes.push_back(r.prefix);
        }
        intf->ip_support = IpSupport::Ipv4;
        intf->connected = f.out_strm != ip::kPortNumInvalid;
        if (f.is_loopback()) {
            // A loopback gets the system's own type as its circuit type, goes into both level
            // interface lists and gets NO interface FSM (spec 16.2). The attribute-row lookup
            // and the `continue` on a missing row sit INSIDE the model's non-loopback branch,
            // so a loopback needs no `Interface Information` row at all: it is built, listed
            // and advertised whatever the row table holds (spec 16.2, 24.16). It never uses
            // the row's retransmit interval either, because it has no FSM.
            intf->loopback = true;
            intf->type = IntfType::P2P;
            intf->circuit_type = sys.system_type;
            intf->state = IntfState::Loopback;
            Interface* raw = intf.get();
            sys.intf_table[k] = std::move(intf);
            for (const Level l : {Level::L1, Level::L2}) {
                if (has_level(sys.system_type, l)) sys.control(l).interfaces.push_back(raw);
            }
            continue;
        }
        if (row == nullptr) {
            isisnl_missing_interface_attr_row(sys.log, sys.node_name, f.name);
            continue;
        }
        intf->retrans_interval = row->retransmit_interval;
        intf->type = row->interface_type;
        Level circuit = row->circuit_type;
        // Circuit-type consistency (spec 15.1): a single-level circuit on the other
        // single-level system is a misconfiguration; a level-1-2 circuit on a single-level
        // system is silently narrowed.
        if (circuit != Level::L1L2 && !has_level(sys.system_type, circuit)) {
            isisnl_misconfigured_interface(sys.log, sys.node_name, f.name, circuit, sys.system_type);
            continue;
        }
        if (sys.system_type != Level::L1L2) circuit = level_and(circuit, sys.system_type);
        intf->circuit_type = circuit;
        // The ISH and point-to-point IIH intervals are per interface: on a level-1-2
        // point-to-point circuit they are the minimum of the two levels' hello intervals
        // (spec 16.2).
        double hello = row->levels[index_of(IntfLevel::L1)].hello_interval;
        if (circuit == Level::L1L2) {
            hello = std::min(row->levels[index_of(IntfLevel::L1)].hello_interval,
                             row->levels[index_of(IntfLevel::L2)].hello_interval);
        } else if (circuit == Level::L2) {
            hello = row->levels[index_of(IntfLevel::L2)].hello_interval;
        }
        intf->p2p_iih_send_interval = hello;
        intf->ish_send_interval = hello;
        Interface* raw = intf.get();
        sys.intf_table[k] = std::move(intf);
        for (const Level l : {Level::L1, Level::L2}) {
            if (!has_level(circuit, l)) continue;
            sys.control(l).interfaces.push_back(raw);
            (void)interface_fsm_create(sys, *raw, intf_level_of(l));
        }
    }
}

void Isis::redist_init() {
    System& sys = *sys_;
    const RedistConfig& r = sys.cfg.process.redist;
    if (!r.enabled) return;
    std::vector<ip::RouteProto> sources;
    for (const RedistProtoConfig& p : r.protocols) {
        if (!p.enabled) continue;
        std::optional<ip::RouteProto> proto;
        if (p.protocol == "Directly Connected") proto = ip::RouteProto::DirectlyConnected;
        else if (p.protocol == "Static") proto = ip::RouteProto::Static;
        else if (p.protocol == "BGP") proto = ip::RouteProto::Bgp;
        else if (p.protocol == "OSPF") proto = ip::RouteProto::Ospf;
        else if (p.protocol == "EIGRP") proto = ip::RouteProto::Eigrp;
        else if (p.protocol == "IGRP") proto = ip::RouteProto::Igrp;
        else if (p.protocol == "RIP") proto = ip::RouteProto::Rip;
        else if (p.protocol == "RIPng") proto = ip::RouteProto::Ripng;
        else if (p.protocol == "IS-IS") proto = ip::RouteProto::Isis;
        if (!proto) continue;
        if (*proto == ip::RouteProto::Isis) continue;  // no self-redistribution (spec 15.3)
        double metric = p.metric;
        if (metric < 0) metric = r.default_metric;
        // `Not Configured` combined with `Use Default Metric` falls back to the attribute's own
        // symbol, 20 (spec 15.3); OPNET asks IP for a vendor default we do not model.
        if (metric < 0) metric = kDefaultRedistMetric;
        sys.redist_metric[static_cast<std::size_t>(*proto)] = metric;
        sources.push_back(*proto);
    }
    if (sources.empty()) return;
    (void)sys.ip.register_routing_process(ip::RouteProto::Isis, 0, sources);
}

void Isis::start_processing() {
    System& sys = *sys_;
    // 1. A node that is failed at the IS-IS start time never starts IS-IS at all, because the
    //    failure and recovery interrupts stay disabled (spec 4.1).
    bool node_up = true;
    if (auto v = op_ima_obj_attr_get_int32(node_, kNodeConditionAttr)) node_up = *v != 0;
    if (!node_up) {
        isisnl_node_failed_at_start(sys.log, sys.node_name);
        return;
    }
    // 2, 3. Mark the system active and re-enable the failure and recovery interrupts.
    sys.isis_active = true;
    (void)op_intrpt_enable(IntrptType::Fail, -1);
    (void)op_intrpt_enable(IntrptType::Recover, -1);
    sys.ip.subscribe_events(module_);
    // 4. Every interface that is neither absent nor a loopback is brought up, level 1 first.
    for (std::size_t k = 0; k < sys.intf_table.size(); ++k) {
        Interface* intf = sys.intf_table[k].get();
        if (intf == nullptr || intf->loopback) continue;
        for (const Level l : {Level::L1, Level::L2}) {
            IntfFsm* fsm = intf->fsm_of(l);
            if (fsm == nullptr || !fsm->proc.valid()) continue;
            InvokeInfo info{code::kInterfaceUp, fsm};
            (void)op_pro_invoke(fsm->proc, &info);
        }
    }
    // 5. Replay the interrupts parked in `Wait`, AFTER the interfaces are up.
    pending_interrupts_process();
}

void Isis::park_interrupt() {
    // A redistribution interrupt is handled at once rather than parked. Its payload is owned by
    // the ICI, which the replay of spec 4.1 no longer has -- the model parks only the interrupt
    // type and code -- so parking it would drop a route and leak the payload. Handling it early
    // is harmless: it only fills `ext_route_lptr` and posts the LS change of code 11, which an
    // inactive system's LSP generation and route calculation both decline.
    if (ext_route_cond()) {
        ext_route();
        return;
    }
    parked_.push_back(Parked{ev_type_, ev_code_, ev_strm_, ev_iface_});
}

void Isis::pending_interrupts_process() {
    std::vector<Parked> parked;
    parked.swap(parked_);
    replaying_ = true;
    for (const Parked& p : parked) {
        ev_type_ = p.type;
        ev_code_ = p.code;
        ev_strm_ = p.strm;
        ev_iface_ = p.iface;
        if (isis_message_rcvd()) {
            message_receive();
        } else if (routing_table_calc_cond()) {
            routing_table_calc_wrapper();
        } else if (ls_change_cond()) {
            ls_change();
        } else if (failure_recovery_cond()) {
            failure_recovery();
        }
    }
    replaying_ = false;
}

// ---- PDU intake (spec 4.5) ---------------------------------------------------------------------

void Isis::message_receive() {
    System& sys = *sys_;
    if (ev_strm_ < 0) return;
    auto pk = op_pk_get(ev_strm_);
    if (!pk) return;
    if (!is_isis_packet(*pk)) {
        (void)op_pk_destroy(*pk);
        return;
    }
    auto pdu = packet_to_pdu(*pk);
    if (!pdu) {
        (void)op_pk_destroy(*pk);
        return;
    }
    if (!header_check(pdu->header, sys.system_id_len, sys.max_area_addrs)) {
        isisnl_discard_packet(sys.log, sys.node_name, pdu->header,
                              "the PDU header check failed: the system-id length or the maximum "
                              "number of area addresses does not match this system's");
        (void)op_pk_destroy(*pk);
        return;
    }
    sys.stats.count_received(pk->size_bits());
    ++sys.counters.pdus_received;
    if (sys.cfg.record_history) {
        sys.pdu_trace.push_back(PduTraceEntry{op_sim_time().value_or(SimTime{}), pdu->header.pdu_type, ev_iface_,
                                              pk->size_bits(), false, pdu->sequence_num});
    }
    (void)op_pk_destroy(*pk);
    message_process(ev_iface_, std::move(*pdu));
}

void Isis::message_process(std::int32_t iface_index, Pdu&& pdu) {
    System& sys = *sys_;
    Interface* intf = intf_from_index(sys, iface_index);
    if (intf == nullptr) return;
    bool force_to_l2 = false;
    if (is_iih(pdu.header.pdu_type)) {
        if (!iih_pdu_check(sys, *intf, pdu, force_to_l2)) return;  // traced only, not logged
    }
    Level pdu_level;
    if (pdu.header.pdu_type == PduType::P2PIsh) {
        // An ISH is explicitly given both levels, so one ISH on a level-1-2 point-to-point link
        // creates two neighbour processes (spec 4.5).
        pdu_level = Level::L1L2;
    } else if (force_to_l2) {
        pdu_level = Level::L2;
    } else if (pdu.header.pdu_type == PduType::P2PIih) {
        // A point-to-point IIH carries no level in its type: its own Circuit Type field is what
        // decides which levels it serves.
        pdu_level = pdu.circuit_type;
    } else {
        pdu_level = level_of(pdu.header.pdu_type);
    }
    bool any = false;
    for (const Level l : {Level::L1, Level::L2}) {
        if (!has_level(pdu_level, l) || !has_level(intf->circuit_type, l)) continue;
        if (intf->fsm_of(l) != nullptr) any = true;
    }
    if (!any) return;  // level mismatch: traced only
    for (const Level l : {Level::L1, Level::L2}) {
        if (!has_level(pdu_level, l) || !has_level(intf->circuit_type, l)) continue;
        IntfFsm* fsm = intf->fsm_of(l);
        if (fsm == nullptr || !fsm->proc.valid()) continue;
        // Every level gets its own copy; the child owns it (spec 4.5).
        LevelPacketData data;
        data.pdu = std::make_unique<Pdu>(pdu);
        data.rcvd_intf = intf;
        InvokeInfo info{code::kMessageRcvd, &data};
        (void)op_pro_invoke(fsm->proc, &info);
    }
}

// ---- link-state changes (spec 4.2) -------------------------------------------------------------

void Isis::ls_change() { ls_change_code(ev_code_); }

void Isis::ls_change_code(int code) {
    System& sys = *sys_;
    const SimTime now = op_sim_time().value_or(SimTime{});
    const SimTime at = now + SimTime::from_seconds(kLspGenDelaySeconds);
    const auto pending = [](const Evhandle& h) { return op_ev_valid(h) && op_ev_pending(h).value_or(false); };
    const auto schedule_gen = [&](Level level) {
        LevelControl& lc = sys.control(level);
        if (pending(lc.lsp_gen_ev)) return;
        const std::size_t k = index_of(intf_level_of(level));
        sys.lsp_gen_args[k] = RteCalcArg{&sys, static_cast<std::uint8_t>(raw(level))};
        auto ev = op_intrpt_schedule_call(
            at, 0,
            [](void* arg) {
                auto* a = static_cast<RteCalcArg*>(arg);
                (void)ls_lsp_generate(*a->sys, static_cast<Level>(a->code));
            },
            &sys.lsp_gen_args[k]);
        if (ev) lc.lsp_gen_ev = *ev;
    };
    if (code::is_l1_change(code)) schedule_gen(Level::L1);
    // Unconditional on the code, which is the asymmetry of spec 4.2: an L1-only change still
    // schedules an L2 generation, which then returns at once if the system is not level-2.
    schedule_gen(Level::L2);
    if (code == code::kLsL1SigChange) return;
    const SimTime calc_at = now + SimTime::from_seconds(kRteCalcDelaySeconds);
    if (supports(sys.node_ip_support, IpSupport::Ipv4) && !pending(sys.rt_calc_ev[index_of(Topology::Ipv4)])) {
        if (auto ev = op_intrpt_schedule_self(calc_at, code::kL1Ipv4RteTableCalc)) {
            sys.rt_calc_ev[index_of(Topology::Ipv4)] = *ev;
        }
    }
    if (supports(sys.node_ip_support, IpSupport::Ipv6) && !pending(sys.rt_calc_ev[index_of(Topology::Ipv6)])) {
        if (auto ev = op_intrpt_schedule_self(calc_at, code::kL1Ipv6RteTableCalc)) {
            sys.rt_calc_ev[index_of(Topology::Ipv6)] = *ev;
        }
    }
}

// ---- route calculation (spec 4.3) --------------------------------------------------------------

void Isis::routing_table_calc_wrapper() {
    System& sys = *sys_;
    switch (ev_code_) {
        case code::kL1RteTableCalc:
        case code::kL2RteTableCalc:
            routing_table_calc(sys, Topology::Ipv4);
            routing_table_calc(sys, Topology::Ipv6);
            break;
        case code::kL1Ipv4RteTableCalc: routing_table_calc(sys, Topology::Ipv4); break;
        case code::kL1Ipv6RteTableCalc: routing_table_calc(sys, Topology::Ipv6); break;
        default:
            (void)op_sim_end("IS-IS: unknown route-calculation code", std::format("code {}", ev_code_));
            break;
    }
}

// ---- failure and recovery (spec 4.4) -----------------------------------------------------------

void Isis::failure_recovery() {
    System& sys = *sys_;
    if (!sys.isis_active) return;
    int code = ev_code_;
    std::int32_t iface = kIntfIndexInvalid;
    if (ev_type_ == IntrptType::Fail) {
        code = ip::kCodeNodeFail;
    } else if (ev_type_ == IntrptType::Recover) {
        code = ip::kCodeNodeRecover;
    } else {
        iface = sys.ip.last_event().iface_index;
    }
    if (code == ip::kCodeNodeFail || code == ip::kCodeNodeRecover) {
        system_status_change(code == ip::kCodeNodeRecover);
        return;
    }
    Level affected = Level::None;
    link_fail_recover(iface, code == ip::kCodeLinkRecover, affected);
    post_ls_change(affected, code == ip::kCodeLinkFail);
}

void Isis::system_status_change(bool up) {
    System& sys = *sys_;
    Level affected = Level::None;
    for (std::size_t k = 0; k < sys.intf_table.size(); ++k) {
        Interface* intf = sys.intf_table[k].get();
        if (intf == nullptr || intf->loopback) continue;
        link_fail_recover(static_cast<std::int32_t>(k), up, affected);
    }
    // A node that went down loses every IS-IS route from the IP common route table at once.
    if (!up) (void)routes_delete_from_ip(sys);
    post_ls_change(affected, !up);
}

void Isis::link_fail_recover(std::int32_t iface, bool up, Level& affected) {
    System& sys = *sys_;
    Interface* intf = sys.interface(iface);
    if (intf == nullptr || intf->loopback) return;
    for (const Level l : {Level::L1, Level::L2}) {
        IntfFsm* fsm = intf->fsm_of(l);
        if (fsm == nullptr || !fsm->proc.valid()) continue;
        // Only `Down` and `Waiting` have a default transition (spec 5), so an INTERFACE_UP
        // delivered to a circuit that is not in `Down` is a missing-transition failure that
        // disables the process for the rest of the run. There is no reference behaviour to
        // reproduce: the model's circuits are already in `Down` in every sequence its own
        // failure and recovery handling produces, and for any other sequence an INTERFACE_UP
        // in `Point-to-Point`, `DIS`, `DIS-Other` or `Calc DIS` ends the simulation through
        // FSM_TEST_LOGIC. Our IP event relay reaches three such sequences (a link repaired
        // while the node is failed, a recovery with no preceding failure, a link recovery for
        // a link that never failed), so the redundant event is dropped here rather than handed
        // to a state that has no answer for it (spec 24.19). The down
        // direction needs no guard: `Down` absorbs INTERFACE_DOWN through tr_49. The level
        // still counts as affected, because the model ORs the whole circuit type into its
        // `failed_circuit_type` once, outside the per-level invokes.
        affected = level_or(affected, l);
        if (up && fsm->state != IntfState::Down) continue;
        InvokeInfo info{up ? code::kInterfaceUp : code::kInterfaceDown, fsm};
        (void)op_pro_invoke(fsm->proc, &info);
    }
}

void Isis::post_ls_change(Level affected, bool failure) {
    (void)failure;
    System& sys = *sys_;
    const SimTime now = op_sim_time().value_or(SimTime{});
    if (has_level(affected, Level::L1)) {
        post_to_root(sys, now, code::kLsL1FailRecover);
        ++sys.counters.ls_fail_recover_posted;
    }
    if (has_level(affected, Level::L2)) {
        post_to_root(sys, now, code::kLsL2FailRecover);
        ++sys.counters.ls_fail_recover_posted;
    }
}

// ---- redistribution (spec 15.4) ----------------------------------------------------------------

void Isis::ext_route() {
    System& sys = *sys_;
    ip::RedistInfo* info = ip::RouteApi::redist_info_of_current_interrupt();
    if (info == nullptr) return;
    const netaddr::Ipv4Prefix prefix = info->rte_table_entry.prefix;
    const ip::RouteProto src = info->rte_table_entry.proto;
    const bool withdraw = info->redist_type == ip::RedistAction::Withdraw;
    const std::int32_t src_iface =
        info->rte_table_entry.hops.empty() ? kIntfIndexInvalid : info->rte_table_entry.hops.front().port.iface;
    ip::Fib::redist_info_destroy(info);
    if (src == ip::RouteProto::Isis) return;  // never our own routes
    bool changed = false;
    const auto it = std::find_if(sys.ext_routes.begin(), sys.ext_routes.end(),
                                 [&](const IpReach& e) { return e.prefix == prefix; });
    if (withdraw) {
        if (it != sys.ext_routes.end()) {
            sys.ext_routes.erase(it);
            changed = true;
        }
    } else {
        const double metric = sys.redist_metric[static_cast<std::size_t>(src)];
        if (metric < 0) return;  // this source is not redistributed
        IpReach e;
        e.prefix = prefix;
        e.metric = static_cast<std::uint32_t>(metric);
        e.intf_index = src_iface;
        if (it != sys.ext_routes.end()) {
            if (it->metric != e.metric) {
                *it = e;
                changed = true;
            }
        } else {
            // Keep the list in prefix order so that the TLV it produces is a pure function of
            // the set of redistributed routes.
            const auto pos = std::lower_bound(sys.ext_routes.begin(), sys.ext_routes.end(), e,
                                              [](const IpReach& a, const IpReach& b) {
                                                  if (a.prefix.network() != b.prefix.network()) {
                                                      return a.prefix.network().value() < b.prefix.network().value();
                                                  }
                                                  return a.prefix.length() < b.prefix.length();
                                              });
            sys.ext_routes.insert(pos, e);
            changed = true;
        }
    }
    if (!changed) return;
    const auto pending = [](const Evhandle& h) { return op_ev_valid(h) && op_ev_pending(h).value_or(false); };
    if (pending(sys.ls_change_ext_ev)) return;
    // A self interrupt with code 11 at the CURRENT time, which `LS_CHANGE` then picks up and
    // spec 4.2 damps (spec 15.4).
    if (auto ev = op_intrpt_schedule_self(op_sim_time().value_or(SimTime{}), code::kLsL2ExtRoute)) {
        sys.ls_change_ext_ev = *ev;
        ++sys.counters.ls_ext_route_posted;
    }
}

void Isis::sig_change() {}

}  // namespace netlab::isis
