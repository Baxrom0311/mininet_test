// `rip_v3`: the FSM table, initialisation, the timers and the route-table maintenance.
// Output, input, redistribution and failure/recovery are in rip_io.cpp.
#include "netlab/rip/rip_v3.hpp"

#include <algorithm>
#include <format>
#include <map>
#include <mutex>

#include "netlab/udp/constants.hpp"
#include "netlab/udp/formats.hpp"

namespace netlab::rip {

using namespace netlab::process;
using namespace netlab::process::kp;
using netaddr::Ipv4Address;
using netaddr::Ipv4Prefix;

// ---- the per-module hooks, the per-module state and the per-network globals --------------------

namespace {

struct HookStore {
    std::mutex mu;
    std::map<ObjId, RipHooks> hooks;
    std::map<ObjId, RipState*> states;
    std::map<Network*, RipGlobals> globals;
};
HookStore& store() {
    static HookStore s;
    return s;
}

}  // namespace

void set_rip_hooks(ObjId module, RipHooks hooks) {
    HookStore& s = store();
    const std::lock_guard<std::mutex> lock(s.mu);
    s.hooks[module] = std::move(hooks);
}

void clear_rip_hooks() {
    HookStore& s = store();
    const std::lock_guard<std::mutex> lock(s.mu);
    s.hooks.clear();
    s.states.clear();
    s.globals.clear();
}

RipState* state_of(ObjId module) {
    HookStore& s = store();
    const std::lock_guard<std::mutex> lock(s.mu);
    const auto it = s.states.find(module);
    return it == s.states.end() ? nullptr : it->second;
}

RipGlobals globals_of(Network& net) {
    HookStore& s = store();
    const std::lock_guard<std::mutex> lock(s.mu);
    return s.globals[&net];
}

void note_small_flush(Network& net, ObjId module) {
    HookStore& s = store();
    const std::lock_guard<std::mutex> lock(s.mu);
    std::vector<ObjId>& v = s.globals[&net].small_flush_modules;
    const auto at = std::lower_bound(v.begin(), v.end(), module);
    if (at == v.end() || *at != module) v.insert(at, module);
}

std::vector<ObjId> claim_small_flush_entry(Network& net, ObjId module) {
    HookStore& s = store();
    const std::lock_guard<std::mutex> lock(s.mu);
    const auto it = s.globals.find(&net);
    if (it == s.globals.end()) return {};
    RipGlobals& g = it->second;
    if (g.small_flush_entries != 0 || g.small_flush_modules.empty()) return {};
    if (g.small_flush_modules.front() != module) return {};
    ++g.small_flush_entries;
    return g.small_flush_modules;
}

void clear_globals() {
    HookStore& s = store();
    const std::lock_guard<std::mutex> lock(s.mu);
    s.globals.clear();
}

std::size_t RipState::count_logs(LogSite site) const {
    return static_cast<std::size_t>(
        std::count_if(logs.begin(), logs.end(), [site](const LogRecord& r) { return r.site == site; }));
}

std::size_t RipState::count_sent_on(std::int32_t iface) const {
    return static_cast<std::size_t>(
        std::count_if(sent.begin(), sent.end(), [iface](const SentRecord& r) { return r.iface == iface; }));
}

// ---- the log sites ----------------------------------------------------------------------------

std::string_view log_category(LogSite s) {
    switch (s) {
        case LogSite::AttributeSettings:
        case LogSite::NeighborModules:
        case LogSite::RoutingTableConfiguration: return "Configuration";
        case LogSite::Timeouts: return "Protocol";
        case LogSite::Performance: return "Results";
        case LogSite::CreateUdpRcvPort: return "Low-level";
        case LogSite::Count: break;
    }
    return "Configuration";
}

std::string_view log_subcategory(LogSite s) {
    switch (s) {
        case LogSite::AttributeSettings: return "RIP/Attribute Settings";
        case LogSite::NeighborModules: return "RIP/Neighbor Modules";
        case LogSite::RoutingTableConfiguration: return "RIP/Routing Table Configuration";
        case LogSite::Timeouts: return "RIP/Timeouts";
        case LogSite::Performance: return "RIP/Performance";
        case LogSite::CreateUdpRcvPort: return "RIP/Create UDP Receive Port";
        case LogSite::Count: break;
    }
    return "RIP";
}

const std::vector<std::string_view>& odb_tags() {
    static const std::vector<std::string_view> tags = {
        odb::rip,  odb::route_table, odb::rte_table, odb::send, odb::receive,
        odb::failure_recovery, odb::ot, odb::ip_redist, odb::udp, odb::per_prefix_distance};
    return tags;
}

bool odb_trace_active(std::string_view tag) {
    // The umbrella tag `rip` switches on the four blocks of the header's macros as well
    // (spec 16.3). Our engine answers false to every tag.
    return op_prg_odb_ltrace_active(tag) || op_prg_odb_ltrace_active(odb::rip);
}

LogLimitKind log_limit_kind(LogSite s) {
    switch (s) {
        case LogSite::AttributeSettings:
        case LogSite::NeighborModules:
        case LogSite::RoutingTableConfiguration: return LogLimitKind::Configuration;
        case LogSite::Timeouts: return LogLimitKind::Protocol;
        case LogSite::Performance: return LogLimitKind::Results;
        case LogSite::CreateUdpRcvPort: return LogLimitKind::LowLevel;
        case LogSite::Count: break;
    }
    return LogLimitKind::Configuration;
}

// ---- the FSM table (spec 3) --------------------------------------------------------------------

const FsmDef& RipV3::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = std::string(kModelRipV3);
        d.initial = "init";
        d.states = {
            {"init", false, "init_enter", "init_exit", "begin-simulation initialisation; waits for IP's wake-up"},
            {"output", true, "output_enter", "", "broadcasts a regular or triggered update"},
            {"request", true, "request_enter", "", "a received Request is counted and dropped"},
            {"init_rte_table", true, "init_rte_table_enter", "init_rte_table_exit",
             "attributes, interface table, connected routes, the UDP receive port"},
            {"delete", true, "delete_enter", "", "a route timer expired"},
            {"wait", false, "wait_enter", "wait_exit", "the operational state"},
            {"ExtRoute", true, "extroute_enter", "", "a redistributed route arrived from IP"},
            {"import_rte_table", false, "import_rte_table_enter", "",
             "terminal: the forwarding table is imported, RIP does nothing"},
            {"node_fail_rec", true, "node_fail_rec_enter", "", "node failure or recovery"},
            {"link_fail_rec", true, "link_fail_rec_enter", "", "link failure or recovery"},
            {"response", true, "response_enter", "", "a received Response is processed entry by entry"},
            {"idle", false, "", "idle_exit", "a node with no IPv4 interfaces parks here"},
        };
        // The evaluation order is the generated code's order (spec 3.2); every transition has an
        // empty action, because RIP puts all its work in the state executives.
        d.transitions = {
            {"init", "init_rte_table", "IP_NOTIFICATION", "", "tr_13"},
            {"init", "import_rte_table", "IMPORT_TABLE", "", "tr_109"},
            {"init", "init", "default", "", "tr_124"},
            {"output", "wait", "", "", "tr_22"},
            {"request", "wait", "", "", "tr_26"},
            {"init_rte_table", "wait", "HAS_IPv4", "", "tr_20"},
            {"init_rte_table", "idle", "NO_IPv4", "", "tr_19"},
            {"delete", "wait", "", "", "tr_28"},
            {"wait", "output", "OUTPUT_PROCESSING", "", "tr_21"},
            {"wait", "request", "REQUEST", "", "tr_25"},
            {"wait", "delete", "ROUTE_TIMERS", "", "tr_27"},
            {"wait", "ExtRoute", "EXT_ROUTE", "", "tr_88"},
            {"wait", "node_fail_rec", "NODE_FAIL_REC", "", "tr_113"},
            {"wait", "link_fail_rec", "LINK_FAIL_REC", "", "tr_121"},
            {"wait", "response", "RESPONSE", "", "tr_23"},
            {"wait", "wait", "default", "", "tr_117"},
            {"ExtRoute", "wait", "", "", "tr_89"},
            // `import_rte_table` is generated with no transition at all: once RIP enters it the
            // state is terminal (spec 3.2).
            {"node_fail_rec", "wait", "", "", "tr_115"},
            {"link_fail_rec", "wait", "", "", "tr_122"},
            {"response", "wait", "", "", "tr_24"},
            {"idle", "idle", "default", "", "tr_125"},
        };
        d.attributes = attribute_defs();
        // Our own state, in our own names and types -- the convention is in
        // sim/docs/model-authoring.md: this field describes what the class actually holds,
        // never a transliteration of the reference's declarations.
        d.state_vars = {"std::unique_ptr<RipState> st_",
                        "ip::RouteApi ip_",
                        "std::deque<IntrptState> states_",
                        "std::vector<std::int64_t> free_states_",
                        "std::optional<packet::Ici> command_ici_",
                        "std::optional<rng::Distribution> triggered_update_dist_",
                        "std::array<std::optional<process::Stathandle>, 4> stats_, conv_stats_",
                        "std::array<std::optional<process::Stathandle>, 2> global_stats_",
                        "std::array<process::ProcessorModule::LogHandle, kLogSiteCount> log_handles_",
                        "std::array<int, 4> log_limits_",
                        "std::array<int, kLogSiteCount> log_written_",
                        "RipHooks hooks_",
                        "process::ProHandle ripng_child_",
                        "int current_routing_instance_",
                        "bool initialised_"};
        d.temp_vars = {"process::IntrptType intrpt_type_",
                       "int intrpt_code_, command_, src_port_",
                       "netaddr::Ipv4Address src_addr_",
                       "std::optional<packet::Packet> pkptr_",
                       "bool node_status_change_, link_status_change_, fail_event_",
                       "std::int32_t intf_index_"};
        d.intrpts.begsim = true;
        // The convergence duration is written when the simulation ends (spec 15.3).
        d.intrpts.endsim = true;
        // Failure and recovery reach RIP as IP's observer interrupts (codes -9001..-9004), not as
        // kernel failure interrupts, so the model's disable-in-`init` / enable-in-`init_rte_table`
        // becomes "subscribe to IP's observer in init_rte_table" (spec 19.3.5).
        d.intrpts.failure = FailMode::Disabled;
        d.intrpts.recovery = FailMode::Disabled;
        d.doc = "RIP (RFC 1058 / RFC 2453) as sim/docs/spec-rip.md describes it";
        return d;
    }();
    return def;
}

void RipV3::bind(Binder& b) {
    b.exec("init_enter", &RipV3::init_enter);
    b.exec("init_exit", &RipV3::init_exit);
    b.exec("init_rte_table_enter", &RipV3::init_rte_table_enter);
    b.exec("init_rte_table_exit", &RipV3::init_rte_table_exit);
    b.exec("wait_enter", &RipV3::wait_enter);
    b.exec("wait_exit", &RipV3::wait_exit);
    b.exec("output_enter", &RipV3::output_enter);
    b.exec("request_enter", &RipV3::request_enter);
    b.exec("response_enter", &RipV3::response_enter);
    b.exec("delete_enter", &RipV3::delete_enter);
    b.exec("extroute_enter", &RipV3::extroute_enter);
    b.exec("import_rte_table_enter", &RipV3::import_rte_table_enter);
    b.exec("node_fail_rec_enter", &RipV3::node_fail_rec_enter);
    b.exec("link_fail_rec_enter", &RipV3::link_fail_rec_enter);
    b.exec("idle_exit", &RipV3::idle_exit);
    b.cond("IP_NOTIFICATION", &RipV3::cond_ip_notification);
    b.cond("IMPORT_TABLE", &RipV3::cond_import_table);
    b.cond("NO_IPv4", &RipV3::cond_no_ipv4);
    b.cond("HAS_IPv4", &RipV3::cond_has_ipv4);
    b.cond("OUTPUT_PROCESSING", &RipV3::cond_output_processing);
    b.cond("REQUEST", &RipV3::cond_request);
    b.cond("RESPONSE", &RipV3::cond_response);
    b.cond("ROUTE_TIMERS", &RipV3::cond_route_timers);
    b.cond("EXT_ROUTE", &RipV3::cond_ext_route);
    b.cond("NODE_FAIL_REC", &RipV3::cond_node_fail_rec);
    b.cond("LINK_FAIL_REC", &RipV3::cond_link_fail_rec);
}

RipV3::RipV3() : st_(std::make_unique<RipState>()) {}

RipV3::~RipV3() {
    HookStore& s = store();
    const std::lock_guard<std::mutex> lock(s.mu);
    const auto it = s.states.find(st_->module);
    if (it != s.states.end() && it->second == st_.get()) s.states.erase(it);
}

// ---- conditions (spec 3.1) ---------------------------------------------------------------------

bool RipV3::cond_ip_notification() const {
    return intrpt_type_ == IntrptType::Remote && st_->export_import != kExportImportImport &&
           intrpt_code_ == ip::kCodeRoutingWakeOperate;
}
bool RipV3::cond_import_table() const {
    return intrpt_type_ == IntrptType::Remote && st_->export_import == kExportImportImport &&
           intrpt_code_ == ip::kCodeRoutingWakeImport;
}
bool RipV3::cond_no_ipv4() const { return st_->ifaces.empty(); }
bool RipV3::cond_has_ipv4() const { return !st_->ifaces.empty(); }
bool RipV3::cond_output_processing() const {
    return intrpt_type_ == IntrptType::Self &&
           (intrpt_code_ == RIPC_REGULAR_ROUTE_UPDATE || intrpt_code_ == RIPC_TRIGGERED_UPDATE);
}
// spec 18.12i: the reference tests "not an output code"; we test the timer code explicitly, so a
// self interrupt with an unexpected code cannot dereference a foreign event state.
bool RipV3::cond_route_timers() const {
    return intrpt_type_ == IntrptType::Self && intrpt_code_ == RIPC_RTE_TIMEOUT;
}
bool RipV3::cond_request() const {
    return intrpt_type_ == IntrptType::Stream && command_ == RIPC_COMMAND_REQUEST &&
           src_port_ != RIPNGC_PORT_NUMBER && pkptr_.has_value();
}
bool RipV3::cond_response() const {
    return intrpt_type_ == IntrptType::Stream && command_ == RIPC_COMMAND_RESPONSE &&
           src_port_ != RIPNGC_PORT_NUMBER && pkptr_.has_value();
}
bool RipV3::cond_ext_route() const {
    return intrpt_type_ == IntrptType::Process && intrpt_code_ == ip::kCodeRedistribute;
}
bool RipV3::cond_node_fail_rec() const { return node_status_change_; }
bool RipV3::cond_link_fail_rec() const { return link_status_change_; }

// ---- helpers -----------------------------------------------------------------------------------

std::size_t RipV3::inst() const {
    if (st_->processes.empty()) return 0;
    if (current_routing_instance_ < 0 || static_cast<std::size_t>(current_routing_instance_) >= st_->processes.size()) {
        return st_->global_routing_instance_index;
    }
    return static_cast<std::size_t>(current_routing_instance_);
}

const ip::Iface* RipV3::iface_at(std::int32_t index) const {
    if (!ip_.attached() || !ip_.interfaces().valid(index)) return nullptr;
    return &ip_.interfaces().at(index);
}

bool RipV3::log_full(LogSite site) const {
    const auto k = static_cast<std::size_t>(site);
    return log_written_[k] >= log_limits_[static_cast<std::size_t>(log_limit_kind(site))];
}

void RipV3::log_write(LogSite site, std::string text) {
    const auto k = static_cast<std::size_t>(site);
    if (log_full(site)) return;
    ++log_written_[k];
    (void)op_prg_log_entry_write(log_handles_[k], text);
    if (st_->record_history) {
        if (st_->logs.size() < 65536) {
            st_->logs.push_back(LogRecord{site, op_sim_time().value_or(SimTime{}), std::move(text)});
        } else {
            st_->recorded_overflow = true;
        }
    }
}

void RipV3::small_flush_entry_emit() {
    Network* net = op_kp_network();
    if (net == nullptr) return;
    const std::vector<ObjId> offenders = claim_small_flush_entry(*net, st_->module);
    if (offenders.empty()) return;
    // One line per offending process, the way the reference's accumulator collects them
    // (spec 16.2), in module-objid order so the text is the same for any partitioning.
    std::string text =
        "a Flush timer at or below Route Invalid leaves no garbage-collection interval; configure Flush above "
        "Route Invalid. Offending RIP processes:";
    for (const ObjId m : offenders) {
        text += "\n  " + op_ima_obj_hname_get(m).value_or(std::string{});
    }
    (void)op_prg_log_entry_write(log_handles_[static_cast<std::size_t>(LogSite::Timeouts)], text);
}

void RipV3::convergence_event() {
    // `oms_routing_convergence_event_trigger (OmsC_Protocol_RIP, ..., op_sim_time (), OPC_NIL)`:
    // rip_v3.pr.c:881, :1048, :1860, :5179 -- all four pass the CURRENT time, because RIP has no
    // SPF calculation whose scheduled time it could signal instead the way OSPF does.
    //
    // The trigger writes nothing. It opens a convergence cycle or extends the open one, and the
    // package's idle timer writes both series when the cycle closes. That is finding R1: this used
    // to write an instantaneous 1-then-0 into the Activity series here and one whole-run Duration
    // sample at end of simulation.
    ++st_->convergence_events;
    netlab::ip::convergence_trigger(st_->convergence, op_sim_time().value_or(SimTime{}));
}

std::int64_t RipV3::state_alloc(int instance, const Ipv4Prefix* entry) {
    std::int64_t id = -1;
    if (!free_states_.empty()) {
        id = free_states_.back();
        free_states_.pop_back();
    } else {
        states_.emplace_back();
        id = static_cast<std::int64_t>(states_.size()) - 1;
    }
    IntrptState& s = states_[static_cast<std::size_t>(id)];
    s.id = id;
    s.routing_instance = instance;
    s.has_entry = entry != nullptr;
    s.entry = entry != nullptr ? *entry : Ipv4Prefix{};
    s.used = true;
    return id;
}

void RipV3::state_free(std::int64_t id) {
    if (id < 0 || static_cast<std::size_t>(id) >= states_.size()) return;
    IntrptState& s = states_[static_cast<std::size_t>(id)];
    if (!s.used) return;
    s.used = false;
    free_states_.push_back(id);
}

IntrptState* RipV3::state_at(std::int64_t id) {
    if (id < 0 || static_cast<std::size_t>(id) >= states_.size()) return nullptr;
    return &states_[static_cast<std::size_t>(id)];
}

// The reference frees a cancelled event's heap state through op_ev_state; we own the slab, so a
// cancel releases the record directly (spec 19.6).
void RipV3::event_delete(Evhandle& h, std::int64_t& state_id) {
    if (op_ev_pending(h).value_or(false)) (void)op_ev_cancel(h);
    h = Evhandle{};
    state_free(state_id);
    state_id = -1;
}

// ---- init (spec 4.1 - 4.4) ---------------------------------------------------------------------

void RipV3::init_enter() {
    sv_init_begsim();
    // The simulation attribute is fetched once per process; absent means "not used" (spec 4.1).
    st_->export_import = kExportImportNotUsed;
    if (auto v = op_ima_sim_attr_get(kSimAttrExportImport)) {
        if (const auto* i = std::get_if<std::int64_t>(&*v)) st_->export_import = static_cast<int>(*i);
        if (const auto* s = std::get_if<std::string>(&*v)) {
            if (*s == "Import") st_->export_import = kExportImportImport;
            if (*s == "Export") st_->export_import = kExportImportExport;
        }
    }
    // Failure and recovery are "disabled" here by simply not subscribing to IP's observer yet.
}

void RipV3::sv_init_begsim() {
    st_->module = op_id_self().value_or(kInvalidObjId);
    st_->node = op_topo_parent(st_->module).value_or(kInvalidObjId);
    st_->node_name = op_ima_obj_hname_get(st_->node).value_or(std::string{});
    st_->local_port = RIPC_PORT_NUMBER;
    {
        HookStore& s = store();
        const std::lock_guard<std::mutex> lock(s.mu);
        s.states[st_->module] = st_.get();
        const auto it = s.hooks.find(st_->module);
        if (it != s.hooks.end()) hooks_ = it->second;
    }
    st_->record_history = hooks_.record_history;
    // The four local and two global traffic statistics, registered before any attribute is read,
    // so they exist even on a node where RIP is never enabled (spec 15.1, test 69).
    stats_[0] = op_stat_reg(kStatSentBits, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
    stats_[1] = op_stat_reg(kStatSentPkts, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
    stats_[2] = op_stat_reg(kStatRcvdBits, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
    stats_[3] = op_stat_reg(kStatRcvdPkts, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
    global_stats_[0] = op_stat_reg(kStatSentBits, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL).value_or(Stathandle{});
    global_stats_[1] = op_stat_reg(kStatRcvdBits, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL).value_or(Stathandle{});
    // The two LOCAL convergence series belong to the shared package, which registers them itself
    // and is the only thing that writes them (finding R1). `conv_stats_` keeps the two GLOBAL
    // handles so the statistics still exist on every node; nothing writes them, because the
    // network-level pair is the aggregate the reference maintains in one object shared by the
    // whole network, which sim/CONTRACT.md's determinism rule does not let us copy directly.
    netlab::ip::convergence_register(st_->convergence, netlab::ip::convergence_tau(), kStatConvDuration,
                                     kStatConvActivity);
    conv_stats_[0] = st_->convergence.duration;
    conv_stats_[1] = st_->convergence.activity;
    conv_stats_[2] = op_stat_reg(kStatNetConvDuration, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL).value_or(Stathandle{});
    conv_stats_[3] = op_stat_reg(kStatNetConvActivity, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL).value_or(Stathandle{});
    // The process registry: RIP cannot have two processes in one node (spec 4.2, 12.1).
    (void)oms::oms_pr_process_register(st_->node, st_->module, self(), std::string(kProtocolRip));
    (void)oms::oms_pr_attr_set(self(), "protocol", AttrValue{std::string(kProtocolRip)});
    (void)oms::oms_pr_attr_set(self(), "module objid", AttrValue{static_cast<std::int64_t>(st_->module)});
    // The triggered-update delay: uniform(1, 5) seconds (spec 4.2, 9.2).
    if (auto d = op_dist_load("uniform", 1.0, 5.0)) triggered_update_dist_ = std::move(*d);
    st_->processes.assign(1, ProcessParams{});
    st_->global_routing_instance_index = 0;
}

void RipV3::init_exit() {
    intrpt_type_ = op_intrpt_type().value_or(IntrptType::Invalid);
    if (intrpt_type_ == IntrptType::Fail || intrpt_type_ == IntrptType::Recover) return;
    intrpt_code_ = op_intrpt_code().value_or(-99);
    // The notification log handles and their limits (spec 16.1, 14.4). Spec 18.12g: each limit is
    // read from its own attribute, not from the configuration attribute's value.
    const auto limit = [](std::string_view name, int fallback) {
        if (auto v = op_ima_sim_attr_get_int32(name)) return static_cast<int>(*v);
        return fallback;
    };
    log_limits_[0] = limit(kSimAttrConfigLogLimit, kConfigLogLimitDefault);
    log_limits_[1] = limit(kSimAttrProtocolLogLimit, kProtocolLogLimitDefault);
    log_limits_[2] = limit(kSimAttrResultsLogLimit, kResultsLogLimitDefault);
    log_limits_[3] = limit(kSimAttrLowLevelLogLimit, kLowLevelLogLimitDefault);
    for (std::size_t k = 0; k < kLogSiteCount; ++k) {
        const auto site = static_cast<LogSite>(k);
        if (auto h = op_prg_log_handle_create(0, log_category(site), log_subcategory(site))) log_handles_[k] = *h;
    }
    sv_init_later();
    if (st_->export_import != kExportImportImport) sim_eff_mode_determine();
}

void RipV3::sv_init_later() {
    ip_ = ip::RouteApi::attach(st_->node);
    // The UDP module is discovered through the process registry, never from a constant (spec 1).
    auto handles = oms::oms_pr_process_discover(st_->node, "", {{"protocol", AttrValue{std::string(kProtocolUdp)}}});
    if (!handles || handles->size() != 1) {
        log_write(LogSite::NeighborModules,
                  std::format("{}: expected exactly one UDP module in the node, found {}", st_->node_name,
                              handles ? handles->size() : 0));
        (void)op_sim_end("RIP cannot find its UDP module:", "a node running RIP needs exactly one udp module.");
        return;
    }
    auto entry = op_kp_network() != nullptr ? op_kp_network()->registry().entry(handles->front()) : std::nullopt;
    if (!entry) return;
    st_->udp_module = entry->module;
    // The stream indices between the RIP and the UDP module (spec 1); RIP_INSTRM / RIP_OUTSTRM
    // are dead in the reference too.
    const int outs = op_topo_assoc_count(st_->module, TopoAssoc::Out, ObjType::Stream).value_or(0);
    for (int i = 0; i < outs; ++i) {
        auto s = op_topo_assoc(st_->module, TopoAssoc::Out, ObjType::Stream, i);
        if (!s) continue;
        if (op_topo_connect(*s, st_->module).value_or(kInvalidObjId) != st_->udp_module) continue;
        std::int64_t v = -1;
        if (op_ima_obj_attr_get(*s, "src stream", v)) st_->output_strm = static_cast<int>(v);
        break;
    }
    const int ins = op_topo_assoc_count(st_->module, TopoAssoc::In, ObjType::Stream).value_or(0);
    for (int i = 0; i < ins; ++i) {
        auto s = op_topo_assoc(st_->module, TopoAssoc::In, ObjType::Stream, i);
        if (!s) continue;
        if (op_topo_connect(*s, st_->module).value_or(kInvalidObjId) != st_->udp_module) continue;
        std::int64_t v = -1;
        if (op_ima_obj_attr_get(*s, "dest stream", v)) st_->input_strm = static_cast<int>(v);
        break;
    }
}

// spec 4.4 / 9.4. The reference determines the mode once per simulation in a shared static; the
// inputs are two simulation attributes, so every process computes the same answer and we keep it
// per node. The one thing the reference shares and we do not is the raised `update_stop_time`
// (documented in sim/docs/rip.md): a shared mutable global would be a cross-partition race and
// would make a node's update times depend on the order the nodes initialised in.
void RipV3::sim_eff_mode_determine() {
    st_->sim_eff_mode = kSimEffDefault;
    if (auto v = op_ima_sim_attr_get(kSimAttrSimEfficiency)) {
        if (const auto* i = std::get_if<std::int64_t>(&*v)) {
            st_->sim_eff_mode = *i == 0 ? SimEffMode::Disabled : SimEffMode::Enabled;
        } else if (const auto* s = std::get_if<std::string>(&*v)) {
            st_->sim_eff_mode = *s == "Disabled" ? SimEffMode::Disabled : SimEffMode::Enabled;
        }
    }
    st_->update_stop_time = kStopTimeDefault;
    if (st_->sim_eff_mode == SimEffMode::Enabled) {
        if (auto v = op_ima_sim_attr_get_dbl(kSimAttrStopTime)) st_->update_stop_time = *v;
    }
}

// ---- init_rte_table (spec 4.5 - 4.8) -----------------------------------------------------------

void RipV3::init_rte_table_enter() {
    init_rte_table();
    // The model enables the failure and recovery interrupts here; ours subscribes to IP's
    // failure/recovery observer, which is where those events come from (spec 19.3.5).
    if (ip_.attached()) ip_.subscribe_events(st_->module);
}

void RipV3::init_rte_table_exit() {
    // spec 4.9: the RIPng child is created when IP reports IPv6 active on the node. IPv6 is a
    // later wave, so no child is ever created; the two state variables and both forwarding sites
    // exist (spec 17, 19.1).
    st_->ripng_child_process_created = false;
}

void RipV3::init_rte_table() {
    // rip_init_ip_attrs_get (spec 4.6): one IP process, its module data, the gateway flag.
    auto ip_handles =
        oms::oms_pr_process_discover(st_->node, "", {{"protocol", AttrValue{std::string(kProtocolIp)}}});
    if (!ip_handles || ip_handles->size() != 1 || !ip_.attached()) {
        log_write(LogSite::NeighborModules,
                  std::format("{}: expected exactly one IP module in the node, found {}", st_->node_name,
                              ip_handles ? ip_handles->size() : 0));
        (void)op_sim_end("RIP cannot find its IP module:", "a node running RIP needs exactly one ip module.");
        return;
    }
    st_->passive_rip = ip_.passive_rip();
    st_->gateway_status = ip_.is_gateway() || st_->passive_rip;
    if (!st_->gateway_status) {
        // A plain host that is not passive-RIP: no route table, no interface table, no timers -
        // but it does bind the UDP port, so RIP datagrams really do arrive (spec 4.6, test 8).
        (void)create_udp_rcv_port();
        return;
    }
    const auto iface_count = static_cast<std::int32_t>(ip_.interfaces().size());
    if (iface_count == 0) return;  // -> NO_IPv4 -> idle, and no UDP port at all (spec 4.6)

    const RipConfig cfg = read_config(st_->module);
    st_->deviations = cfg.deviations;
    process_info_read(cfg);
    st_->ifaces.assign(static_cast<std::size_t>(iface_count), IfaceRec{});

    // The name -> attribute-row lookup table, built from all four interface tables (spec 4.6,
    // 14.1). A passive-RIP node has no RIP attribute tree at all, so every row is missing.
    std::map<std::string, const IfaceRowConfig*, std::less<>> rows;
    if (!st_->passive_rip) {
        for (const auto* table : {&cfg.interfaces, &cfg.subinterfaces, &cfg.aggregates, &cfg.tunnels}) {
            for (const IfaceRowConfig& r : *table) rows.emplace(r.name, &r);
        }
    }
    bool missing_physical_logged = false;
    std::size_t rip_enabled_interfaces = 0;
    for (std::int32_t i = 0; i < iface_count; ++i) {
        const ip::Iface& f = ip_.interfaces().at(i);
        IfaceRec& rec = st_->ifaces[static_cast<std::size_t>(i)];
        if ((f.routing_protocols & ip::rte_proto_bit::rip) == 0) {
            rec.operational_mode = OperationalMode::Disabled;
            continue;
        }
        current_routing_instance_ = static_cast<int>(st_->global_routing_instance_index);
        if (!params().valid) continue;  // RIP configured on the interface but not on this node
        ++rip_enabled_interfaces;
        const auto it = rows.find(f.name);
        const IfaceRowConfig* row = it == rows.end() ? nullptr : it->second;
        if (f.is_loopback()) {
            // No attribute row is read for a loopback at all, so the rest of the record keeps the
            // zeroes the allocation left: cost 0, mode Actual, send version None (spec 4.6, 14.3).
            rec.operational_mode = OperationalMode::ListenOnly;
            rec.rec_version = params().version;
        } else {
            if (row == nullptr && !st_->passive_rip && !missing_physical_logged) {
                // One warning per node, however many rows are missing (spec 4.8, test 4).
                missing_physical_logged = true;
                log_write(LogSite::AttributeSettings,
                          std::format("{}: the RIP interface table has no row for interface \"{}\"; "
                                      "the defaults are used for every interface without a row",
                                      st_->node_name, f.name));
            }
            intf_table_row_read(i, row, st_->passive_rip);
        }
        rec.rip_enabled = true;
        // The connected routes: metric 0, no timers, never aged (spec 4.6).
        add_connected_route(i, f.primary, static_cast<int>(params().version));
        for (const ip::AddressRange& r : f.secondary) {
            add_connected_route(i, r, static_cast<int>(params().version));
        }
    }

    if (rip_enabled_interfaces > 0) {
        for (std::size_t k = 0; k < st_->processes.size(); ++k) {
            ProcessParams& p = st_->processes[k];
            if (!p.valid) continue;
            current_routing_instance_ = static_cast<int>(k);
            // Register with IP's common route table: the install hook of spec 8.9 and the source
            // protocols redistribution is configured for (spec 12.1, 19.3).
            std::vector<ip::RouteProto> sources;
            for (const RedistRowConfig& r : p.redist.rows) {
                if (!r.enabled) continue;
                if (r.protocol == "Directly Connected") sources.push_back(ip::RouteProto::DirectlyConnected);
                else if (r.protocol == "Static") sources.push_back(ip::RouteProto::Static);
                else if (r.protocol == "BGP") sources.push_back(ip::RouteProto::Bgp);
                else if (r.protocol == "OSPF") sources.push_back(ip::RouteProto::Ospf);
                else if (r.protocol == "EIGRP") sources.push_back(ip::RouteProto::Eigrp);
                else if (r.protocol == "IGRP") sources.push_back(ip::RouteProto::Igrp);
                else if (r.protocol == "IS-IS") sources.push_back(ip::RouteProto::Isis);
            }
            std::sort(sources.begin(), sources.end());
            sources.erase(std::unique(sources.begin(), sources.end()), sources.end());
            (void)ip_.register_routing_process(ip::RouteProto::Rip, 0, sources);
            ip_.set_install_hook(ip::RouteProto::Rip, 0,
                                 [this](netaddr::Ipv4Prefix prefix) { return route_install_hook(prefix); });
            // The first regular update is at an ABSOLUTE time (the start-time outcome), and it is
            // scheduled without consulting SILENT_PROCESS (spec 4.6, test 48).
            const std::int64_t sid = state_alloc(static_cast<int>(k), nullptr);
            (void)op_ev_state_install(state_at(sid));
            if (auto h = op_intrpt_schedule_self(SimTime::from_seconds(p.start_time), RIPC_REGULAR_ROUTE_UPDATE)) {
                p.regular_update_timer = *h;
                p.regular_state = sid;
            } else {
                state_free(sid);
            }
            (void)op_ev_state_install(nullptr);
            if (p.silent_process && !st_->passive_rip) {
                log_write(LogSite::AttributeSettings,
                          std::format("{}: no interface of this node runs RIP actively, so it sends no updates",
                                      st_->node_name));
            }
        }
        if (st_->sim_eff_mode == SimEffMode::Enabled) {
            log_write(LogSite::Performance,
                      std::format("{}: RIP simulation efficiency is enabled, so no routing update is scheduled at "
                                  "or after {} seconds and no route ever ages out",
                                  st_->node_name, st_->update_stop_time));
        }
    }
    current_routing_instance_ = -1000;
    if (!create_udp_rcv_port()) {
        log_write(LogSite::CreateUdpRcvPort,
                  std::format("{}: the UDP receive port {} could not be created", st_->node_name, st_->local_port));
        (void)op_sim_end("RIP cannot create its UDP receive port:", "the local port is already taken.");
    }
}

void RipV3::process_info_read(const RipConfig& cfg) {
    st_->processes.assign(std::max<std::size_t>(cfg.processes.size(), 1), ProcessParams{});
    st_->global_routing_instance_index = 0;
    bool global_seen = false;
    for (std::size_t k = 0; k < cfg.processes.size(); ++k) {
        const ProcessConfig& c = cfg.processes[k];
        if (c.vrf_name != kVrfNameGlobal) {
            // VRFs are out of scope (spec 1.1): the instance does not exist on the node.
            log_write(LogSite::NeighborModules,
                      std::format("{}: routing instance \"{}\" is not configured on this node", st_->node_name,
                                  c.vrf_name));
            continue;
        }
        if (global_seen) {
            log_write(LogSite::NeighborModules,
                      std::format("{}: routing instance \"{}\" appears twice in the RIP process table",
                                  st_->node_name, c.vrf_name));
            continue;
        }
        global_seen = true;
        ProcessParams& p = st_->processes[st_->global_routing_instance_index];
        p.valid = true;
        // `Start Time`: an outcome of 0 or less is replaced by 5.0 with a log entry (spec 14.2).
        double start = 5.0;
        if (auto d = op_dist_load_from_string(c.start_time)) {
            if (auto v = op_dist_outcome(*d)) start = *v;
        }
        if (st_->record_history) st_->start_time_draws.push_back(start);
        if (start <= 0) {
            log_write(LogSite::AttributeSettings,
                      std::format("{}: the RIP Start Time outcome {} is not positive; 5.0 seconds is used instead",
                                  st_->node_name, start));
            start = 5.0;
        }
        p.start_time = start;
        p.clear_routes = c.failure_impact_clear;
        p.version = static_cast<VersionMode>(c.version);
        p.auto_summary = c.auto_summary;
        p.compatibility = static_cast<Compat>(c.send_style);
        if (p.version == VersionMode::RIPv1 && !p.auto_summary) {
            log_write(LogSite::AttributeSettings,
                      std::format("{}: Auto Summary is disabled while Version is RIPv1, which RIPv1 cannot express",
                                  st_->node_name));
        }
        // The timers are read AFTER the efficiency mode is known, and the garbage-collection
        // interval is a difference, not an attribute (spec 4.7).
        p.update_interval = c.timers.update_interval;
        // An `Update Interval` of 0 would schedule every regular update at the instant the
        // previous one fired, which is a livelock rather than a configuration. It is validated
        // the way a non-positive `Start Time` is (spec 14.2, 18.12q).
        if (!(p.update_interval > 0)) {
            log_write(LogSite::AttributeSettings,
                      std::format("{}: the RIP Update Interval {} is not positive; {} seconds is used instead",
                                  st_->node_name, p.update_interval, kUpdateIntervalDefault));
            p.update_interval = kUpdateIntervalDefault;
        }
        if (st_->sim_eff_mode == SimEffMode::Enabled) {
            p.timeout_val = RIPC_TIMER_INFINITY;
            p.gar_coll_val = RIPC_TIMER_INFINITY;
            if (p.update_interval >= st_->update_stop_time) {
                const double raised = p.update_interval * 2 + 5.0;
                log_write(LogSite::AttributeSettings,
                          std::format("{}: the RIP Update Interval {} is not below the RIP Stop Time {}; the stop "
                                      "time is raised to {}",
                                      st_->node_name, p.update_interval, st_->update_stop_time, raised));
                st_->update_stop_time = raised;
            }
        } else {
            p.timeout_val = c.timers.route_invalid;
            p.gar_coll_val = c.timers.flush - c.timers.route_invalid;
            if (p.gar_coll_val < 0) {
                p.gar_coll_val = 0;
                // Initialisation only accumulates. The one entry per simulation (spec 16.2) is
                // written at the end of the run by the lowest-numbered offender, because
                // `init_rte_table` runs inside the parallel event loop and "whoever gets here
                // first" is not a deterministic writer (spec 18.12p).
                if (Network* net = op_kp_network(); net != nullptr) note_small_flush(*net, st_->module);
            }
        }
        p.admin = static_cast<std::uint32_t>(c.admin_weight);
        p.rip_rte_table.set_admin(p.admin);
        p.redist = c.redistribution;
        p.first_update = true;
        p.silent_process = true;  // cleared by the first Active interface (spec 4.7)
    }
    if (!global_seen && !st_->processes.empty()) {
        // A passive-RIP node has no RIP attribute tree, so no process row was read: the global
        // instance still exists with every default (spec 4.8).
        ProcessParams& p = st_->processes[st_->global_routing_instance_index];
        p.valid = true;
        p.rip_rte_table.set_admin(p.admin);
        if (st_->sim_eff_mode == SimEffMode::Enabled) {
            p.timeout_val = RIPC_TIMER_INFINITY;
            p.gar_coll_val = RIPC_TIMER_INFINITY;
        }
        double start = 5.0;
        if (auto d = op_dist_load_from_string(kStartTimeDefault)) {
            if (auto v = op_dist_outcome(*d)) start = *v;
        }
        if (st_->record_history) st_->start_time_draws.push_back(start);
        p.start_time = start;
    }
}

void RipV3::intf_table_row_read(std::int32_t index, const IfaceRowConfig* row, bool passive) {
    IfaceRec& rec = st_->ifaces[static_cast<std::size_t>(index)];
    ProcessParams& p = params();
    const VersionMode router = p.version;
    const auto resolved_receive = [router](VersionMode v) {
        if (v != VersionMode::Default) return v;
        if (router == VersionMode::RIPv1) return VersionMode::RIPv1_2;
        if (router == VersionMode::RIPv2) return VersionMode::RIPv2;
        // There is no third case: a router `Version` outside {1, 2} leaves the raw `Default`
        // value in place, which matches none of the receive filters and therefore accepts
        // everything (spec 4.8). The attribute's symbol map offers only 1 and 2, so this is
        // reachable only from a hand-written value.
        return VersionMode::Default;
    };
    if (row == nullptr) {
        // The missing-row path (spec 4.8). Note that it marks the interface Active and clears
        // SILENT_PROCESS, which is why a passive-RIP host sends updates (test 9).
        rec.cost = 1;
        rec.advertise_mode = AdvertiseMode::SplitHorizonWithPoisonReverse;
        rec.operational_mode = OperationalMode::Active;
        p.silent_process = false;
        rec.send_version = router;
        rec.rec_version = router == VersionMode::RIPv1 ? VersionMode::RIPv1_2 : VersionMode::RIPv2;
        rec.triggered_mode = false;
        (void)passive;
    } else {
        rec.cost = row->cost;
        rec.advertise_mode = static_cast<AdvertiseMode>(row->advertisement_mode);
        rec.send_version = static_cast<VersionMode>(row->send_version);
        if (rec.send_version == VersionMode::Default) rec.send_version = router;
        rec.rec_version = resolved_receive(static_cast<VersionMode>(row->receive_version));
        rec.triggered_mode = row->triggered_extension;
        if (row->silent_mode) {
            rec.operational_mode = OperationalMode::ListenOnly;
        } else {
            rec.operational_mode = OperationalMode::Active;
            p.silent_process = false;
        }
    }
    // An interface IP reports as unconnected is forced Disabled with its triggered mode cleared -
    // the model's "passive interface" (spec 4.8).
    const ip::Iface* f = iface_at(index);
    if (f != nullptr && f->status == ip::IfaceStatus::Unconnected) {
        rec.operational_mode = OperationalMode::Disabled;
        rec.triggered_mode = false;
    }
}

void RipV3::add_connected_route(std::int32_t index, const ip::AddressRange& range, int update_version,
                                bool permanent) {
    if (range.addr.is_unspecified()) return;
    const Ipv4Address net = range.prefix.network();
    const Ipv4Address mask = range.prefix.mask();
    const ip::Iface* f = iface_at(index);
    // `permanent` is the interface's Triggered Extension flag at the two recovery sites and false
    // for the initial load, which is what the reference passes at each of the three (spec 13.2,
    // 13.4, 18.14.8).
    (void)rte_new_entry_add(net, mask, range.addr, 0, permanent, update_version, index, f, false);
}

bool RipV3::create_udp_rcv_port() {
    if (st_->udp_module == kInvalidObjId) return false;
    // The command ICI is created once and reused for the whole simulation (spec 5.3).
    if (!command_ici_) {
        auto ici = udp::formats::create_ici(udp::formats::udp_command_v3_name);
        if (!ici) return false;
        command_ici_ = std::move(*ici);
    }
    (void)op_ici_attr_set_int64(*command_ici_, "local_port", st_->local_port);
    // `strm_index` is left at its default 0 == UDPC_STRM_INDEX_UNSPEC, so UDP discovers our
    // receive stream itself and writes the index back into this very ICI (spec 5.3).
    (void)op_ici_attr_set_int64(*command_ici_, "strm_index", udp::UDPC_STRM_INDEX_UNSPEC);
    (void)op_ici_attr_set_int64(*command_ici_, "status", udp::UDPC_IND_NONE);
    (void)op_ici_install(*command_ici_);
    const auto st = op_intrpt_force_remote(udp::UDPC_COMMAND_CREATE_PORT, st_->udp_module);
    int status = udp::UDPC_IND_NONE;
    if (st) {
        // UDP ran nested inside that call and answered through the installed ICI.
        if (ProcessorModule* m = op_kp_module(); m != nullptr && m->installed_ici()) {
            status = static_cast<int>(op_ici_attr_get_int64(*m->installed_ici(), "status").value_or(0));
            command_ici_ = *m->installed_ici();
        }
    }
    (void)op_ici_install(std::nullopt);
    if (odb_trace_active(odb::udp)) {
        (void)op_prg_odb_print_major(std::format("{}: the UDP receive port {} returned status {}", st_->node_name,
                                                 st_->local_port, status));
    }
    return status == udp::UDPC_IND_SUCCESS;
}

// ---- wait / idle / import ----------------------------------------------------------------------

void RipV3::wait_enter() {
    // The sentinel of spec 1.1: a stale routing instance cannot be used by the next event.
    current_routing_instance_ = -1000;
    initialised_ = true;
    // A datagram that satisfied neither REQUEST nor RESPONSE - a `command` field that is neither
    // 1 nor 2 - took the default arc back here with nobody to free it. The reference leaks it
    // (the same defect as spec 18.12h); ours destroys it and counts it.
    if (pkptr_) {
        ++st_->responses_ignored;
        (void)op_pk_destroy(*pkptr_);
        pkptr_.reset();
    }
}

void RipV3::import_rte_table_enter() {
    // RIP does nothing when the forwarding table is imported from a file (spec 4.16). The model
    // disables its failure and recovery interrupts here; we never subscribed to IP's observer.
    if (ip_.attached()) ip_.unsubscribe_events(st_->module);
}

void RipV3::request_enter() {
    // The reference state is empty: a received Request is counted by rip_receive and then neither
    // answered nor destroyed (spec 4.13). Ours counts it and destroys it (spec 18.2).
    ++st_->requests_received;
    if (pkptr_) {
        (void)op_pk_destroy(*pkptr_);
        pkptr_.reset();
    }
}

// ---- timers (spec 9) ---------------------------------------------------------------------------

void RipV3::regular_update_schedule() {
    ProcessParams& p = params();
    // Cancel before scheduling, so a second call can never leave two regular-update chains
    // running. On the `output_enter` path the handle has already been cleared, which makes this
    // a no-op; `node_recover` reaches it with a live timer whenever IP relays the recovery of a
    // node that never failed (spec 9.1, 13.2, 18.12r).
    event_delete(p.regular_update_timer, p.regular_state);
    const SimTime next = op_sim_time().value_or(SimTime{}) + SimTime::from_seconds(p.update_interval);
    if (p.silent_process) return;
    if (st_->sim_eff_mode == SimEffMode::Enabled && !(next < SimTime::from_seconds(st_->update_stop_time))) return;
    const std::int64_t sid = state_alloc(static_cast<int>(inst()), nullptr);
    (void)op_ev_state_install(state_at(sid));
    if (auto h = op_intrpt_schedule_self(next, RIPC_REGULAR_ROUTE_UPDATE)) {
        p.regular_update_timer = *h;
        p.regular_state = sid;
    } else {
        state_free(sid);
    }
    (void)op_ev_state_install(nullptr);
}

bool RipV3::triggered_update_schedule() {
    ProcessParams& p = params();
    if (p.silent_process || p.first_update) return false;
    if (op_ev_pending(p.triggered_update_timer).value_or(false)) return false;
    if (!triggered_update_dist_) return false;
    // The draw happens before the stop-time test, which is observable in the RNG stream
    // (spec 19.7).
    const double delay = op_dist_outcome(*triggered_update_dist_).value_or(1.0);
    if (st_->record_history) st_->triggered_delay_draws.push_back(delay);
    const SimTime at = op_sim_time().value_or(SimTime{}) + SimTime::from_seconds(delay);
    if (st_->sim_eff_mode == SimEffMode::Enabled && !(at < SimTime::from_seconds(st_->update_stop_time))) {
        return false;
    }
    const std::int64_t sid = state_alloc(static_cast<int>(inst()), nullptr);
    (void)op_ev_state_install(state_at(sid));
    bool ok = false;
    if (auto h = op_intrpt_schedule_self(at, RIPC_TRIGGERED_UPDATE)) {
        p.triggered_update_timer = *h;
        p.triggered_state = sid;
        ++st_->triggered_updates_scheduled;
        ok = true;
    } else {
        state_free(sid);
    }
    (void)op_ev_state_install(nullptr);
    return ok;
}

void RipV3::rte_timeout_schedule(RteEntry& e, double seconds) {
    // A timer value of 1e100 means "never schedule", which is how simulation-efficiency mode
    // disables ageing (spec 9.3).
    if (seconds >= RIPC_TIMER_INFINITY) return;
    const Ipv4Prefix key = e.prefix();
    const std::int64_t sid = state_alloc(static_cast<int>(inst()), &key);
    (void)op_ev_state_install(state_at(sid));
    const SimTime at = op_sim_time().value_or(SimTime{}) + SimTime::from_seconds(seconds);
    if (auto h = op_intrpt_schedule_self(at, RIPC_RTE_TIMEOUT)) {
        e.timer = *h;
        e.timer_state = sid;
    } else {
        state_free(sid);
    }
    (void)op_ev_state_install(nullptr);
}

void RipV3::rte_timer_initialize(RteEntry& e) {
    // The garbage-collection flag is cleared ONLY when a timer was actually pending (spec 9.3).
    if (op_ev_pending(e.timer).value_or(false)) {
        event_delete(e.timer, e.timer_state);
        e.garbage_collection_started = false;
    }
    if (!rte_entry_is_redistributed(e)) rte_timeout_schedule(e, params().timeout_val);
}

void RipV3::rte_timer_kill(RteEntry& e) { event_delete(e.timer, e.timer_state); }

void RipV3::rte_deletion_process_start(RteEntry& e) {
    event_delete(e.timer, e.timer_state);
    rte_timeout_schedule(e, params().gar_coll_val);
    e.garbage_collection_started = true;
    e.metric = RIPC_METRIC_INFINITY;
    // The entry stays in both tables, with metric 16 and an invalid next hop in IP's table, until
    // the flush timer fires (spec 9.3). The ENTRY keeps the gateway it learned the route from:
    // the invalid address is only what IP's table is handed, which is what lets a RIPv2
    // poison-reverse advertisement still carry the real next hop (spec 18.14.1).
    fib_install(e, e.next_addr, ipc_addr_invalid());
    convergence_event();
    e.route_change_flag = true;
}

void RipV3::delete_enter() {
    auto* s = static_cast<IntrptState*>(op_intrpt_state_ptr_get().value_or(nullptr));
    if (s == nullptr) return;
    current_routing_instance_ = s->routing_instance;
    const Ipv4Prefix key = s->entry;
    const bool has_entry = s->has_entry;
    state_free(s->id);
    if (!has_entry) return;
    RteEntry* e = params().rip_rte_table.find(key);
    if (e == nullptr) return;
    e->timer = Evhandle{};
    e->timer_state = -1;
    // A triggered-extension route is permanent and never ages (spec 4.14).
    if (e->permanent) return;
    if (e->garbage_collection_started) {
        ++st_->route_flushes;
        if (!log_full(LogSite::Timeouts)) {
            log_write(LogSite::Timeouts,
                      std::format("{}: the flush timer of the RIP route {} expired; the route is deleted",
                                  st_->node_name, key.to_string()));
        }
        fib_withdraw(*e);
        (void)params().rip_rte_table.erase(key);
    } else {
        ++st_->route_timeouts;
        rte_deletion_process_start(*e);
        (void)triggered_update_schedule();
        if (!log_full(LogSite::Timeouts)) {
            log_write(LogSite::Timeouts,
                      std::format("{}: the route-invalid timer of the RIP route {} expired; the route is poisoned",
                                  st_->node_name, key.to_string()));
        }
    }
}

// ---- table maintenance (spec 8.6, 8.7, 8.9) ----------------------------------------------------

void RipV3::fib_install(const RteEntry& e, Ipv4Address old_hop, std::optional<Ipv4Address> next_hop_override) {
    if (!ip_.attached()) return;
    // A redistributed route is never RIP's in IP's table (spec 8.5): IP already owns it under the
    // originating protocol. Neither installing it, nor poisoning it, nor flushing it may create
    // or remove a RIP-owned entry for that prefix (spec 18.14.2).
    if (!rte_entry_is_rip_owned_in_fib(e)) return;
    ip::RouteSpec spec;
    spec.prefix = e.prefix();
    spec.next_hop = next_hop_override.value_or(e.next_addr);
    spec.out_iface = e.intf_rcvd;
    spec.metric = static_cast<double>(e.metric);
    spec.proto = ip::RouteProto::Rip;
    spec.source_id = 0;
    spec.admin_distance = params().admin;
    // RIP keeps one next hop per prefix (spec 8.3): install the new hop, then drop the old one, so
    // the prefix never loses its owner in between and the entry never grows a second hop.
    spec.indirect_next_hop = true;
    (void)ip_.install(spec);
    if (old_hop != spec.next_hop && !old_hop.is_unspecified()) {
        (void)ip_.withdraw_next_hop(spec.prefix, old_hop, ip::RouteProto::Rip, 0);
    }
}

void RipV3::fib_withdraw(const RteEntry& e) {
    if (!ip_.attached()) return;
    if (!rte_entry_is_rip_owned_in_fib(e)) return;  // see fib_install
    (void)ip_.withdraw(e.prefix(), ip::RouteProto::Rip, 0);
}

RteEntry* RipV3::rte_new_entry_add(Ipv4Address dest, Ipv4Address mask, Ipv4Address next_hop, int metric,
                                   bool permanent, int update_version, std::int32_t table_index,
                                   const ip::Iface* iface, bool redistributed) {
    ProcessParams& p = params();
    // The convergence statistic is suppressed while FIRST_UPDATE is true, which keeps the initial
    // load of connected routes out of the measurement (spec 8.6).
    if (!p.first_update) convergence_event();
    RteEntry e;
    e.intf_rcvd = table_index;
    e.dest_net_addr = dest;
    e.next_addr = next_hop;
    e.metric = metric;
    e.permanent = permanent;
    e.dest_net_smask = mask;
    if (iface != nullptr) e.intf_name = iface->name;
    // The tag argument is ignored by the reference too: it is derived from the update version
    // (spec 8.6, 18.6).
    e.route_tag = update_version == static_cast<int>(VersionMode::RIPv1) ? RIPC_INVAL_TAG : RIPC_VAL_TAG;
    const bool importing = st_->export_import == kExportImportImport;
    if (!importing) e.route_change_flag = true;
    // The insert REPLACES an entry that already holds this prefix, destroying its timer handle
    // with it. Cancel that event first, or it fires later against the fresh entry and poisons a
    // healthy route (spec 8.6, 18.12s). The hop it pointed at is handed to `fib_install` so the
    // prefix never keeps two next hops either.
    const Ipv4Prefix key = e.prefix();
    Ipv4Address old_hop{};
    if (RteEntry* old = p.rip_rte_table.find(key); old != nullptr) {
        event_delete(old->timer, old->timer_state);
        old_hop = old->next_addr;
    }
    RteEntry* ins = p.rip_rte_table.insert(std::move(e));
    if (ins == nullptr) return nullptr;
    if (!importing) {
        if (metric != 0 && !redistributed && !permanent) rte_timer_initialize(*ins);
        if (metric == 0) rte_timer_kill(*ins);
    }
    // A redistributed route is not added to IP's table: IP already owns it under the originating
    // protocol (spec 8.5).
    if (!redistributed) fib_install(*ins, old_hop);
    return ins;
}

void RipV3::rte_entry_update(RteEntry& e, Ipv4Address next_hop, int metric, bool permanent, const ip::Iface* iface,
                             const RteUpdate& u, std::int32_t intf_index) {
    ProcessParams& p = params();
    const Ipv4Address new_mask = u.update_version == static_cast<int>(VersionMode::RIPv1)
                                     ? rip_smask_select(iface, u.dest_net_addr)
                                     : u.dest_net_smask;
    // The fix for a route a failure already removed from IP's table while leaving it poisoned in
    // RIP's (spec 8.7).
    // The probe asks whether IP has an entry for this prefix AT RIP'S OWN administrative
    // distance (spec 8.7): that is what tells "a failure removed my route" apart from "another
    // protocol owns this prefix now". A better-distance owner means RIP has no entry, so the
    // route is deleted and re-added rather than updated in place (spec 18.14.3).
    const ip::RouteEntry* ip_route =
        ip_.attached() ? ip_.fib().find(Ipv4Prefix{u.dest_net_addr,
                                                   Ipv4Prefix::mask_length(e.dest_net_smask).value_or(32u)})
                       : nullptr;
    const bool ip_has_entry = ip_route != nullptr && ip_route->admin_distance == p.admin;
    const bool should_add = e.metric == RIPC_METRIC_INFINITY && !ip_has_entry;
    if (e.dest_net_smask == new_mask && !should_add) {
        convergence_event();
        const Ipv4Address old_hop = e.next_addr;
        e.intf_rcvd = intf_index;
        e.next_addr = next_hop;
        e.metric = metric;
        e.permanent = permanent;
        if (iface != nullptr) e.intf_name = iface->name;
        fib_install(e, old_hop);
        if (metric != 0) {
            e.route_change_flag = true;
            if (!permanent) rte_timer_initialize(e);
        }
        if (metric == 0) rte_timer_kill(e);
        return;
    }
    // Delete and re-add. Spec 18.12a/d: the IP-side delete uses the entry's OWN prefix, not the
    // advertised address with the stored mask, which is what leaves a stale entry behind in the
    // reference.
    const Ipv4Prefix old_key = e.prefix();
    event_delete(e.timer, e.timer_state);
    const RteEntry copy = e;
    fib_withdraw(copy);
    (void)p.rip_rte_table.erase(old_key);
    (void)rte_new_entry_add(u.dest_net_addr, new_mask, next_hop, metric, permanent, u.update_version, intf_index,
                            iface, false);
}

// spec 8.9: IP asks RIP to re-install its route when the current owner of a prefix withdraws.
// Our version null-checks the entry (18.12b) and uses the entry's own mask (18.12a).
bool RipV3::route_install_hook(Ipv4Prefix prefix) {
    const std::size_t k = st_->global_routing_instance_index;
    if (k >= st_->processes.size()) return false;
    ProcessParams& p = st_->processes[k];
    RteEntry* e = p.rip_rte_table.lookup(prefix.network(), prefix.mask(), p.version == VersionMode::RIPv1);
    if (e == nullptr) return false;
    if (!rte_entry_is_rip_owned_in_fib(*e)) return false;  // see fib_install
    ip::RouteSpec spec;
    spec.prefix = st_->deviations.opnet_rip_install_mask
                      ? Ipv4Prefix{e->dest_net_addr, e->dest_net_addr.classful_prefix_length()}
                      : e->prefix();
    spec.next_hop = e->next_addr;
    spec.out_iface = e->intf_rcvd;
    spec.metric = static_cast<double>(e->metric);
    spec.proto = ip::RouteProto::Rip;
    spec.source_id = 0;
    spec.admin_distance = p.admin;
    spec.indirect_next_hop = true;
    const ip::AddResult r = ip_.install(spec);
    return r.outcome != ip::AddOutcome::Rejected;
}

}  // namespace netlab::rip
