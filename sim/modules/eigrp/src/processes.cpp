// The `eigrp` root and the `eigrp_as` child (sim/docs/spec-eigrp.md sections 3, 4, 15, 17, 18).
#include <algorithm>
#include <format>

#include "netlab/eigrp/processes.hpp"

namespace netlab::eigrp {

using namespace netlab::process;
using namespace netlab::process::kp;

namespace {

// Our own interrupt code for the redistribution notification, which IP delivers as a process
// interrupt with this code (spec 12.1, ip spec 13.6).
constexpr int kCodeRedistribute = ip::kCodeRedistribute;

// Our process engine's `InvokeMode` names the mechanism rather than wearing OPNET's labels:
// `Direct` means "another process invoked me with op_pro_invoke", which is what the reference
// calls OPC_PROINV_INDIRECT, and `Indirect` means "my own scheduled interrupt", the reference's
// OPC_PROINV_DIRECT. (The kp.hpp constants OPC_PROINV_DIRECT/INDIRECT are mapped the other way
// round and nothing uses them; reported, not changed here.) These two names make the transition
// conditions below read like the spec's.
constexpr InvokeMode kParentInvoked = InvokeMode::Direct;
constexpr InvokeMode kOwnInterrupt = InvokeMode::Indirect;

bool trace_on(std::string_view label) {
    return op_prg_odb_ltrace_active(label) || op_prg_odb_ltrace_active(trace::all);
}

}  // namespace

// ================================ eigrp: the root ================================================

const FsmDef& Eigrp::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = std::string(kModelRoot);
        d.initial = "INIT";
        // All four states are unforced: the root blocks after every state's enter executives
        // (spec 3).
        d.states = {
            {"INIT", false, "sv_init_start", "init_exit", "reads the attribute tree and registers"},
            {"WAIT", false, "", "wait_exit", "the operational state"},
            {"SHUTDOWN", false, "", "shutdown_exit",
             "all EIGRP activity has ended for the rest of the run"},
            {"IMPORT", false, "intrpt_disable_fail_rec", "", "the forwarding table is imported"},
        };
        // Declaration order is evaluation order; the first true condition wins (spec 3).
        d.transitions = {
            {"INIT", "IMPORT", "IMPORT_TABLE", "", "tr_import"},
            {"INIT", "WAIT", "IP_NOTIF", "ip_notif_process", "tr_ip_notif"},
            {"INIT", "INIT", "default", "", "tr_init_default"},
            {"WAIT", "SHUTDOWN", "SHUTDOWN", "intrpt_disable", "tr_shutdown"},
            {"WAIT", "WAIT", "PKT_RCVD", "pkt_to_as_process_forward", "tr_pkt_rcvd"},
            {"WAIT", "WAIT", "FAIL_REC", "fail_rec_intrpt_process", "tr_fail_rec"},
            // `WAIT` has no default transition: an interrupt matching none of the three
            // conditions leaves the process in WAIT with nothing executed (spec 3).
            {"SHUTDOWN", "SHUTDOWN", "", "", "tr_shutdown_loop"},
            {"IMPORT", "IMPORT", "", "", "tr_import_loop"},
        };
        // Our own state, in our own names and types -- the convention is in
        // sim/docs/model-authoring.md: this field describes what the class actually holds,
        // never a transliteration of the reference's declarations.
        d.state_vars = {"std::unique_ptr<ModuleMemory> mm_",
                        "process::IntrptType type_",
                        "int code_"};
        // Spec 16.1 and 16.3: the whole `EIGRP Parameters` tree plus the simulation attributes.
        // `read_config` (src/attributes.cpp) is the reader, and every default declared there is
        // the value it falls back to, so publishing the interface changes no run.
        d.attributes = attribute_defs();
        d.intrpts.begsim = true;
        // The module's `failure intrpts` and `recovery intrpts` are both "network wide" in the
        // reference, which is how the root learns that a duplex link somewhere else in the
        // network has failed; it then decides from op_intrpt_source() whether the object is one
        // of its own (spec 3.4). The child process of the same module needs no setting of its
        // own, because only a module's root process is given these interrupts.
        d.intrpts.failure = FailMode::NetworkWide;
        d.intrpts.recovery = FailMode::NetworkWide;
        d.doc = "EIGRP root process: one per eigrp processor module.";
        return d;
    }();
    return def;
}

void Eigrp::bind(Binder& b) {
    b.exec("sv_init_start", &Eigrp::sv_init_start);
    b.exec("init_exit", &Eigrp::init_exit);
    b.exec("ip_notif_process", &Eigrp::ip_notif_process);
    b.exec("intrpt_disable_fail_rec", &Eigrp::intrpt_disable_fail_rec);
    b.exec("wait_exit", &Eigrp::wait_exit);
    b.exec("intrpt_disable", &Eigrp::intrpt_disable);
    b.exec("pkt_to_as_process_forward", &Eigrp::pkt_to_as_process_forward);
    b.exec("fail_rec_intrpt_process", &Eigrp::fail_rec_intrpt_process);
    b.exec("shutdown_exit", &Eigrp::shutdown_exit);
    b.cond("IMPORT_TABLE", &Eigrp::import_table);
    b.cond("IP_NOTIF", &Eigrp::ip_notif);
    b.cond("SHUTDOWN", &Eigrp::is_shutdown);
    b.cond("PKT_RCVD", &Eigrp::pkt_rcvd);
    b.cond("FAIL_REC", &Eigrp::fail_rec);
}

void Eigrp::sv_init_start() {
    mm_ = std::make_unique<ModuleMemory>();
    ModuleMemory& mm = *mm_;
    mm.module = op_id_self().value_or(kInvalidObjId);
    mm.node = op_topo_parent(mm.module).value_or(kInvalidObjId);
    mm.node_name = op_ima_obj_hname_get(mm.node).value_or(std::string{});
    // Register in the process registry and tell IP which higher-layer protocol we are, which is
    // what `ip_encap` maps to a stream index (spec 3.1 steps 2 and 3).
    (void)oms::oms_pr_process_register(mm.node, mm.module, self(), std::string(kRegistryProtocol));
    (void)oms::oms_pr_attr_set(self(), "protocol", AttrValue{std::string(kRegistryProtocol)});
    (void)oms::oms_pr_attr_set(self(), "ip protocol number",
                               AttrValue{static_cast<std::int64_t>(kIpProtocolNumber)});

    mm.cfg = read_config(mm.module);
    // The `Start Time` distribution of every address family is sampled once; a sample of zero or
    // less is replaced by 5 s and logged (spec 3.1 step 5).
    for (AsConfig& as : mm.cfg.processes) {
        double start = as.start_time;
        if (auto dist = op_dist_load_from_string(as.start_time_dist)) {
            start = op_dist_outcome(*dist).value_or(start);
        }
        if (start <= 0) {
            mm.deferred_log.emplace_back(
                LogKind::NegStartTime,
                std::format("The sampled EIGRP start time of process {} was {}, which is not "
                            "positive; {} s is used instead.",
                            as.process_id, start, kDefaultStartTime));
            start = kDefaultStartTime;
        }
        as.start_time = start;
        mm.latest_start_time = std::max(mm.latest_start_time, start);
    }
    mm.metric_table = mm.cfg.metric_table.empty() ? MetricComponentTable::shipped() : mm.cfg.metric_table;
    // Fail and recovery interrupts are disabled until initialisation is complete (spec 3).
    (void)op_intrpt_disable(OPC_INTRPT_FAIL, kStatIndexNone);
    (void)op_intrpt_disable(OPC_INTRPT_RECOVER, kStatIndexNone);
}

void Eigrp::intrpt_disable_fail_rec() {
    (void)op_intrpt_disable(OPC_INTRPT_FAIL, kStatIndexNone);
    (void)op_intrpt_disable(OPC_INTRPT_RECOVER, kStatIndexNone);
}

void Eigrp::init_exit() {
    type_ = op_intrpt_type().value_or(IntrptType::Invalid);
    code_ = op_intrpt_code().value_or(0);
    // Anything that arrives before initialisation is complete is received and destroyed, so the
    // kernel does not hold it (spec 3, INIT exit executives).
    if (type_ == IntrptType::Stream) {
        const int strm = op_intrpt_strm().value_or(kInStrm);
        if (auto pk = op_pk_get(strm)) (void)op_pk_destroy(*pk);
    }
}

bool Eigrp::import_table() const {
    return type_ == IntrptType::Remote && mm_->cfg.export_import == "Import" &&
           code_ == ip::kCodeRoutingWakeImport;
}

bool Eigrp::ip_notif() const {
    return type_ == IntrptType::Remote && mm_->cfg.export_import != "Import" &&
           code_ == ip::kCodeRoutingWakeOperate;
}

void Eigrp::notification_log_init() {
    ModuleMemory& mm = *mm_;
    // The four handles of spec 18.1, plus the fifth the AS-mismatch writer creates for itself.
    mm.attr_log = op_prg_log_handle_create(0, "EIGRP", "Attribute Settings", mm.cfg.conf_log_limit)
                      .value_or(ProcessorModule::LogHandle{});
    mm.conf_log = op_prg_log_handle_create(0, "EIGRP", "Neighbor Modules", mm.cfg.conf_log_limit)
                      .value_or(ProcessorModule::LogHandle{});
    // 19.31: each limit is read from its own attribute here, unlike the reference, where the
    // results and low-level reads take the configuration limit's value.
    mm.results_log = op_prg_log_handle_create(0, "EIGRP", "Performance", mm.cfg.results_log_limit)
                         .value_or(ProcessorModule::LogHandle{});
    mm.import_log = op_prg_log_handle_create(0, "EIGRP", "Routing Table", mm.cfg.conf_log_limit)
                        .value_or(ProcessorModule::LogHandle{});
    mm.own_log = op_prg_log_handle_create(0, "EIGRP", "Interface/AS Mismatch", mm.cfg.protocol_log_limit)
                     .value_or(ProcessorModule::LogHandle{});
}

void Eigrp::stats_register() {
    ModuleMemory& mm = *mm_;
    mm.sent_bits = op_stat_reg(stat_name::sent_bits, kStatIndexNone, OPC_STAT_LOCAL).value_or(Stathandle{});
    mm.sent_pkts = op_stat_reg(stat_name::sent_pkts, kStatIndexNone, OPC_STAT_LOCAL).value_or(Stathandle{});
    mm.rcvd_bits = op_stat_reg(stat_name::rcvd_bits, kStatIndexNone, OPC_STAT_LOCAL).value_or(Stathandle{});
    mm.rcvd_pkts = op_stat_reg(stat_name::rcvd_pkts, kStatIndexNone, OPC_STAT_LOCAL).value_or(Stathandle{});
    mm.g_sent_bits = op_stat_reg(stat_name::sent_bits, kStatIndexNone, OPC_STAT_GLOBAL).value_or(Stathandle{});
    mm.g_rcvd_bits = op_stat_reg(stat_name::rcvd_bits, kStatIndexNone, OPC_STAT_GLOBAL).value_or(Stathandle{});
    // The convergence statistics of spec 17.3, through the shared package the reference registers
    // them with -- `oms_routing_convergence_register`, which this tree has had since the OSPF wave
    // and which this module said it did not (finding R1). The package registers and owns the two
    // LOCAL series and is the only thing that writes them.
    netlab::ip::convergence_register(mm.convergence, netlab::ip::convergence_tau(),
                                     stat_name::router_conv_duration, stat_name::router_conv_activity);
    mm.conv_duration = mm.convergence.duration;
    mm.conv_activity = mm.convergence.activity;
    mm.net_conv_duration =
        op_stat_reg(stat_name::network_conv_duration, kStatIndexNone, OPC_STAT_GLOBAL).value_or(Stathandle{});
    mm.net_conv_activity =
        op_stat_reg(stat_name::network_conv_activity, kStatIndexNone, OPC_STAT_GLOBAL).value_or(Stathandle{});
}

void Eigrp::as_stats_register(AsParams& as) {
    const auto index = static_cast<int>(as.index);
    as.sent_bits = op_stat_reg(stat_name::as_sent_bits, index, OPC_STAT_LOCAL).value_or(Stathandle{});
    as.sent_pkts = op_stat_reg(stat_name::as_sent_pkts, index, OPC_STAT_LOCAL).value_or(Stathandle{});
    as.rcvd_bits = op_stat_reg(stat_name::as_rcvd_bits, index, OPC_STAT_LOCAL).value_or(Stathandle{});
    as.rcvd_pkts = op_stat_reg(stat_name::as_rcvd_pkts, index, OPC_STAT_LOCAL).value_or(Stathandle{});
    as.table_size = op_stat_reg(stat_name::as_table_size, index, OPC_STAT_LOCAL).value_or(Stathandle{});
}

void Eigrp::ip_notif_process() {
    ModuleMemory& mm = *mm_;
    // spec 3.2 step 1: discover the node's IP process and take its shared module data. More than
    // one IP process in the node ends the simulation with an error and a log entry; zero means
    // the node is a host and EIGRP does nothing.
    const auto ip_handles =
        oms::oms_pr_process_discover(mm.node, "ip", {{"protocol", AttrValue{std::string("ip")}}});
    mm.api = ip::RouteApi::attach(mm.node);
    mm.gateway_status = mm.api.attached() && mm.api.is_gateway();
    notification_log_init();
    if (ip_handles && ip_handles->size() > 1) {
        if (mm.conf_log) {
            (void)op_prg_log_entry_write(
                *mm.conf_log, std::format("{} contains {} IP processes; EIGRP needs exactly one.",
                                          mm.node_name, ip_handles->size()));
        }
        (void)op_sim_end(std::format("{}: more than one IP process in the node", mm.node_name));
        return;
    }
    // The entries the start-time sampling produced before the handles existed.
    for (const auto& [kind, text] : mm.deferred_log) {
        const std::optional<ProcessorModule::LogHandle>* h =
            handle_of(kind) == LogHandleKind::AttrSetting ? &mm.attr_log : &mm.conf_log;
        if (h->has_value()) (void)op_prg_log_entry_write(**h, text);
    }
    mm.deferred_log.clear();
    mm.debug_mode = op_sim_debug();
    stats_register();
    sv_init_complete();
}

void Eigrp::sv_init_complete() {
    ModuleMemory& mm = *mm_;
    // IP's interface table, converted once into what the engine needs (spec 1, 5.4).
    if (mm.api.attached()) {
        const ip::IfaceTable& t = mm.api.interfaces();
        for (std::size_t i = 0; i < t.size(); ++i) {
            const ip::Iface& f = t.at(static_cast<std::int32_t>(i));
            IfaceInit g;
            g.index = static_cast<std::int32_t>(i);
            g.name = f.name;
            g.addr = f.primary.addr;
            g.prefix = f.primary.prefix;
            g.mtu = f.mtu;
            g.link_bandwidth = f.link_bandwidth;
            g.load_bps = f.load_bps;
            g.reliability = f.reliability;
            g.loopback = f.is_loopback();
            g.link_up = f.link_up && f.status != ip::IfaceStatus::Shutdown;
            g.runs_eigrp = (f.routing_protocols & ip::rte_proto_bit::eigrp) != 0;
            for (const ip::AddressRange& r : f.secondary) g.secondary.push_back(r.prefix);
            mm.ifaces.push_back(g);
        }
    }
    if (!mm.gateway_status) return;  // a host runs no EIGRP at all (spec 3.2 step 1)

    // Join the all-EIGRP-routers group on every interface that runs EIGRP. IP delivers a
    // multicast datagram upward only on an interface that registered the group, the way the real
    // model does it (ip_rte_default_mcast_addr_register registers 224.0.0.1 on every
    // multicast-enabled interface, and a routing protocol registers its own group); without this
    // a Hello addressed to 224.0.0.10 is refused by the receiver's IP as unroutable.
    if (mm.api.attached()) {
        const Ipv4Address all_eigrp_routers{kAllEigrpRoutersValue};
        for (const IfaceInit& g : mm.ifaces) {
            if (!g.runs_eigrp || g.loopback) continue;
            mm.api.multicast_join(g.index, all_eigrp_routers);
        }
    }

    for (std::size_t k = 0; k < mm.cfg.processes.size(); ++k) {
        auto as = std::make_unique<AsParams>();
        as->cfg = mm.cfg.processes[k];
        as->index = k;
        as->module = &mm;
        as->collect_table_size = true;
        // `Router ID`: "Auto Assigned" takes IP's router id, which is the first interface address.
        if (as->cfg.router_id_text != "Auto Assigned") {
            if (auto a = Ipv4Address::parse(as->cfg.router_id_text)) as->cfg.router_id = *a;
        } else if (!mm.ifaces.empty()) {
            as->cfg.router_id = mm.ifaces.front().addr;
        }
        as->cfg.k = reduce_mod_256(as->cfg.k);
        mm.auto_summary_status = as->cfg.auto_summary;  // 19.12: the last AS read wins
        as_stats_register(*as);
        mm.ases.push_back(std::move(as));
    }
    // The route table is registered with IP once per AS, so internal and external EIGRP are
    // separate owners in the FIB and two ASes do not take each other's routes (spec 20.3).
    for (const auto& as : mm.ases) {
        std::vector<ip::RouteProto> sources;
        if (as->cfg.redist.enabled) {
            for (const RedistSource& s : as->cfg.redist.sources) {
                if (!s.enabled) continue;
                if (s.protocol == "rip") sources.push_back(ip::RouteProto::Rip);
                if (s.protocol == "ospf") sources.push_back(ip::RouteProto::Ospf);
                if (s.protocol == "bgp") sources.push_back(ip::RouteProto::Bgp);
                if (s.protocol == "isis") sources.push_back(ip::RouteProto::Isis);
                if (s.protocol == "igrp") sources.push_back(ip::RouteProto::Igrp);
                if (s.protocol == "static") sources.push_back(ip::RouteProto::Static);
                if (s.protocol == "connected") sources.push_back(ip::RouteProto::DirectlyConnected);
            }
            std::sort(sources.begin(), sources.end());
            sources.erase(std::unique(sources.begin(), sources.end()), sources.end());
        }
        if (mm.api.attached()) {
            (void)mm.api.register_routing_process(ip::RouteProto::Eigrp, as->cfg.effective_as(), sources);
            (void)mm.api.register_routing_process(ip::RouteProto::ExternalEigrp, as->cfg.effective_as(), {});
        }
    }
    // Simulation efficiency (spec 3.2 step 9, 16.3): with it enabled EIGRP goes silent at the
    // stop time, which is forced up to the latest start time plus 125 s.
    if (mm.cfg.sim_efficiency == SimEffMode::Enabled) {
        double stop = mm.cfg.stop_time;
        if (stop < mm.latest_start_time + kStopTimeMinMargin) {
            stop = mm.latest_start_time + kStopTimeMinMargin;
            if (mm.attr_log) {
                (void)op_prg_log_entry_write(
                    *mm.attr_log,
                    std::format("The configured EIGRP stop time was earlier than the latest start time "
                                "plus {} s and has been moved to {} s.",
                                kStopTimeMinMargin, stop));
            }
        }
        mm.stop_time = SimTime::from_seconds(stop);
        if (mm.results_log && mm.once_written.insert(LogKind::SimEff).second) {
            (void)op_prg_log_entry_write(
                *mm.results_log,
                std::format("EIGRP will be silent after {} s; see the EIGRP Sim Efficiency and EIGRP "
                            "Stop Time simulation attributes.",
                            stop));
        }
        (void)op_intrpt_schedule_self(*mm.stop_time, kShutdown);
    }
    // The children, created in array order, each invoked once with no argument memory (spec 3.2
    // step 7). The child builds its own tables on that first invocation, because the engine's
    // host is the child.
    (void)op_pro_modmem_install(&mm);
    for (const auto& as : mm.ases) {
        auto h = op_pro_create(kModelAs, as.get());
        if (!h) continue;
        (void)op_pro_tag_set(*h, std::format("AS Number: {}", as->cfg.effective_as()));
        mm.children.push_back(*h);
        (void)op_pro_invoke(*h, nullptr);
    }
    // Link and node failure/recovery events (spec 3.4, 20.3).
    if (mm.api.attached()) mm.api.subscribe_events(mm.module);
    (void)op_intrpt_enable(OPC_INTRPT_FAIL, kStatIndexNone);
    (void)op_intrpt_enable(OPC_INTRPT_RECOVER, kStatIndexNone);
}

void Eigrp::wait_exit() {
    type_ = op_intrpt_type().value_or(IntrptType::Invalid);
    code_ = op_intrpt_code().value_or(0);
}

bool Eigrp::is_shutdown() const { return type_ == IntrptType::Self && code_ == kShutdown; }
bool Eigrp::pkt_rcvd() const { return type_ == IntrptType::Stream; }
bool Eigrp::fail_rec() const {
    if (type_ == IntrptType::Fail || type_ == IntrptType::Recover) return true;
    // Our IP reports an interface or node event as a forced remote interrupt carrying one of the
    // observer codes -9001..-9004 (ip spec 12.4, eigrp spec 20.3).
    return type_ == IntrptType::Remote && ip::is_observer_code(code_);
}

void Eigrp::intrpt_disable() {
    // Only fail and recover are disabled: stream interrupts stay enabled on purpose, so packets
    // still in flight are received and destroyed rather than held by the kernel (spec 3.5).
    mm_->shutdown = true;
    (void)op_intrpt_disable(OPC_INTRPT_FAIL, kStatIndexNone);
    (void)op_intrpt_disable(OPC_INTRPT_RECOVER, kStatIndexNone);
}

void Eigrp::shutdown_exit() {
    if (op_intrpt_type().value_or(IntrptType::Invalid) != IntrptType::Stream) return;
    const int strm = op_intrpt_strm().value_or(kInStrm);
    if (auto pk = op_pk_get(strm)) (void)op_pk_destroy(*pk);
}

void Eigrp::pkt_to_as_process_forward() {
    ModuleMemory& mm = *mm_;
    const int strm = op_intrpt_strm().value_or(kInStrm);
    auto pk = op_pk_get(strm);
    if (!pk) return;
    const packet::Ici* ici = op_intrpt_ici().value_or(nullptr);
    const auto as_number = static_cast<std::int32_t>(op_pk_nfd_get_int32(*pk, kFieldAs).value_or(kInvalidAs));
    const auto bits = op_pk_total_size_get(*pk).value_or(0);
    ++mm.packets_received;
    // The node-level and global receive statistics are written for EVERY EIGRP packet, including
    // one that is about to be discarded (spec 3.3).
    (void)op_stat_write(mm.rcvd_bits, static_cast<double>(bits));
    (void)op_stat_write(mm.rcvd_bits, 0.0);
    (void)op_stat_write(mm.rcvd_pkts, 1.0);
    (void)op_stat_write(mm.rcvd_pkts, 0.0);
    (void)op_stat_write(mm.g_rcvd_bits, static_cast<double>(bits));
    (void)op_stat_write(mm.g_rcvd_bits, 0.0);

    std::size_t index = mm.ases.size();
    for (std::size_t k = 0; k < mm.ases.size(); ++k) {
        if (mm.ases[k]->cfg.effective_as() == as_number) index = k;
    }
    if (index == mm.ases.size()) {
        ++mm.packets_from_unsupported_as;
        (void)op_pk_destroy(*pk);
        if (mm.attr_log) {
            (void)op_prg_log_entry_write(
                *mm.attr_log,
                std::format("An EIGRP packet for AS {} arrived at {}, which does not run that AS.",
                            as_number, mm.node_name));
        }
        return;
    }
    Event ev;
    ev.pkt = &*pk;
    ev.ici = ici;
    ev.ev_type = EventType::MsgRcvd;
    (void)op_pro_invoke(mm.children[index], &ev);
    if (pk->valid()) (void)op_pk_destroy(*pk);
}

void Eigrp::fail_rec_intrpt_process() {
    ModuleMemory& mm = *mm_;
    Event ev;
    if (type_ == IntrptType::Remote) {
        const ip::FailRecEvent& e = mm.api.last_event();
        switch (code_) {
            case ip::kCodeLinkFail:
                ev.ev_type = EventType::LinkFail;
                ev.intf_index = e.iface_index;
                break;
            case ip::kCodeLinkRecover:
                ev.ev_type = EventType::LinkRec;
                ev.intf_index = e.iface_index;
                break;
            case ip::kCodeNodeFail: ev.ev_type = EventType::NodeFail; break;
            case ip::kCodeNodeRecover: ev.ev_type = EventType::NodeRec; break;
            default: return;
        }
    } else {
        // spec 3.4: the interrupt is delivered network wide, so the source object decides. Our
        // topology has no link objects -- a link event reaches us through IP's observer codes
        // above (spec 20.3) -- so the only object we act on is our own node; anything else is
        // ignored, which is the reference's `else` arm.
        const ObjId source = op_intrpt_source().value_or(kInvalidObjId);
        if (source != mm.node) return;
        ev.ev_type = type_ == IntrptType::Fail ? EventType::NodeFail : EventType::NodeRec;
    }
    for (const ProHandle& h : mm.children) (void)op_pro_invoke(h, &ev);
}

// ================================ eigrp_as: one per AS ===========================================

const FsmDef& EigrpAs::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = std::string(kModelAs);
        d.initial = "INIT";
        d.states = {
            {"INIT", false, "init_enter", "init_exit", "waits for the AS start time"},
            {"WAIT", false, "", "wait_exit", "the operational state"},
        };
        // spec 4: INIT has three conditions and no default; WAIT has eleven and returns to
        // itself. The two optional timers of 19.10 and 19.22 are appended before the default.
        d.transitions = {
            {"INIT", "WAIT", "EIGRP_START", "first_hello_send", "tr_start"},
            {"INIT", "INIT", "PKT_RCVD", "", "tr_init_pkt"},
            {"INIT", "INIT", "EXT_ROUTE", "as_redistribute", "tr_init_ext"},
            {"WAIT", "WAIT", "EXT_ROUTE", "as_redistribute", "tr_ext_route"},
            {"WAIT", "WAIT", "NODE_FAIL", "down_node_process", "tr_node_fail"},
            {"WAIT", "WAIT", "NODE_REC", "node_recover", "tr_node_rec"},
            {"WAIT", "WAIT", "LINK_FAIL_REC", "link_fail_rec", "tr_link"},
            {"WAIT", "WAIT", "REPLY_RECEIVED", "reply_process", "tr_reply"},
            {"WAIT", "WAIT", "QUERY_RECEIVED", "query_process", "tr_query"},
            {"WAIT", "WAIT", "HELLO_RECEIVED", "hello_process", "tr_hello_rcvd"},
            {"WAIT", "WAIT", "SEND_HELLO", "hello_send", "tr_hello_send"},
            {"WAIT", "WAIT", "HOLD_TIMEOUT", "neighbor_down_process", "tr_hold"},
            {"WAIT", "WAIT", "UPDATE_RECEIVED", "update_process", "tr_update"},
            {"WAIT", "WAIT", "SIA_TIMEOUT", "sia_timeout", "tr_sia"},
            {"WAIT", "WAIT", "RTP_TIMEOUT", "rtp_timeout", "tr_rtp"},
            {"WAIT", "WAIT", "default", "", "tr_default"},
        };
        // Our own state, in our own names and types -- the convention is in
        // sim/docs/model-authoring.md: this field describes what the class actually holds,
        // never a transliteration of the reference's declarations.
        d.state_vars = {"ModuleMemory* mm_",
                        "AsParams* as_",
                        "std::unique_ptr<AsEngine> eng_",
                        "bool perform_init_",
                        "process::InvokeMode mode_",
                        "process::IntrptType type_",
                        "int code_",
                        "EventType ev_type_",
                        "std::int32_t ev_intf_",
                        "bool have_event_",
                        "RxPrepared rx_",
                        "std::optional<packet::Ici> req_ici_",
                        "std::map<std::uint64_t, process::Evhandle> timers_",
                        "std::uint64_t next_timer_id_"};
        d.doc = "One EIGRP autonomous system: the interface table, the topology table and DUAL.";
        return d;
    }();
    return def;
}

void EigrpAs::bind(Binder& b) {
    b.exec("init_enter", &EigrpAs::init_enter);
    b.exec("init_exit", &EigrpAs::init_exit);
    b.exec("first_hello_send", &EigrpAs::first_hello_send);
    b.exec("as_redistribute", &EigrpAs::as_redistribute);
    b.exec("wait_exit", &EigrpAs::wait_exit);
    b.exec("down_node_process", &EigrpAs::down_node_process);
    b.exec("node_recover", &EigrpAs::node_recover);
    b.exec("link_fail_rec", &EigrpAs::link_fail_rec_action);
    b.exec("reply_process", &EigrpAs::reply_process);
    b.exec("query_process", &EigrpAs::query_process);
    b.exec("hello_process", &EigrpAs::hello_process);
    b.exec("hello_send", &EigrpAs::hello_send_action);
    b.exec("neighbor_down_process", &EigrpAs::neighbor_down_process);
    b.exec("update_process", &EigrpAs::update_process);
    b.exec("sia_timeout", &EigrpAs::sia_timeout_action);
    b.exec("rtp_timeout", &EigrpAs::rtp_timeout_action);
    b.cond("EIGRP_START", &EigrpAs::eigrp_start);
    b.cond("PKT_RCVD", &EigrpAs::init_pkt_rcvd);
    b.cond("EXT_ROUTE", &EigrpAs::ext_route);
    b.cond("NODE_FAIL", &EigrpAs::node_fail);
    b.cond("NODE_REC", &EigrpAs::node_rec);
    b.cond("LINK_FAIL_REC", &EigrpAs::link_fail_rec_cond);
    b.cond("REPLY_RECEIVED", &EigrpAs::reply_received);
    b.cond("QUERY_RECEIVED", &EigrpAs::query_received);
    b.cond("HELLO_RECEIVED", &EigrpAs::hello_received);
    b.cond("SEND_HELLO", &EigrpAs::send_hello);
    b.cond("HOLD_TIMEOUT", &EigrpAs::hold_timeout);
    b.cond("UPDATE_RECEIVED", &EigrpAs::update_received);
    b.cond("SIA_TIMEOUT", &EigrpAs::sia_timeout_cond);
    b.cond("RTP_TIMEOUT", &EigrpAs::rtp_timeout_cond);
}

void EigrpAs::build_engine() {
    eng_ = std::make_unique<AsEngine>(as_->cfg, mm_->cfg.deviations, *this);
    eng_->set_metric_table(&mm_->metric_table);
    eng_->set_stop_time(mm_->stop_time);
    eng_->set_module_auto_summary(&mm_->auto_summary_status);
    std::vector<std::pair<ConfigLog, AttrKind>> log;
    eng_->interfaces_init(mm_->ifaces, mm_->cfg.interfaces, log);
    eng_->tables_conn_ntwrk_init();
    eng_->manual_summary_addr_tables_add();
    eng_->passive_ifaces_read(log);
    eng_->auto_summary_init_start();
    eng_->summary_init_complete();
    for (const auto& [kind, attr] : log) {
        if (!mm_->attr_log) continue;
        (void)op_prg_log_entry_write(
            *mm_->attr_log, std::format("EIGRP AS {}: {} ({}).", as_->cfg.effective_as(), to_string(kind),
                                        to_string(attr)));
    }
}

void EigrpAs::init_enter() {
    if (!perform_init_) return;
    mm_ = static_cast<ModuleMemory*>(op_pro_modmem_access().value_or(nullptr));
    as_ = static_cast<AsParams*>(op_pro_parmem_access().value_or(nullptr));
    if (mm_ == nullptr || as_ == nullptr) return;
    // The one request ICI, created here and reused for every packet (spec 15.1).
    if (auto ici = op_ici_create(ip::fmt_name::encap_req_v4)) {
        (void)op_ici_attr_set_int32(*ici, "connection_class", kConnectionClass1);
        req_ici_ = std::move(*ici);
    }
    build_engine();
    const double jitter = op_dist_uniform(kStartTimeJitter).value_or(0.0);
    const SimTime at = op_sim_time().value_or(SimTime{}) + SimTime::from_seconds(as_->cfg.start_time + jitter);
    (void)op_intrpt_schedule_self(at, kStart);
}

void EigrpAs::init_exit() {
    perform_init_ = false;
    type_ = op_intrpt_type().value_or(IntrptType::Invalid);
    code_ = op_intrpt_code().value_or(0);
    (void)op_pro_invoker(self(), &mode_);
    have_event_ = false;
    if (mode_ != kParentInvoked) return;
    auto* ev = static_cast<Event*>(op_pro_argmem_access().value_or(nullptr));
    if (ev == nullptr) return;
    have_event_ = true;
    ev_type_ = ev->ev_type;
    ev_intf_ = ev->intf_index;
    // Anything arriving before this AS has started is dropped (spec 4).
    if (ev->pkt != nullptr && ev->pkt->valid()) (void)op_pk_destroy(*ev->pkt);
}

bool EigrpAs::eigrp_start() const {
    if (mode_ == kOwnInterrupt && type_ == IntrptType::Self && code_ == kStart) return true;
    // A node that failed before its start time and recovers afterwards starts from the recovery
    // interrupt instead of from the (never delivered) start interrupt (spec 13.2).
    const bool recover = type_ == IntrptType::Recover ||
                         (type_ == IntrptType::Remote && code_ == ip::kCodeNodeRecover) ||
                         (have_event_ && ev_type_ == EventType::NodeRec);
    return recover && op_sim_time().value_or(SimTime{}) > SimTime::from_seconds(as_->cfg.start_time);
}

bool EigrpAs::init_pkt_rcvd() const {
    return mode_ == kParentInvoked && type_ != IntrptType::Recover;
}

bool EigrpAs::ext_route() const {
    return mode_ == kOwnInterrupt && type_ == IntrptType::Process && code_ == kCodeRedistribute;
}

void EigrpAs::first_hello_send() {
    if (eng_ == nullptr) return;
    eng_->first_hello_send();
}

// ---- the common receive path (spec 4.1) ----------------------------------------------------------

RxMessage EigrpAs::read_message(packet::Packet& pk, const packet::Ici* ici) const {
    RxMessage rx;
    rx.opcode = static_cast<Opcode>(op_pk_nfd_get_int32(pk, kFieldOpcode).value_or(0));
    rx.total_bits = op_pk_total_size_get(pk).value_or(0);
    if (ici != nullptr) {
        if (auto v = ici->get_int("src_addr")) {
            rx.src_addr = Ipv4Address{static_cast<std::uint32_t>(*v)};
        }
        if (auto v = ici->get_int("interface_received")) {
            rx.iface_received = Ipv4Address{static_cast<std::uint32_t>(*v)};
        }
        IfaceSample s;
        if (auto v = ici->get_double("iface_speed")) s.iface_speed = *v;
        if (auto v = ici->get_double("iface_load")) s.iface_load = *v;
        if (auto v = ici->get_double("iface_reliability")) s.iface_reliability = *v;
        if (auto v = ici->get_int("iface_mtu")) s.iface_mtu = static_cast<double>(*v);
        s.valid = true;
        rx.sample = s;
    }
    if (auto v = op_pk_nfd_get(pk, kFieldHeader)) {
        if (const auto* b = std::get_if<packet::Bytes>(&*v); b != nullptr && !b->empty()) {
            decode_header(*b, rx.sequence, rx.ack);
        }
    }
    if (auto v = op_pk_nfd_get(pk, kFieldParametersTlv)) {
        if (const auto* b = std::get_if<packet::Bytes>(&*v); b != nullptr && !b->empty()) {
            rx.params = decode_parameters(*b);
        }
    }
    if (auto v = op_pk_nfd_get(pk, kFieldRouteTlvs)) {
        if (const auto* b = std::get_if<packet::Bytes>(&*v); b != nullptr && !b->empty()) {
            if (auto tlvs = decode_tlvs(*b)) rx.tlvs = std::move(*tlvs);
        }
    }
    return rx;
}

void EigrpAs::wait_exit() {
    type_ = op_intrpt_type().value_or(IntrptType::Invalid);
    code_ = op_intrpt_code().value_or(0);
    (void)op_pro_invoker(self(), &mode_);
    rx_ = RxPrepared{};
    have_event_ = false;
    if (mode_ != kParentInvoked) return;
    auto* ev = static_cast<Event*>(op_pro_argmem_access().value_or(nullptr));
    if (ev == nullptr) return;
    have_event_ = true;
    ev_type_ = ev->ev_type;
    ev_intf_ = ev->intf_index;
    if (ev->pkt == nullptr || !ev->pkt->valid() || eng_ == nullptr) return;
    RxMessage rx = read_message(*ev->pkt, ev->ici);
    // The packet is destroyed here, as the reference destroys it before dispatching an
    // Update/Query/Reply; its TLV list has already been read out.
    (void)op_pk_destroy(*ev->pkt);
    rx_ = eng_->prepare_receive(std::move(rx));
}

bool EigrpAs::node_fail() const { return mode_ == kParentInvoked && ev_type_ == EventType::NodeFail; }
bool EigrpAs::node_rec() const { return mode_ == kParentInvoked && ev_type_ == EventType::NodeRec; }
bool EigrpAs::link_fail_rec_cond() const {
    return mode_ == kParentInvoked && have_event_ &&
           (ev_type_ == EventType::LinkFail || ev_type_ == EventType::LinkRec);
}
bool EigrpAs::reply_received() const {
    return mode_ == kParentInvoked && have_event_ && ev_type_ == EventType::MsgRcvd &&
           rx_.opcode == Opcode::Reply && rx_.have_neighbour;
}
bool EigrpAs::query_received() const {
    return mode_ == kParentInvoked && have_event_ && ev_type_ == EventType::MsgRcvd &&
           rx_.opcode == Opcode::Query && rx_.have_neighbour;
}
bool EigrpAs::hello_received() const {
    // No neighbour test: a Hello is what creates the neighbour (spec 4.2).
    return mode_ == kParentInvoked && have_event_ && ev_type_ == EventType::MsgRcvd &&
           rx_.opcode == Opcode::Hello;
}
bool EigrpAs::send_hello() const {
    return mode_ == kOwnInterrupt && type_ == IntrptType::Self && eng_ != nullptr &&
           eng_->is_hello_code(code_);
}
bool EigrpAs::hold_timeout() const {
    return mode_ == kOwnInterrupt && type_ == IntrptType::Self && eng_ != nullptr &&
           eng_->is_hold_code(code_);
}
bool EigrpAs::update_received() const {
    return mode_ == kParentInvoked && have_event_ && ev_type_ == EventType::MsgRcvd &&
           rx_.opcode == Opcode::Update && rx_.have_neighbour;
}
bool EigrpAs::sia_timeout_cond() const {
    return mode_ == kOwnInterrupt && type_ == IntrptType::Self && AsEngine::is_sia_code(code_);
}
bool EigrpAs::rtp_timeout_cond() const {
    return mode_ == kOwnInterrupt && type_ == IntrptType::Self && AsEngine::is_rtp_code(code_);
}

void EigrpAs::down_node_process() {
    if (eng_ != nullptr) eng_->down_node_process();
}
void EigrpAs::node_recover() {
    if (eng_ != nullptr) eng_->node_recover(mm_->ifaces);
}
void EigrpAs::link_fail_rec_action() {
    if (eng_ != nullptr) eng_->link_fail_rec(ev_type_, ev_intf_);
}
void EigrpAs::reply_process() {
    if (eng_ != nullptr) eng_->reply_process(std::move(rx_.tlvs), rx_.intf_index);
}
void EigrpAs::query_process() {
    if (eng_ != nullptr) eng_->query_process(std::move(rx_.tlvs), rx_.intf_index, rx_.src_addr, rx_.neighbour_index);
}
void EigrpAs::hello_process() {
    if (eng_ == nullptr || !rx_.params.has_value()) return;
    eng_->hello_process(rx_.src_addr, rx_.intf_index, *rx_.params);
}
void EigrpAs::hello_send_action() {
    if (eng_ != nullptr) eng_->hello_send(static_cast<std::int32_t>(code_), true);
}
void EigrpAs::neighbor_down_process() {
    if (eng_ != nullptr) eng_->neighbor_down_process(code_);
}
void EigrpAs::update_process() {
    if (eng_ != nullptr) eng_->update_process(std::move(rx_.tlvs), rx_.intf_index, rx_.neighbour_index);
}
void EigrpAs::sia_timeout_action() {
    if (eng_ != nullptr) eng_->sia_timeout(code_);
}
void EigrpAs::rtp_timeout_action() {
    if (eng_ != nullptr) eng_->rtp_retransmit(code_);
}

void EigrpAs::as_redistribute() {
    if (eng_ == nullptr) return;
    ip::RedistInfo* info = ip::RouteApi::redist_info_of_current_interrupt();
    if (info == nullptr) return;
    const ip::RouteEntry entry = info->rte_table_entry;
    const ip::RedistAction action = info->redist_type;
    ip::Fib::redist_info_destroy(info);
    RedistRoute r;
    switch (action) {
        case ip::RedistAction::Add: r.action = RedistAction::Add; break;
        case ip::RedistAction::Withdraw: r.action = RedistAction::Withdraw; break;
        case ip::RedistAction::Update: r.action = RedistAction::Update; break;
        case ip::RedistAction::UpdateDirect: r.action = RedistAction::Update; break;
    }
    r.prefix = entry.prefix;
    switch (entry.proto) {
        case ip::RouteProto::Rip:
            r.source_protocol = "rip";
            r.ext_prot_id = ExtProtocolId::Rip;
            break;
        case ip::RouteProto::Ospf:
            r.source_protocol = "ospf";
            r.ext_prot_id = ExtProtocolId::Ospf;
            break;
        case ip::RouteProto::Bgp:
        case ip::RouteProto::Ibgp:
            r.source_protocol = "bgp";
            r.ext_prot_id = ExtProtocolId::Bgp;
            break;
        case ip::RouteProto::Isis:
            r.source_protocol = "isis";
            r.ext_prot_id = ExtProtocolId::IsIs;
            break;
        case ip::RouteProto::Igrp:
            r.source_protocol = "igrp";
            r.ext_prot_id = ExtProtocolId::Igrp;
            break;
        case ip::RouteProto::Static:
            r.source_protocol = "static";
            r.ext_prot_id = ExtProtocolId::StaticRoute;
            // The redistribution API fills all five components with 256 for a static route
            // (spec 12.4).
            r.configured = MetricComponents{kStaticRedistMetric, kStaticRedistMetric, kStaticRedistMetric,
                                            kStaticRedistMetric, kStaticRedistMetric};
            r.have_configured = true;
            break;
        case ip::RouteProto::DirectlyConnected:
        case ip::RouteProto::Local:
            r.source_protocol = "connected";
            r.ext_prot_id = ExtProtocolId::ConnLink;
            break;
        default: return;  // EIGRP does not redistribute from itself
    }
    r.orig_router = as_->cfg.router_id;
    if (!entry.hops.empty()) {
        r.out_iface = entry.hops.front().port.iface;
        r.ext_prot_metric = entry.hops.front().metric;
    }
    eng_->redistribute(r);
}

// ---- AsHost -------------------------------------------------------------------------------------

SimTime EigrpAs::now() const { return op_sim_time().value_or(SimTime{}); }

double EigrpAs::uniform(double limit) { return op_dist_uniform(limit).value_or(0.0); }

void EigrpAs::fib(const FibRequest& r) {
    if (mm_ == nullptr || !mm_->api.attached()) return;
    const ip::RouteProto proto = r.external ? ip::RouteProto::ExternalEigrp : ip::RouteProto::Eigrp;
    const std::int64_t source = as_->cfg.effective_as();
    switch (r.op) {
        case FibOp::Add:
        case FibOp::Update: {
            ip::RouteSpec s;
            s.prefix = r.prefix;
            s.next_hop = r.next_hop;
            s.out_iface = r.null0 ? ip::kIfaceNull0 : r.out_iface;
            s.metric = r.metric;
            s.proto = proto;
            s.source_id = source;
            s.admin_distance = r.admin;
            s.indirect_next_hop = r.null0;
            (void)mm_->api.install(s);
            break;
        }
        case FibOp::DeleteNextHop:
            (void)mm_->api.withdraw_next_hop(r.prefix, r.next_hop, proto, source);
            break;
        case FibOp::RouteDelete: (void)mm_->api.withdraw(r.prefix, proto, source); break;
    }
}

std::int32_t EigrpAs::port_of(Ipv4Address next_hop) const {
    if (mm_ == nullptr || !mm_->api.attached()) return -1;
    return mm_->api.interfaces().containing(next_hop);
}

void EigrpAs::send(const OutMessage& m) {
    if (mm_ == nullptr || !req_ici_.has_value()) return;
    auto pk = op_pk_create_fmt(kMessageFormat);
    if (!pk) return;
    (void)op_pk_nfd_set_int32(*pk, kFieldOpcode, static_cast<std::int32_t>(m.opcode));
    (void)op_pk_nfd_set_int32(*pk, kFieldAs, m.as);
    if (m.sequence != 0 || m.ack != 0) {
        (void)op_pk_nfd_set(*pk, kFieldHeader, packet::Value{encode_header(m.sequence, m.ack)});
    }
    if (m.params) {
        (void)op_pk_nfd_set(*pk, kFieldParametersTlv, packet::Value{encode_parameters(*m.params)});
    }
    if (!m.tlvs.empty()) {
        (void)op_pk_nfd_set(*pk, kFieldRouteTlvs, packet::Value{encode_tlvs(m.tlvs)});
    }
    // Our `packet` module's abstract own size replaces the field sum, so the whole message size
    // goes in here; in the reference the bulk size is added to the declared fields (spec 20.6).
    (void)op_pk_total_size_set(*pk, m.total_bits);

    (void)op_ici_attr_set_int64(*req_ici_, "dest_addr", static_cast<std::int64_t>(m.dest_addr.value()));
    if (m.multicast) {
        (void)op_ici_attr_set_int32(*req_ici_, "multicast_major_port", m.out_intf);
        (void)op_ici_attr_set_int32(*req_ici_, "out_intf_index", ip::kIfaceInvalid);
    } else {
        (void)op_ici_attr_set_int32(*req_ici_, "out_intf_index", m.out_intf);
        (void)op_ici_attr_set_int32(*req_ici_, "multicast_major_port", ip::kIfaceInvalid);
    }
    (void)op_ici_install(*req_ici_);
    const auto bits = op_pk_total_size_get(*pk).value_or(m.total_bits);
    // spec 14.5: the node-level and global sent statistics are written here; the AS-level ones
    // were written by the engine.
    (void)op_stat_write(mm_->sent_bits, static_cast<double>(bits));
    (void)op_stat_write(mm_->sent_bits, 0.0);
    (void)op_stat_write(mm_->sent_pkts, 1.0);
    (void)op_stat_write(mm_->sent_pkts, 0.0);
    (void)op_stat_write(mm_->g_sent_bits, static_cast<double>(bits));
    (void)op_stat_write(mm_->g_sent_bits, 0.0);
    ++mm_->packets_sent;
    // EIGRP hands the packet to IP synchronously, within the same event (spec 14.5).
    (void)op_pk_send_forced(std::move(*pk), kOutStrm);
    (void)op_ici_attr_set_int32(*req_ici_, "multicast_major_port", ip::kIfaceInvalid);
    (void)op_ici_attr_set_int32(*req_ici_, "out_intf_index", ip::kIfaceInvalid);
    (void)op_ici_install(std::nullopt);
}

Timer EigrpAs::schedule(SimTime at, int code) {
    // Prune the handles of events that have already run, so the map stays the size of the live
    // timer set (two per interface plus one per neighbour).
    const SimTime t = now();
    for (auto it = timers_.begin(); it != timers_.end();) {
        if (it->second.time < t && !op_ev_pending(it->second).value_or(false)) {
            it = timers_.erase(it);
        } else {
            ++it;
        }
    }
    auto h = op_intrpt_schedule_self(at, code);
    if (!h) return Timer{};
    const std::uint64_t id = ++next_timer_id_;
    timers_[id] = *h;
    return Timer{id, at, code};
}

void EigrpAs::cancel(const Timer& t) {
    const auto it = timers_.find(t.id);
    if (it == timers_.end()) return;
    (void)op_ev_cancel_if_pending(it->second);
    timers_.erase(it);
}

bool EigrpAs::pending(const Timer& t) const {
    const auto it = timers_.find(t.id);
    if (it == timers_.end()) return false;
    return op_ev_pending(it->second).value_or(false);
}

void EigrpAs::stat(AsStat s, double v) {
    if (as_ == nullptr) return;
    const Stathandle* h = nullptr;
    switch (s) {
        case AsStat::SentBits: h = &as_->sent_bits; break;
        case AsStat::SentPkts: h = &as_->sent_pkts; break;
        case AsStat::RcvdBits: h = &as_->rcvd_bits; break;
        case AsStat::RcvdPkts: h = &as_->rcvd_pkts; break;
        case AsStat::TableSize: h = &as_->table_size; break;
    }
    if (h == nullptr || !op_stat_valid(*h)) return;
    (void)op_stat_write(*h, v);
    // The traffic statistics are rates: a sample followed by a zero at the same time, which is
    // the reference's convention (spec 17).
    if (s != AsStat::TableSize) (void)op_stat_write(*h, 0.0);
}

bool EigrpAs::stat_collected(AsStat s) const {
    if (as_ == nullptr) return false;
    if (s == AsStat::TableSize) return as_->collect_table_size && op_stat_valid(as_->table_size);
    return true;
}

void EigrpAs::log(LogKind k, std::string text) {
    if (mm_ == nullptr) return;
    if (once_per_simulation(k) && !mm_->once_written.insert(k).second) return;
    const std::optional<ProcessorModule::LogHandle>* h = nullptr;
    switch (handle_of(k)) {
        case LogHandleKind::AttrSetting: h = &mm_->attr_log; break;
        case LogHandleKind::Conf: h = &mm_->conf_log; break;
        case LogHandleKind::Results: h = &mm_->results_log; break;
        case LogHandleKind::RouteImport: h = &mm_->import_log; break;
        case LogHandleKind::Own: h = &mm_->own_log; break;
        case LogHandleKind::None: break;
    }
    if (h != nullptr && h->has_value()) {
        (void)op_prg_log_entry_write(**h, text);
        return;
    }
    (void)op_sim_error(OPC_SIM_ERROR_WARNING, text, "");
}

void EigrpAs::convergence_event() {
    if (mm_ == nullptr) return;
    ++mm_->convergence_events;
    // spec 17.3: EIGRP only signals that its table is about to change, and the shared package
    // decides when a convergence interval starts and ends. `eigrp_as.pr.c:2047` and `:2132` pass
    // `op_sim_time()` -- EIGRP has no SPF whose scheduled time it could signal instead.
    //
    // The trigger writes NOTHING. Until 2026-12-18 this wrote a bare 1.0 into both Activity series
    // on every signal, with no matching 0 and no Duration at all, because the comment here said the
    // shared machinery did not exist -- it had existed since the OSPF wave, in another module. That
    // was finding R1.
    netlab::ip::convergence_trigger(mm_->convergence, op_sim_time().value_or(SimTime{}));
}

bool EigrpAs::trace_active(std::string_view label) const {
    if (mm_ != nullptr && !mm_->debug_mode) {
        // The four macro-gated labels also require op_sim_debug() and the module's debug flag
        // (spec 18.3); the directly tested ones do not.
        if (label == trace::base || label == trace::hello || label == trace::failure_recovery ||
            label == trace::msg) {
            return false;
        }
    }
    return trace_on(label);
}

void EigrpAs::trace(std::string_view label, std::string text) {
    (void)label;
    (void)op_prg_odb_print_minor(text);
}

void EigrpAs::internal_error(std::string text) {
    (void)op_sim_end(std::format("EIGRP internal error: {}", text));
}

// ---- registration ---------------------------------------------------------------------------------

void register_models(Network& net) {
    register_formats(net.formats());
    (void)net.models().add<Eigrp>(std::string(kModelRoot));
    (void)net.models().add<EigrpAs>(std::string(kModelAs));
}

}  // namespace netlab::eigrp
