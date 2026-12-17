// `ospf_v2`: the root process -- module data, the registry record, the global statistics, IP
// discovery, the per-process router array and the packet hand-over (spec-ospf.md sections 1, 3).
#include <utility>

#include "netlab/ip/formats.hpp"
#include "netlab/ospf/processes.hpp"

namespace netlab::ospf {

using namespace netlab::process;
using namespace netlab::process::kp;

namespace {

// The wake-up codes `ip_dispatch` uses (spec 17.3): 0 = operate, 1 = the table is imported.
constexpr int kWakeOperate = ip::kCodeRoutingWakeOperate;
constexpr int kWakeImport = ip::kCodeRoutingWakeImport;

Ipv4Address auto_router_id(const ip::IfaceTable& ifaces) {
    // IP derives the router id from the first loopback, else from the first addressed interface.
    const std::int32_t lb = ifaces.first_loopback();
    if (lb >= 0 && ifaces.valid(lb) && ifaces.at(lb).has_address) return ifaces.at(lb).primary.addr;
    for (const ip::Iface& f : ifaces.all()) {
        if (f.has_address && !f.is_loopback()) return f.primary.addr;
    }
    for (const ip::Iface& f : ifaces.all()) {
        if (f.has_address) return f.primary.addr;
    }
    return Ipv4Address{};
}

}  // namespace

const FsmDef& OspfRoot::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = std::string(kModelName);
        d.initial = "Init";
        d.states = {
            {"Init", false, "init_enter", "init_exit", "registers and waits for IP's wake-up"},
            {"Idle", false, "", "", "forwards packets to the right process child"},
            {"Import_rte_table", false, "import_enter", "", "the forwarding table is imported: OSPF is inert"},
        };
        d.transitions = {
            {"Init", "Import_rte_table", "IMPORT_TABLE", "", "tr_import"},
            {"Init", "Idle", "IP_NOTIFICATION", "notif_process", "tr_notif"},
            {"Init", "Init", "default", "", "tr_init_stay"},
            {"Idle", "Idle", "MESSAGE_RECEIVED", "forward", "tr_msg"},
            {"Idle", "Idle", "FAILURE_OR_RECOVERY", "fail_recover", "tr_fail"},
            {"Idle", "Idle", "SPF_CALC", "mpls_spf", "tr_spf"},
            {"Idle", "Idle", "default", "", "tr_idle_stay"},
            {"Import_rte_table", "Import_rte_table", "default", "", "tr_import_stay"},
        };
        // Our own state, in our own names and types -- the convention is in
        // sim/docs/model-authoring.md: this field describes what the class actually holds,
        // never a transliteration of the reference's declarations.
        d.state_vars = {"std::unique_ptr<OspfModuleData> data_",
                        "process::ObjId module_, node_",
                        "bool initialised_"};
        // Spec 12: the whole `OSPF Parameters` tree and the nine simulation attributes.
        // `apply_attribute_overrides` (src/config.cpp) reads them over `OspfSetup` in `Init`.
        d.attributes = attribute_defs();
        d.intrpts.begsim = true;
        // Spec 3: the root process has FAILURE_OR_RECOVERY arcs, so the module's failure and
        // recovery interrupts are enabled (the `Import_rte_table` state disables them again).
        d.intrpts.failure = FailMode::LocalOnly;
        d.intrpts.recovery = FailMode::LocalOnly;
        d.doc = "OSPF root process: one per node, owns the module data and every OSPF process.";
        return d;
    }();
    return def;
}

void OspfRoot::bind(Binder& b) {
    b.exec("init_enter", &OspfRoot::init_enter);
    b.exec("init_exit", &OspfRoot::init_exit);
    b.exec("import_enter", &OspfRoot::import_enter);
    b.exec("forward", &OspfRoot::forward_packet);
    b.exec("fail_recover", &OspfRoot::fail_recover);
    b.exec("mpls_spf", &OspfRoot::mpls_spf_calc);
    b.exec("notif_process", [this] {
        if (!initialised_) {
            initialised_ = true;
            discover_ip();
            build_routers();
        }
    });
    b.cond("IMPORT_TABLE", &OspfRoot::import_table);
    b.cond("IP_NOTIFICATION", &OspfRoot::ip_notification);
    b.cond("MESSAGE_RECEIVED", &OspfRoot::message_received);
    b.cond("FAILURE_OR_RECOVERY", &OspfRoot::failure_or_recovery);
    b.cond("SPF_CALC", &OspfRoot::spf_calc);
}

// ---- conditions (spec 3) ----------------------------------------------------------------------
bool OspfRoot::message_received() const {
    return op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Stream;
}

bool OspfRoot::failure_or_recovery() const {
    const IntrptType t = op_intrpt_type().value_or(IntrptType::Invalid);
    if (t == IntrptType::Fail || t == IntrptType::Recover) return true;
    // Our ip module reports a local link or node event as a forced remote interrupt with one of
    // the observer codes (spec 17.3 item 7).
    if (t != IntrptType::Remote) return false;
    const int code = op_intrpt_code().value_or(0);
    return code == ip::kCodeLinkFail || code == ip::kCodeLinkRecover ||
           code == ip::kCodeNodeFail || code == ip::kCodeNodeRecover;
}

bool OspfRoot::ip_notification() const {
    if (op_intrpt_type().value_or(IntrptType::Invalid) != IntrptType::Remote) return false;
    if (data_ != nullptr && data_->setup.import_rte_table) return false;
    return op_intrpt_code().value_or(-1) == kWakeOperate;
}

bool OspfRoot::import_table() const {
    if (op_intrpt_type().value_or(IntrptType::Invalid) != IntrptType::Remote) return false;
    if (data_ == nullptr || !data_->setup.import_rte_table) return false;
    return op_intrpt_code().value_or(-1) == kWakeImport;
}

bool OspfRoot::spf_calc() const {
    return op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Process &&
           op_intrpt_code().value_or(0) == kSpfCalcCode;
}

// ---- executives -------------------------------------------------------------------------------
void OspfRoot::init_enter() {
    if (op_intrpt_type().value_or(IntrptType::Invalid) != IntrptType::BeginSim) return;
    module_ = op_id_self().value_or(kInvalidObjId);
    node_ = op_id_parent(module_).value_or(kInvalidObjId);
    data_ = std::make_unique<OspfModuleData>();
    data_->module = module_;
    data_->node = node_;
    data_->node_name = op_ima_obj_hname_get(node_).value_or("router");
    if (std::optional<OspfSetup> s = ospf_setup_of(module_); s.has_value()) data_->setup = std::move(*s);
    // Spec 12: the attribute interface this model publishes is read over the setup, once, before
    // anything in it has been used. An attribute still at its declared default changes nothing.
    apply_attribute_overrides(module_, data_->setup);
    data_->journal.set_limit(LogSub::ModelConfigurationError, data_->setup.conf_log_limit);
    data_->journal.set_limit(LogSub::ModelConfigurationWarning, data_->setup.conf_log_limit);
    data_->journal.set_limit(LogSub::ProtocolError, data_->setup.protocol_log_limit);
    data_->journal.set_limit(LogSub::ProtocolWarning, data_->setup.protocol_log_limit);
    data_->journal.set_limit(LogSub::UnexpectedResults, data_->setup.results_log_limit);
    data_->journal.set_limit(LogSub::KpInvocationError, data_->setup.lowlevel_log_limit);
    data_->sim_efficiency = data_->setup.sim_efficiency;
    data_->stop_time = data_->setup.stop_time;
    data_->vendor_name = data_->setup.vendor_name;
    // Spec 12.2: `OSPF Parameters` must hold exactly one row, and `Processes` at least one.
    if (data_->setup.processes.empty()) {
        (void)op_sim_error(OPC_SIM_ERROR_ABORT, msg::too_many_parameters(), "");
        return;
    }
    (void)op_pro_modmem_install(data_.get());
    (void)oms::oms_pr_process_register(node_, module_, self(), "ospf");
    (void)oms::oms_pr_attr_set(self(), "protocol", AttrValue{std::string("ospf")});
    register_global_stats(data_->stats);
    // Spec 14.5: the routing-convergence object of this router, registered where the reference
    // model registers it -- in the root process's Init, once per node.
    convergence_register(*data_);
    if (data_->sim_efficiency) {
        (void)data_->journal.log(op_sim_time().value_or(SimTime{}), LogSub::ModelConfigurationWarning,
                                 "ospfnl_sim_eff_enabled", msg::sim_eff_enabled());
    }
}

void OspfRoot::init_exit() {}

void OspfRoot::import_enter() {
    // Spec 3: failure and recovery interrupts are disabled and nothing else happens for the run.
    (void)op_intrpt_disable(IntrptType::Fail, -1, false);
    (void)op_intrpt_disable(IntrptType::Recover, -1, false);
}

void OspfRoot::discover_ip() {
    if (data_ == nullptr) return;
    data_->ip = ip::RouteApi::attach(node_);
    data_->ip_discovered = data_->ip.attached();
    // The output stream index to IP: the module's single outgoing stream (spec 1.3).
    data_->ip_outstrm = 0;
    if (!data_->ip_discovered) {
        ospf_config_warn(*data_, "ospfnl_router_not_running_ospf", msg::router_not_running_ospf());
    }
}

void OspfRoot::build_routers() {
    if (data_ == nullptr) return;
    OspfModuleData& md = *data_;
    const ip::IfaceTable* ifaces = md.ip.attached() ? &md.ip.interfaces() : nullptr;
    for (std::size_t i = 0; i < md.setup.processes.size(); ++i) {
        const ProcessConfig& cfg = md.setup.processes[i];
        auto router = std::make_unique<OspfRouter>();
        router->module_data = &md;
        router->index = i;
        router->tag = cfg.tag;
        router->instance_id = cfg.instance_id;
        router->ospf_version = cfg.version;
        router->cfg = cfg;
        router->ip_outstrm = md.ip_outstrm;
        router->table.admin_intra_area = cfg.admin_intra_area;
        router->table.admin_inter_area = cfg.admin_inter_area;
        router->table.admin_external = cfg.admin_external;
        router->spf_calc_delay = cfg.spf_lsa_driven ? cfg.spf_delay : -1.0;
        router->spf_hold_time = cfg.spf_hold_time;
        // Spec 17.4: the LSA sequence counter is per router, with a reproducible base.
        router->lsa_seq_counter = 0;
        if (cfg.router_id_text == "Auto Assigned") {
            router->router_id = ifaces != nullptr ? auto_router_id(*ifaces) : Ipv4Address{};
        } else if (auto parsed = Ipv4Address::parse(cfg.router_id_text)) {
            router->router_id = *parsed;
        }
        if (router->router_id.is_unspecified()) {
            ospf_config_warn(md, "ospf_router_id_invalid_log_write", msg::router_id_invalid());
        }
        // Areas: the configured ones first, then any area an interface names.
        for (const AreaConfig& a : cfg.areas) {
            (void)router->ensure_area(a.area_id, a.type, a.default_cost);
        }
        for (const InterfaceConfig& ic : md.setup.interfaces) {
            if (!ic.enabled) continue;
            (void)router->ensure_area(ic.area, AreaType::Normal, 1);
        }
        for (const LoopbackConfig& lc : md.setup.loopbacks) {
            (void)router->ensure_area(lc.area, AreaType::Normal, 1);
        }
        // The configured summarisation ranges.
        for (const SummaryRange& r : cfg.summaries) {
            OspfArea* area = router->find_area(r.area_id);
            if (area == nullptr) {
                ospf_config_warn(md, "ospfnl_summary_area_id_invalid",
                                 msg::summary_area_id_invalid(r.area_id.to_string()));
                continue;
            }
            if (r.advertise) {
                area->address_list.push_back(r.range);
                area->address_active.push_back(false);
            } else {
                area->hidden_addr_list.push_back(r.range);
            }
        }
        OspfRouter* raw = router.get();
        md.routers.push_back(std::move(router));
        register_process_stats(raw->stats, raw->tag, static_cast<int>(i));
        // The per-process child and its start interrupt (spec 12.3).
        auto h = op_pro_create(OspfProcessModel::kModelName, raw);
        if (!h) continue;
        raw->proc_handle = *h;
        (void)op_pro_tag_set(*h, std::to_string(raw->tag));
        // The child must be invoked once so that it enters its initial state; the start
        // interrupt then drives the transition out of it.
        (void)op_pro_invoke(*h, nullptr);
        double start = 0.0;
        if (cfg.start_time_fixed) {
            start = *cfg.start_time_fixed;
        } else if (auto dist = op_dist_load_from_string(cfg.start_time_spec)) {
            // Drawn once per process at init, redrawn while the outcome is negative (spec 12.3).
            for (int attempt = 0; attempt < 100; ++attempt) {
                start = op_dist_outcome(*dist).value_or(5.0);
                if (start >= 0.0) break;
            }
        } else {
            start = 5.0;
        }
        if (ospf_tracing(md, trace_tag::start)) {
            ospf_trace(md, trace_tag::start, msg::start_time_set(start));
        }
        (void)op_intrpt_schedule_process(*h, SimTime::from_seconds(start), kStartCode);
    }
}

void OspfRoot::create_interfaces(OspfRouter&) {}
void OspfRoot::create_virtual_links(OspfRouter&) {}

void OspfRoot::forward_packet() {
    if (data_ == nullptr) return;
    OspfModuleData& md = *data_;
    const packet::Ici* ici = op_intrpt_ici().value_or(nullptr);
    Ipv4Address rcv_intf{};
    Ipv4Address src{};
    Ipv4Address dest{};
    if (ici != nullptr) {
        if (auto v = ici->get_int("interface_received")) {
            rcv_intf = Ipv4Address{static_cast<std::uint32_t>(*v)};
        }
        if (auto v = ici->get_int("src_addr")) src = Ipv4Address{static_cast<std::uint32_t>(*v)};
        if (auto v = ici->get_int("dest_addr")) dest = Ipv4Address{static_cast<std::uint32_t>(*v)};
    }
    // Find the process that owns the receiving interface.
    OspfRouter* owner = nullptr;
    for (const auto& r : md.routers) {
        if (r->find_interface_by_address(rcv_intf) != nullptr) {
            owner = r.get();
            break;
        }
    }
    if (owner == nullptr || !owner->started) {
        if (ospf_tracing(md, trace_tag::message)) {
            ospf_trace(md, trace_tag::message, msg::not_yet_active());
        }
        if (auto pk = op_pk_get(kOspfInStrm)) (void)op_pk_destroy(*pk);
        return;
    }
    md.pending_src = src;
    md.pending_dest = dest;
    md.pending_rcv_intf = rcv_intf;
    (void)op_pro_invoke(owner->proc_handle, nullptr);
}

void OspfRoot::fail_recover() {
    if (data_ == nullptr) return;
    OspfModuleData& md = *data_;
    const IntrptType t = op_intrpt_type().value_or(IntrptType::Invalid);
    if (t == IntrptType::Fail || t == IntrptType::Recover) {
        // A node-level failure or recovery: every interface of every process follows, and the
        // process stops originating LSAs while it is down (spec 8.7's `ospf_active` gate).
        const bool node_up = t == IntrptType::Recover;
        for (const auto& router : md.routers) {
            if (!router->started) continue;
            router->ospf_active = node_up;
            for (const auto& intf : router->interfaces) {
                if (intf->is_virtual() || !intf->proc_handle.valid()) continue;
                intf->connected = node_up;
                interface_invoke(*intf, node_up ? InterfaceEvent::IntfUp : InterfaceEvent::IntfDown);
            }
        }
        return;
    }
    // Otherwise one of IP's observer events, which names the interface it concerns.
    if (!md.ip.attached()) return;
    const ip::FailRecEvent& ev = md.ip.last_event();
    const bool up = ev.code == ip::kCodeLinkRecover || ev.code == ip::kCodeNodeRecover;
    for (const auto& router : md.routers) {
        if (!router->started) continue;
        for (const auto& intf : router->interfaces) {
            if (intf->is_virtual() || !intf->proc_handle.valid()) continue;
            if (ev.iface_index >= 0 && intf->interface_num != ev.iface_index) continue;
            intf->connected = up;
            interface_invoke(*intf, up ? InterfaceEvent::IntfUp : InterfaceEvent::IntfDown);
        }
    }
}

void OspfRoot::mpls_spf_calc() {
    // Spec 3: MPLS interrupts the root with code 60 and OSPF then schedules a calculation for
    // process index 0 only.
    if (data_ == nullptr) return;
    if (OspfRouter* r = data_->router_at(0); r != nullptr) lsa_spf_calc_schedule(*r);
}

}  // namespace netlab::ospf
