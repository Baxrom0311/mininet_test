// spec-bgp.md section 3, 6.1, 12.4 and 12.5: the speaker's executives.
#include <algorithm>
#include <format>

#include "netlab/bgp/processes.hpp"
#include "netlab/process/kp.hpp"

namespace netlab::bgp {

using namespace netlab::process;
using namespace netlab::process::kp;

namespace detail {
std::optional<BgpSetup> take_setup(ObjId module);
void publish_runtime(ObjId module, SpeakerRuntime* rt);
}  // namespace detail

namespace {

// The TCP status/data ICI fields (6.2). The open indication spells the connection id with a
// space; the data and status indications use an underscore.
constexpr std::string_view kIciConnId = "conn_id";
constexpr std::string_view kIciOpenConnId = "conn id";
constexpr std::string_view kIciStatus = "status";
constexpr std::string_view kIciRemAddr = "rem addr";
constexpr std::string_view kIciAcceptStatus = "accept status";
constexpr std::string_view kIciPacketCount = "packet count";

TcpConnStatus status_from_ici(const packet::Ici& ici) {
    const auto v = ici.get_int(kIciStatus);
    if (!v) return TcpConnStatus::None;
    switch (static_cast<int>(*v)) {
        case tcp::TCPC_IND_SEG_FWD: return TcpConnStatus::OpenRequested;
        case tcp::TCPC_IND_ESTAB: return TcpConnStatus::Established;
        case tcp::TCPC_IND_CLOSED: return TcpConnStatus::Closed;
        case tcp::TCPC_IND_ABORTED: return TcpConnStatus::Aborted;
        case tcp::TCPC_IND_FIN_RECEIVED: return TcpConnStatus::FinReceived;
        default: return TcpConnStatus::None;
    }
}

}  // namespace

Bgp::~Bgp() {
    *alive_ = false;
    detail::publish_runtime(module_, nullptr);
}

// ---- conditions ---------------------------------------------------------------------------------

bool Bgp::is_disabled() const { return rt_ != nullptr && rt_->disabled; }

bool Bgp::import_table() const {
    if (rt_ == nullptr || rt_->disabled) return false;
    // A remote interrupt with the import code, and the simulation-wide flag says "import".
    return op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Remote &&
           op_intrpt_code().value_or(-1) == IP_IMPORT_TABLE && rt_->local.sim.import_rte_table;
}

bool Bgp::enabled() const { return rt_ != nullptr && !rt_->disabled && !import_table(); }

bool Bgp::bgp_start() const {
    const IntrptType t = op_intrpt_type().value_or(IntrptType::Invalid);
    if (t == IntrptType::Self && op_intrpt_code().value_or(0) == BGPC_PROCESS_START) return true;
    if (t != IntrptType::Recover) return false;
    const double start = rt_ != nullptr ? rt_->local.router.start_time : 0.0;
    // STRICTLY later than the start time: a recovery interrupt that lands exactly at it takes
    // Init_too's default self-loop, and the `BGPC_PROCESS_START` self interrupt is what starts
    // BGP, one event later (3.2).
    return op_sim_time_sec().value_or(0.0) > start && op_intrpt_source().value_or(kInvalidObjId) == node_;
}

bool Bgp::ip_rte_ind() const {
    const IntrptType t = op_intrpt_type().value_or(IntrptType::Invalid);
    if (t != IntrptType::Process && t != IntrptType::Remote) return false;
    if (op_intrpt_code().value_or(0) != IPC_EXT_RTE_REMOTE_INTRPT_CODE) return false;
    return rt_ == nullptr || !rt_->local.sim.import_rte_table;
}

bool Bgp::bgp_child_ind() const {
    return op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Process &&
           op_intrpt_code().value_or(0) != IPC_EXT_RTE_REMOTE_INTRPT_CODE;
}

bool Bgp::tcp_open_ind() const {
    return op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Remote &&
           op_intrpt_code().value_or(-1) == tcp::TCPC_IND_CONNECT_REQUEST;
}

bool Bgp::tcp_intrpt() const {
    return op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Remote &&
           op_intrpt_code().value_or(-1) == tcp::TCPC_IND_NONE;
}

bool Bgp::tcp_pk_rcvd() const {
    return op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Stream;
}

bool Bgp::bgp_message() const {
    return num_pkts_ != 0 && shared_intrpt_info_.msg_type != PacketType::Update;
}

bool Bgp::update_rcvd() const {
    return num_pkts_ != 0 && shared_intrpt_info_.msg_type == PacketType::Update;
}

bool Bgp::processing_done() const { return num_pkts_ == 0; }

bool Bgp::node_failure() const { return op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Fail; }

bool Bgp::restart() const {
    return op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Self &&
           op_intrpt_code().value_or(0) == BGPC_RECOVERY_WAIT_EXPIRY;
}

bool Bgp::fast_external_fallover() const {
    return op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::Remote &&
           op_intrpt_code().value_or(0) < IPC_OBSERVER_INTRPT_LIMIT;
}

// ---- Init ---------------------------------------------------------------------------------------

void Bgp::init_enter() {
    module_ = op_id_self().value_or(kInvalidObjId);
    node_ = op_id_parent(module_).value_or(kInvalidObjId);
    rt_ = std::make_unique<SpeakerRuntime>();
    if (auto s = detail::take_setup(module_)) rt_->setup = std::move(*s);
    const BgpConfig& cfg = rt_->setup.config;
    LocalSystemInfo& local = rt_->local;
    local.as_number = rt_->setup.as_number;
    local.my_bgp_identifier = rt_->setup.router_id;
    local.confed_id = cfg.router.confed_id;
    local.confed_peers = cfg.router.confed_peers;
    local.cluster_id = cfg.router.cluster_id;
    local.router = cfg.router;
    local.sim = cfg.sim;
    local.deviations = cfg.deviations;
    local.community_lists = cfg.community_lists;
    local.path_lists = cfg.path_lists;
    local.mpls_enabled = rt_->setup.mpls_enabled;
    if (const AddrFamilyConfig* af = cfg.family_of(AddrFamily::Ipv4); af != nullptr) {
        local.admin_distance = af->admin_weight_ebgp;
        local.ibgp_admin_distance = af->admin_weight_ibgp;
    }
    local.loc_rib.owner_as_number = local.as_number;
    local.loc_rib.ibgp_admin = local.ibgp_admin_distance;
    local.policy_engine = &rt_->policy;
    register_policy_callbacks(rt_->policy, local.policy_context());
    local.stats = &rt_->stats;
    local.clock = [] { return op_sim_time().value_or(SimTime{}); };
    // 19.6: both jitters draw from this process's own RNG stream, in a fixed order, so the draw
    // sequence does not depend on which thread ran.
    Process* self_proc = this;
    local.uniform = [self_proc](double limit) { return self_proc->rng().uniform01() * limit; };
    const std::vector<BgpSetup::InterfaceAddr> ifaces = rt_->setup.interfaces;
    local.is_local_interface = [ifaces](const MpPrefix& p) {
        if (p.family != AddrFamily::Ipv4) return false;
        return std::any_of(ifaces.begin(), ifaces.end(),
                           [&p](const BgpSetup::InterfaceAddr& n) { return n.address == p.v4; });
    };
    // 9.9 / 12.4: without the IP module the interface table is what answers "is this address
    // reachable" -- a directly connected address is, anything else is not. `init_exit` replaces
    // this with the real FIB lookup once `RouteApi` is attached.
    local.next_hop_reachable = [ifaces](const Addr& a) {
        if (!a.is_valid) return false;
        const netaddr::Ipv4Address v4 = a.family == AddrFamily::Ipv6 ? a.embedded_v4() : a.v4;
        return std::any_of(ifaces.begin(), ifaces.end(),
                           [v4](const BgpSetup::InterfaceAddr& n) { return n.network().contains(v4); });
    };
    SpeakerRuntime* rt = rt_.get();
    local.convergence_hook = [rt] { ++rt->convergence_events; };
    local.loc_rib.set_convergence_hook([rt] { ++rt->convergence_events; });
    local.install_into_ip = [this](const LocalSystemInfo::IpUpdate& u) { install_route(u); };

    (void)rt_->stats.register_all();
    // 3.2: `disabled` comes only from the router-id / interface-count test, never from the
    // `Status` attribute.
    rt_->disabled = rt_->setup.router_id.is_unspecified() || rt_->setup.interface_count == 0;
    detail::publish_runtime(module_, rt_.get());
    // The node's protocol registry record, which `ip_dispatch` looks up.
    (void)oms::oms_pr_process_register(node_, module_, self(), "bgp");
    (void)oms::oms_pr_attr_set(self(), "protocol", AttrValue{std::string("bgp")});
    // Until Create_Connection runs, a node failure must not reach BGP (3).
    (void)op_intrpt_disable(OPC_INTRPT_FAIL, -1);
    (void)op_intrpt_disable(OPC_INTRPT_RECOVER, -1);
    if (!rt_->disabled) {
        (void)op_intrpt_schedule_self(SimTime::from_seconds(local.router.start_time), BGPC_PROCESS_START);
    }
}

void Bgp::init_exit() {
    if (rt_ == nullptr || rt_->disabled) return;
    // 6: the application registration, which keeps the handle for every later TCP call.
    (void)rt_->tcp.attach();
    if (rt_->setup.use_route_api) {
        rt_->route_api = ip::RouteApi::attach(node_);
        if (rt_->route_api.attached()) {
            SpeakerRuntime* rt = rt_.get();
            // 14.5: eBGP and iBGP routes are distinct route sources in IP's table.
            (void)rt_->route_api.register_routing_process(ip::RouteProto::Bgp, rt->local.as_number);
            (void)rt_->route_api.register_routing_process(ip::RouteProto::Ibgp, rt->local.as_number);
            rt->local.igp.lookup = [rt](netaddr::Ipv4Address a) {
                IgpMetricQuery::Entry e;
                const ip::RouteEntry* r = rt->route_api.fib().match(a);
                if (r == nullptr) return e;
                e.found = true;
                e.least_cost = r->hops.empty() ? 0 : r->hops.front().metric;
                e.source_is_bgp = r->proto == ip::RouteProto::Bgp || r->proto == ip::RouteProto::Ibgp;
                if (!r->hops.empty()) e.first_hop = r->hops.front().addr;
                return e;
            };
            rt->local.next_hop_reachable = [rt](const Addr& a) {
                if (!a.is_valid) return false;
                const netaddr::Ipv4Address v4 = a.family == AddrFamily::Ipv6 ? a.embedded_v4() : a.v4;
                return rt->route_api.fib().match(v4) != nullptr;
            };
            rt->local.fib_last_update = [rt] { return rt->route_api.fib().last_update(); };
            rt_->route_api.subscribe_events(module_);
        }
    }
}

void Bgp::rtr_id_log() {
    if (rt_ != nullptr) rt_->local.log(LogKind::NoRtrId, "BGP cannot start: the node has no router id");
}

void Bgp::disabled_enter() {}

void Bgp::install_route(const LocalSystemInfo::IpUpdate& u) {
    if (rt_ == nullptr || !rt_->route_api.attached()) return;
    const auto proto_of = [this](const RteEntryPtr& e) {
        return route_proto_of(*e, rt_->local.ibgp_admin_distance);
    };
    if (u.del && u.old_rte) {
        (void)rt_->route_api.withdraw(u.old_rte->dest_prefix.as_v4(), proto_of(u.old_rte),
                                      rt_->local.as_number);
    }
    if ((u.add || u.update) && u.new_rte) {
        ip::RouteSpec spec;
        spec.prefix = u.new_rte->dest_prefix.as_v4();
        const Addr& nh = u.new_rte->attrs().next_hop;
        spec.next_hop = nh.family == AddrFamily::Ipv6 ? nh.embedded_v4() : nh.v4;
        spec.metric = static_cast<double>(u.new_rte->attrs().multi_exit_disc);
        spec.proto = proto_of(u.new_rte);
        spec.source_id = rt_->local.as_number;
        spec.admin_distance = static_cast<std::uint32_t>(u.new_rte->admin);
        spec.indirect_next_hop = true;
        (void)rt_->route_api.install(spec);
    }
}

// ---- Create_Connection --------------------------------------------------------------------------

void Bgp::create_connection_enter() {
    if (rt_ == nullptr) return;
    LocalSystemInfo& local = rt_->local;
    (void)external_networks_read(local, rt_->setup.config);
    arm_periodic_scan();
    passive_transport_conn_open();
    create_children();
    // Last, so NODE_FAILURE and RECOVERY cannot fire before BGP has started (3).
    (void)op_intrpt_enable(OPC_INTRPT_FAIL, -1);
    (void)op_intrpt_enable(OPC_INTRPT_RECOVER, -1);
    rt_->state = SpeakerState::Active;
}

void Bgp::passive_transport_conn_open() {
    if (rt_ == nullptr || !rt_->tcp.attached()) return;
    tcp::TcpApi::OpenOptions o;
    o.local_port = BGPC_TCP_RESERVED_PORT;
    o.rem_port = tcp::TCPC_PORT_UNSPEC;
    if (auto c = rt_->tcp.open(/*active=*/false, o)) rt_->passive = *c;
    ++rt_->passive_rearms;
}

void Bgp::arm_periodic_scan() {
    if (rt_ == nullptr) return;
    // 12.4: disabled entirely in simulation-efficiency mode.
    if (rt_->local.sim.sim_efficiency_enabled) return;
    const double period = rt_->local.router.scan_time;
    if (period <= 0) return;
    rearm_scan(period);
}

// 5.5: the MRAI send event. The reference schedules a PROCEDURE call, whose callback does the
// delayed work and then invokes the child -- which therefore sees a procedure interrupt with no
// argument memory and routes it to the new-route-indication handler (5.5, 4.15). A scheduled
// process interrupt would not do: in `IDLE` a process interrupt carrying the scan code would read
// as RECOVERY and wake a session that nothing had revived.
void Bgp::install_mrai_hook(const ConnInfoPtr& conn) {
    std::weak_ptr<ConnInfo> weak = conn;
    auto alive = alive_;
    conn->ensure_mrai_event = [weak, alive](SimTime at) {
        (void)op_intrpt_schedule_call(
            at, 0,
            [weak, alive](void*) {
                if (!*alive) return;
                const ConnInfoPtr c = weak.lock();
                if (!c || !c->bgp_connection_prohandle.valid()) return;
                // The deadline can arrive long after the session went down. The child is only
                // invoked while the session is ESTABLISHED: every other state has no transition
                // for a bare procedure interrupt, and the delayed route does not need one either
                // -- a session that comes up again dumps the whole Loc-RIB from scratch, and the
                // held route's deadline is by then in the past, so the dump is not delayed (5.5).
                if (c->bgp_connection_state != ConnState::Established) return;
                (void)op_pro_invoke(c->bgp_connection_prohandle, nullptr);
            },
            nullptr);
    };
}

void Bgp::create_children() {
    if (rt_ == nullptr) return;
    LocalSystemInfo& local = rt_->local;
    const BgpConfig& cfg = rt_->setup.config;
    for (std::size_t row = 0; row < cfg.neighbors.size(); ++row) {
        const NeighborConfig& nbr = cfg.neighbors[row];
        if (nbr.address.is_unspecified()) {
            local.log(LogKind::AttemptToCreateBadConnection, std::format("row {}", row));
            continue;
        }
        if (local.conn_by_address(Addr::v4_of(nbr.address)) != nullptr) {
            local.log(LogKind::AttemptToCreateDuplicateConnection,
                      std::format("{} row {}", nbr.address.to_string(), row));
            continue;
        }
        auto conn = std::make_shared<ConnInfo>();
        conn->local_info = &local;
        conn->adj_local_rib = &local.loc_rib;
        conn->config_row = row;
        conn->neighbor_ip_address = Addr::v4_of(nbr.address);
        conn->neighbor_as_number =
            nbr.remote_as == BGPC_AS_NUM_UNASSIGNED ? BGPC_DEFAULT_AS_NUMBER : nbr.remote_as;
        if (nbr.remote_as == BGPC_AS_NUM_UNASSIGNED) local.log(LogKind::UnassignedRemoteAsNumber);
        conn->bgp_connection_type = connection_type_set(local, conn->neighbor_as_number);
        conn->hold_timer_value = effective_hold_timer(local.router, nbr);
        conn->keepalive_timer_sec = effective_keepalive_timer(local.router, nbr);
        conn->connect_retry_timer_value = local.router.connect_retry_timer;
        conn->fast_external_fallover = local.router.fast_external_fallover;
        conn->peer_id = rt_->next_peer_id++;
        conn->locally_initiated = true;
        if (nbr.allow_own_as_number) conn->flags |= BGPC_CONN_FLAG_ALLOW_AS_IN;
        if (nbr.as_override) conn->flags |= BGPC_CONN_FLAG_AS_OVERRIDE;
        if (!update_source_unset(nbr.update_source)) {
            if (auto a = netaddr::Ipv4Address::parse(nbr.update_source)) {
                conn->update_source_addr = Addr::v4_of(*a);
            } else {
                local.log(LogKind::InvalidUpdateSource, nbr.update_source);
            }
        }
        if (nbr.route_file != kRouteFileNotUsed) {
            conn->route_file_name = nbr.route_file;
            local.external_as_node = true;
        }
        conn->neighbor_site_vrf_name = nbr.routing_instance;
        for (const NeighborAfConfig& af_cfg : nbr.families) {
            auto af = std::make_unique<ConnAddrFamilyInfo>();
            af->family = af_cfg.family;
            af->weight = af_cfg.weight;
            af->filters = af_cfg.filters;
            af->default_originate_policy = af_cfg.default_originate_policy;
            af->mrai_timer_value = effective_mrai(local.router, &af_cfg, conn->bgp_connection_type);
            af->flags = send_community_flags(af_cfg.send_community == SendCommunity::NotConfigured
                                                 ? local.router.send_community
                                                 : af_cfg.send_community);
            if (next_hop_self_enabled(nbr, &af_cfg)) af->flags |= BGPC_CONN_AF_FLAG_NHS;
            if (af_cfg.rr_client) af->flags |= BGPC_CONN_AF_FLAG_RR_CLIENT;
            if (af_cfg.client_to_client_reflection && local.router.client_to_client_reflection) {
                af->flags |= BGPC_CONN_AF_FLAG_CLI_TO_CLI_REFL;
            }
            if (af_cfg.default_originate) af->flags |= BGPC_CONN_AF_FLAG_DIO;
            conn->af_info_array[static_cast<std::size_t>(af_cfg.family)] = std::move(af);
        }
        if (conn->af(AddrFamily::Ipv4) == nullptr) {
            // 15.2: an IPv4 family is required; the reference logs and carries on.
            local.log(LogKind::NoIpv4AddrFamily, nbr.address.to_string());
            auto af = std::make_unique<ConnAddrFamilyInfo>();
            af->family = AddrFamily::Ipv4;
            af->mrai_timer_value = effective_mrai(local.router, nullptr, conn->bgp_connection_type);
            af->flags = send_community_flags(local.router.send_community);
            // No per-family attribute exists for this synthesised family, so the neighbour-level
            // value is the only one that can resolve (11.3).
            if (next_hop_self_enabled(nbr, nullptr)) af->flags |= BGPC_CONN_AF_FLAG_NHS;
            if (local.router.client_to_client_reflection) af->flags |= BGPC_CONN_AF_FLAG_CLI_TO_CLI_REFL;
            conn->af_info_array[static_cast<std::size_t>(AddrFamily::Ipv4)] = std::move(af);
        }
        install_mrai_hook(conn);
        auto h = op_pro_create(BgpConn::kModelName, conn.get());
        if (h) {
            conn->bgp_connection_prohandle = *h;
            local.conn_list.push_back(conn);
            ++rt_->children_created;
            // Invoke it once with no argument memory so it runs its Init state.
            (void)op_pro_invoke(*h, nullptr);
        }
    }
    if (local.is_route_reflector()) {
        const bool any_client = std::any_of(local.conn_list.begin(), local.conn_list.end(),
                                            [](const ConnInfoPtr& c) { return c->is_rr_client(AddrFamily::Ipv4); });
        if (!any_client) local.log(LogKind::ClientListEmpty);
    }
}

void Bgp::rearm_scan(double period) {
    if (rt_ == nullptr) return;
    auto alive = alive_;
    Bgp* self_ptr = this;
    auto cb = [alive, self_ptr, period](void*) {
        if (!*alive) return;
        self_ptr->run_scan(period);
    };
    scan_event_ = op_intrpt_schedule_call(op_sim_time().value_or(SimTime{}) + SimTime::from_seconds(period),
                                          BGPC_SCAN_NEIGHBOR_DOWN, cb, nullptr)
                      .value_or(Evhandle{});
}

// 12.4: the early-out. The reference compares the IP route table's `last_update_time` with
// `now - scan_period`, so a quiet network costs one comparison per period: nothing is re-read and
// no session is revived in a period in which IP's table did not change. A node with no route
// table at all -- the unit-test harness, or a `BgpSetup` without `use_route_api` -- has no such
// time to compare, and the body runs.
bool Bgp::fib_changed_recently(double period) const {
    if (rt_ == nullptr || !rt_->local.fib_last_update) return true;
    const SimTime now = op_sim_time().value_or(SimTime{});
    const SimTime window = SimTime::from_seconds(period);
    if (now <= window) return true;
    return rt_->local.fib_last_update() >= now - window;
}

// 12.4: one pass of the scan. It runs inside its own procedure interrupt, so a child it revives
// sees that interrupt (type Procedure, code BGPC_SCAN_NEIGHBOR_DOWN) and reads it as RECOVERY.
void Bgp::run_scan(double period) {
    if (rt_ == nullptr) return;
    LocalSystemInfo& local = rt_->local;
    ++rt_->scan_passes;
    const bool changed = fib_changed_recently(period);
    if (changed) ++rt_->scan_bodies;
    const ScanResult r = periodic_scan(local, changed, rt_->state == SpeakerState::NodeFailure);
    // The changed-metric routes go to every established neighbour with the REDISTRIBUTED peer
    // id, i.e. they are fed in exactly as a redistributed route is (12.4).
    const std::size_t n = local.new_rte_list.size();
    if (n > 0) {
        (void)new_routes_propagate(local, nullptr, n, BGPC_REDIST_ROUTE_PEER_ID);
        for (const ConnInfoPtr& c : local.conn_list) {
            if (c->bgp_connection_state != ConnState::Established) continue;
            if (c->adj_rib_out.num_new_routes == 0) continue;
            if (!c->bgp_connection_prohandle.valid()) continue;
            // Invoked DIRECTLY, inside the interrupt that caused the propagation: the child's
            // ESTABLISHED exit executives see no argument memory and route that to the
            // new-route-indication handler, so the UPDATEs go out in this same event (9.12).
            (void)op_pro_invoke(c->bgp_connection_prohandle, nullptr);
            c->unreachable_rte_list.reset();
            c->unreachable_rte_exists = false;
        }
        local.new_rte_list.erase(local.new_rte_list.begin(),
                                 local.new_rte_list.begin() + static_cast<std::ptrdiff_t>(n));
    }
    for (int peer_id : r.peers_up_again) {
        ConnInfo* c = local.conn_by_peer_id(peer_id);
        if (c == nullptr || !c->bgp_connection_prohandle.valid()) continue;
        (void)op_pro_invoke(c->bgp_connection_prohandle, nullptr);
    }
    // Irrespective of whether it scanned, it reschedules itself after another period.
    rearm_scan(period);
}

// ---- Active -------------------------------------------------------------------------------------

void Bgp::active_enter() {}

void Bgp::active_exit() {
    const IntrptType t = op_intrpt_type().value_or(IntrptType::Invalid);
    if (t == IntrptType::Stream) {
        // TCP can hand several BGP messages up in one indication; the count is in the ICI and it
        // is what drives the Receive loop (3.3).
        const packet::Ici* ici = op_intrpt_ici().value_or(nullptr);
        if (ici == nullptr) {
            num_pkts_ = 0;
            return;
        }
        transport_ici_ = *ici;
        num_pkts_ = static_cast<int>(ici->get_int(kIciPacketCount).value_or(1));
        if (num_pkts_ < 1) num_pkts_ = 1;
        return;
    }
    if (t == IntrptType::Process && op_intrpt_code().value_or(0) != IPC_EXT_RTE_REMOTE_INTRPT_CODE) {
        // A process interrupt from a child whose session went away: the code is the calling peer
        // id and the withdrawal list is already in the shared record.
        child_report(op_intrpt_code().value_or(0));
    }
}

void Bgp::child_report(int calling_peer_id) {
    if (rt_ == nullptr) return;
    LocalSystemInfo& local = rt_->local;
    ConnInfo* conn = local.conn_by_peer_id(calling_peer_id);
    if (conn == nullptr || !conn->unreachable_rte_exists) return;
    conn->unreachable_rte_exists = false;
    std::vector<MpPrefix> withdrawn =
        conn->unreachable_rte_list ? *conn->unreachable_rte_list : std::vector<MpPrefix>{};
    (void)unfeasible_routes_process(local, withdrawn, calling_peer_id);
    conn->unreachable_rte_list.reset();
    const std::size_t n = local.new_rte_list.size();
    if (n == 0 && withdrawn.empty()) return;
    if (!local.external_as_node) {
        (void)new_routes_propagate(local, &withdrawn, n, calling_peer_id);
        // EVERY established connection with something pending is invoked, the calling one
        // included: it may have been given a replacement route another peer advertised (9.7).
        for (const ConnInfoPtr& c : local.conn_list) {
            if (c->bgp_connection_state != ConnState::Established) continue;
            if (c->adj_rib_out.num_new_routes == 0 && !c->unreachable_rte_exists) continue;
            if (!c->bgp_connection_prohandle.valid()) continue;
            // Invoked DIRECTLY, inside the interrupt that caused the propagation: the child's
            // ESTABLISHED exit executives see no argument memory and route that to the
            // new-route-indication handler, so the UPDATEs go out in this same event (9.12).
            (void)op_pro_invoke(c->bgp_connection_prohandle, nullptr);
            c->unreachable_rte_list.reset();
            c->unreachable_rte_exists = false;
        }
    }
    local.new_rte_list.erase(local.new_rte_list.begin(),
                             local.new_rte_list.begin() + static_cast<std::ptrdiff_t>(n));
}

void Bgp::dec_num_pkts() {
    if (num_pkts_ > 0) --num_pkts_;
}

// ---- Receive ------------------------------------------------------------------------------------

void Bgp::receive_enter() {
    if (num_pkts_ <= 0) {
        // The saved transport ICI is destroyed when the loop finishes.
        transport_ici_.reset();
        return;
    }
    const int strm = op_intrpt_strm().value_or(0);
    auto pk = op_pk_get(strm);
    if (!pk) {
        num_pkts_ = 0;
        transport_ici_.reset();
        return;
    }
    cur_pk_ = std::move(*pk);
    shared_intrpt_info_.msg_pkptr = &cur_pk_;
    shared_intrpt_info_.msg_type = packet_type_of(cur_pk_).value_or(PacketType::None);
}

// ---- Data Arrival -------------------------------------------------------------------------------

void Bgp::data_arrival_enter() {
    if (rt_ == nullptr) return;
    LocalSystemInfo& local = rt_->local;
    const int conn_id =
        transport_ici_ ? static_cast<int>(transport_ici_->get_int(kIciConnId).value_or(-1)) : -1;
    ConnInfo* conn = local.conn_by_tcp_id(conn_id);
    bool continue_processing = true;
    if (conn == nullptr) {
        // 6.5: a half-closed TCP connection can still deliver data after the child died. Drop
        // the packet; do NOT abort the simulation.
        continue_processing = false;
        ++rt_->half_closed_drops;
    } else {
        rt_->stats.traffic_received(cur_pk_.size_bits(), shared_intrpt_info_.msg_type);
        ++rt_->messages_received;
        if (shared_intrpt_info_.msg_type == PacketType::Open) {
            const auto fields = open_fields_of(cur_pk_);
            const netaddr::Ipv4Address remote_bgp_id = fields ? fields->bgp_id : netaddr::Ipv4Address{};
            ConnInfo* dup = duplicate_connection_find(remote_bgp_id, conn->locally_initiated);
            if (dup != nullptr) continue_processing = collision_clear(*conn, *dup);
        }
    }
    if (!continue_processing) {
        message_destroy(cur_pk_);
        return;
    }
    (void)op_pro_invoke(conn->bgp_connection_prohandle, &shared_intrpt_info_);
    collect_child_withdrawals(*conn);
}

// 3.5
ConnInfo* Bgp::duplicate_connection_find(netaddr::Ipv4Address remote_bgp_id, bool locally_initiated) {
    if (rt_ == nullptr || remote_bgp_id.is_unspecified()) return nullptr;
    for (const ConnInfoPtr& c : rt_->local.conn_list) {
        if (!(c->neighbor_bgp_id == remote_bgp_id)) continue;
        if (c->locally_initiated == locally_initiated) continue;
        return c.get();
    }
    return nullptr;
}

bool Bgp::collision_clear(ConnInfo& neu, ConnInfo& dup) {
    if (rt_ == nullptr) return true;
    const netaddr::Ipv4Address my_id = rt_->local.my_bgp_identifier;
    if (dup.bgp_connection_state == ConnState::OpenConfirm) {
        // Strictly greater: on an exact tie the local identifier wins and the peer-initiated
        // connection is closed (3.5).
        if (dup.neighbor_bgp_id > my_id) {
            if (neu.locally_initiated) {
                // The surviving record is the peer-initiated one. Unless it has already been
                // given the configured side's settings -- which is what a neighbour AS number
                // other than the default means -- it inherits them now, so the session that
                // survives runs with the configured policy, filters, weight, MRAI and timers
                // rather than with the defaults (3.5).
                if (dup.neighbor_as_number == BGPC_DEFAULT_AS_NUMBER) policy_info_copy(neu, dup);
                dup.neighbor_ip_address = neu.neighbor_ip_address;
                neighbor_connection_close(neu);
                return false;
            }
            if (neu.neighbor_as_number == BGPC_DEFAULT_AS_NUMBER) policy_info_copy(dup, neu);
            neu.neighbor_ip_address = dup.neighbor_ip_address;
            neighbor_connection_close(dup);
            return true;
        }
        if (neu.locally_initiated) {
            neighbor_connection_close(dup);
            return true;
        }
        neighbor_connection_close(neu);
        return false;
    }
    if (dup.bgp_connection_state == ConnState::Established) {
        // The newer connection always loses against an established one.
        if (neu.locally_initiated) {
            if (dup.neighbor_as_number == BGPC_DEFAULT_AS_NUMBER) policy_info_copy(neu, dup);
            dup.neighbor_ip_address = neu.neighbor_ip_address;
        }
        neighbor_connection_close(neu);
        return false;
    }
    // Any other state: not a real collision. RFC 4271 would also resolve one in OpenSent.
    return true;
}

void Bgp::neighbor_connection_close(ConnInfo& conn) {
    if (!conn.bgp_connection_prohandle.valid()) return;
    (void)op_intrpt_schedule_process(conn.bgp_connection_prohandle, op_sim_time().value_or(SimTime{}),
                                     BGPC_DUPLICATE_CONN_CLOSE);
}

void Bgp::neighbor_connection_delete(int tcp_conn_id) {
    if (rt_ == nullptr) return;
    auto& list = rt_->local.conn_list;
    for (auto it = list.begin(); it != list.end(); ++it) {
        if ((*it)->tcp_connection_id != tcp_conn_id) continue;
        if ((*it)->bgp_connection_prohandle.valid()) {
            (void)op_pro_destroy((*it)->bgp_connection_prohandle);
            ++rt_->children_destroyed;
        }
        list.erase(it);
        return;
    }
}

void Bgp::neighbor_connection_delete(const ConnInfo* which) {
    if (rt_ == nullptr || which == nullptr) return;
    auto& list = rt_->local.conn_list;
    for (auto it = list.begin(); it != list.end(); ++it) {
        if (it->get() != which) continue;
        if ((*it)->bgp_connection_prohandle.valid()) {
            (void)op_pro_destroy((*it)->bgp_connection_prohandle);
            ++rt_->children_destroyed;
        }
        list.erase(it);
        return;
    }
}

// The withdrawals a child parked in the shared record, and the propagation that follows (3.4).
void Bgp::collect_child_withdrawals(ConnInfo& conn) {
    if (rt_ == nullptr) return;
    LocalSystemInfo& local = rt_->local;
    std::vector<MpPrefix> withdrawn;
    bool had_withdrawals = false;
    if (conn.unreachable_rte_exists && conn.unreachable_rte_list) {
        withdrawn = *conn.unreachable_rte_list;
        had_withdrawals = true;
        (void)unfeasible_routes_process(local, withdrawn, conn.peer_id);
        conn.unreachable_rte_exists = false;
        conn.unreachable_rte_list.reset();
    }
    propagate_after_child(conn, had_withdrawals ? &withdrawn : nullptr);
}

void Bgp::propagate_after_child(ConnInfo& conn, std::vector<MpPrefix>* withdrawn) {
    if (rt_ == nullptr) return;
    LocalSystemInfo& local = rt_->local;
    (void)absorb_new_routes(local, conn);
    const std::size_t n = local.new_rte_list.size();
    const bool anything = n > 0 || (withdrawn != nullptr && !withdrawn->empty());
    if (!anything) return;
    // 14.3: an external-AS stub never propagates received routes onward.
    if (!local.external_as_node) {
        (void)new_routes_propagate(local, withdrawn, n, conn.peer_id);
        // EVERY established connection with something pending is invoked, the source one
        // included: it may have been given a replacement route another peer advertised (9.7).
        for (const ConnInfoPtr& c : local.conn_list) {
            if (c->bgp_connection_state != ConnState::Established) continue;
            if (c->adj_rib_out.num_new_routes == 0 && !c->unreachable_rte_exists) continue;
            if (!c->bgp_connection_prohandle.valid()) continue;
            // Invoked DIRECTLY, inside the interrupt that caused the propagation: the child's
            // ESTABLISHED exit executives see no argument memory and route that to the
            // new-route-indication handler, so the UPDATEs go out in this same event (9.12).
            (void)op_pro_invoke(c->bgp_connection_prohandle, nullptr);
            c->unreachable_rte_list.reset();
            c->unreachable_rte_exists = false;
        }
    }
    // The entries stay referenced by the route tables, so only the list is drained.
    local.new_rte_list.erase(local.new_rte_list.begin(),
                             local.new_rte_list.begin() + static_cast<std::ptrdiff_t>(n));
}

// ---- Update Message -----------------------------------------------------------------------------

void Bgp::update_message_enter() {
    if (rt_ == nullptr) return;
    LocalSystemInfo& local = rt_->local;
    const int conn_id =
        transport_ici_ ? static_cast<int>(transport_ici_->get_int(kIciConnId).value_or(-1)) : -1;
    ConnInfo* conn = local.conn_by_tcp_id(conn_id);
    if (conn == nullptr) {
        // The same tolerance as 6.5.
        ++rt_->half_closed_drops;
        message_destroy(cur_pk_);
        return;
    }
    rt_->stats.traffic_received(cur_pk_.size_bits(), PacketType::Update);
    ++rt_->messages_received;
    (void)op_pro_invoke(conn->bgp_connection_prohandle, &shared_intrpt_info_);
    collect_child_withdrawals(*conn);
}

// ---- Open Indication ----------------------------------------------------------------------------

void Bgp::open_indication_enter() {
    if (rt_ == nullptr) return;
    LocalSystemInfo& local = rt_->local;
    packet::Ici* ici = op_intrpt_ici_mut().value_or(nullptr);
    if (ici == nullptr) return;  // the reference treats a missing ICI as fatal
    const auto rem_raw = ici->get_uint(kIciRemAddr);
    const int conn_id = static_cast<int>(ici->get_int(kIciOpenConnId).value_or(-1));
    if (!rem_raw) return;
    const Addr remote = Addr::v4_of(netaddr::Ipv4Address{static_cast<std::uint32_t>(*rem_raw)});
    if (local.conn_by_tcp_id(conn_id) != nullptr) return;  // already known
    ConnInfo* dup = local.conn_by_address(remote);
    if (dup == nullptr) {
        // An inbound session is accepted only from an address already configured as a
        // neighbour; there is no "listen to anybody" mode (3.6).
        (void)ici->rec_shared_mut().set_int(kIciAcceptStatus, tcp::TCPC_IND_CONNXN_REJECT);
        local.log(LogKind::UnmatchedConnectionRequestReceived, remote.to_string());
        ++rt_->open_indications_rejected;
        return;
    }
    auto conn = std::make_shared<ConnInfo>();
    conn->local_info = &local;
    conn->adj_local_rib = &local.loc_rib;
    conn->config_row = dup->config_row;
    conn->neighbor_ip_address = remote;
    conn->neighbor_as_number = dup->neighbor_as_number;
    conn->bgp_connection_type = dup->bgp_connection_type;
    conn->connect_retry_timer_value = dup->connect_retry_timer_value;
    conn->fast_external_fallover = dup->fast_external_fallover;
    // `bgp_neighbor_policy_info_copy`: the configured neighbour's per-family block, VRF name,
    // flags, route file, hold and keepalive timers and update source (3.6, 11.6).
    policy_info_copy(*dup, *conn);
    // A fresh id from the speaker's counter, as `bgp_ptc_mem_create` allocates one for every
    // record it builds. It must never be `conn_list.size()`: connections ARE removed (just below,
    // and in `open_confirm_enter`), so the size is not monotonic, and two live connections
    // sharing an id would make `conn_by_peer_id` answer with whichever comes first in the list --
    // silently attributing one peer's routes, withdrawals and child reports to another.
    conn->peer_id = rt_->next_peer_id++;
    if (dup->bgp_connection_state == ConnState::Idle) {
        // Otherwise the periodic scan would keep re-awakening IDLE duplicates (3.6). By
        // IDENTITY: `dup` is in hand as a pointer, and its tcp_connection_id can still be the
        // unset -1 (an active open that never got a connection), which would match whichever
        // other connection also carries -1 and destroy a healthy session instead.
        neighbor_connection_delete(dup);
    }
    conn->tcp_connection_id = conn_id;
    // The accepted connection is the listening TCB, so it carries the passive open's key; the
    // open indication itself only names the connection id (6.2).
    conn->tcp_local_key = rt_->passive.local_key;
    conn->locally_initiated = false;
    install_mrai_hook(conn);
    auto h = op_pro_create(BgpConn::kModelName, conn.get());
    if (!h) {
        (void)ici->rec_shared_mut().set_int(kIciAcceptStatus, tcp::TCPC_IND_CONNXN_REJECT);
        return;
    }
    conn->bgp_connection_prohandle = *h;
    local.conn_list.push_back(conn);
    ++rt_->children_created;
    (void)op_pro_invoke(*h, nullptr);
    // 6.1: the passive listen is single-shot; re-arm it with a procedure call at the current
    // simulated time, so at most one inbound connection can be accepted per instant.
    auto alive = alive_;
    Bgp* self_ptr = this;
    (void)op_intrpt_schedule_call(op_sim_time().value_or(SimTime{}), 0,
                                  [alive, self_ptr](void*) {
                                      if (!*alive) return;
                                      self_ptr->passive_transport_conn_open();
                                  },
                                  nullptr);
    (void)ici->rec_shared_mut().set_int(kIciAcceptStatus, tcp::TCPC_IND_CONNXN_ACCEPT);
}

// ---- Open Confirm -------------------------------------------------------------------------------

void Bgp::open_confirm_enter() {
    if (rt_ == nullptr) return;
    LocalSystemInfo& local = rt_->local;
    const packet::Ici* ici = op_intrpt_ici().value_or(nullptr);
    if (ici == nullptr) return;
    const int conn_id = static_cast<int>(ici->get_int(kIciConnId).value_or(-1));
    const TcpConnStatus st = status_from_ici(*ici);
    ConnInfo* conn = local.conn_by_tcp_id(conn_id);
    if (conn == nullptr) {
        // A failed link or node can leave TCP sending indications for connections BGP no longer
        // has; the superseded fatal-error call is deliberately not reproduced (3.7).
        transport_ici_.reset();
        return;
    }
    if (st == TcpConnStatus::Closed || st == TcpConnStatus::Aborted) {
        // The transport is gone for good. Recorded on the shared record as well as in the child,
        // so an UPDATE that the speaker's own propagation builds for this connection before the
        // child has run is destroyed rather than handed to a dead transport (6.5).
        conn->transport_gone = true;
        if (conn->bgp_connection_state != ConnState::Idle) {
            (void)op_pro_invoke(conn->bgp_connection_prohandle, nullptr);
            collect_child_withdrawals(*conn);
        }
        // The ONLY place a child is ever destroyed, and only when it is already IDLE and its
        // recorded error code is Cease (3.7).
        if (conn->bgp_connection_state == ConnState::Idle && conn->error_code == ErrorCode::Cease) {
            neighbor_connection_delete(conn_id);
        }
    } else if (st == TcpConnStatus::FinReceived) {
        // Swallowed here, so a peer's half-close never reaches the child (3.7).
    } else {
        (void)op_pro_invoke(conn->bgp_connection_prohandle, nullptr);
        collect_child_withdrawals(*conn);
    }
    transport_ici_.reset();
}

// ---- Node failure / recovery --------------------------------------------------------------------

void Bgp::node_failure_enter() {
    if (rt_ == nullptr) return;
    const IntrptType t = op_intrpt_type().value_or(IntrptType::Invalid);
    const SimTime now = op_sim_time().value_or(SimTime{});
    if (t == IntrptType::Stream) {
        // A message that was already in flight when the node went down. It is pulled off the
        // stream and destroyed, with a log entry: leaving it queued would hand it to the FSM as
        // if it were fresh once the node is back, with the wrong ICI (3.8).
        if (auto pk = op_pk_get(op_intrpt_strm().value_or(0))) message_destroy(*pk);
        rt_->local.log(LogKind::PktBeingIgnored, "received while the node is down");
        return;
    }
    if (ip_rte_ind()) {
        // An IGP route indication while the node is down is accepted exactly as in `Active`: the
        // reference's own note is that the Loc-RIB holds nothing but this router's own routes
        // here, so the decision process cannot reject it -- and the indication's payload has to
        // be freed either way (3.8).
        ext_rte_ind_active();
        return;
    }
    if (t == IntrptType::Fail) {
        // The whole body runs only on the FIRST failure (3.8). A second one, while the speaker is
        // still waiting out the first, only cancels the pending recovery-wait event: without that
        // the event would drag the speaker back to `Active` while the node is down. `failure_time`
        // is deliberately NOT moved, so the wait a later recovery computes still measures from the
        // moment the peers first lost this router.
        if (failure_time_) {
            (void)op_ev_cancel_if_pending(recovery_wait_event_);
            return;
        }
        failure_time_ = now;
        rt_->state = SpeakerState::NodeFailure;
        node_failure_ribs_purge();
        // Only a child that is not already IDLE is invoked, so an IDLE one keeps the Restart
        // timer it is sitting on (its own IDLE exit executives would stop it).
        for (const ConnInfoPtr& c : rt_->local.conn_list) {
            if (c->bgp_connection_state != ConnState::Idle && c->bgp_connection_prohandle.valid()) {
                (void)op_pro_invoke(c->bgp_connection_prohandle, nullptr);
            }
            // Both of this connection's own tables go, whatever state it was in.
            c->adj_rib_in = RteTable{RteTableType::RibIn};
            c->adj_rib_out = RteTable{RteTableType::RibOut};
        }
        return;
    }
    if (t != IntrptType::Recover) return;
    if (op_intrpt_source().value_or(kInvalidObjId) != node_) return;
    // 3.8: the dwell is MAX(failure_time + router hold time, now + 70 s) -- long enough for every
    // peer to have noticed the failure, and for the IGP to have reconverged after the recovery.
    const SimTime hold = SimTime::from_seconds(rt_->local.router.hold_timer);
    const SimTime failed = failure_time_.value_or(now);
    const SimTime at = std::max(failed + hold, now + SimTime::from_seconds(BGPC_RECOVERY_IGP_WAIT));
    recovery_wait_event_ = op_intrpt_schedule_self(at, BGPC_RECOVERY_WAIT_EXPIRY).value_or(Evhandle{});
}

// 3.8: the Loc-RIB keeps only what this router itself generated -- a `network` statement or a
// redistributed route, both of which carry a negative peer id. Every route a peer advertised is
// deleted and withdrawn from IP as well, because the peer will advertise it again when the
// session comes back, and the node must not forward on it in the meantime.
void Bgp::node_failure_ribs_purge() {
    if (rt_ == nullptr) return;
    LocalSystemInfo& local = rt_->local;
    for (std::size_t i = local.loc_rib.size(); i-- > 0;) {
        const RteEntryPtr e = local.loc_rib.at(i);
        if (e == nullptr || e->local_adv_receive_peer_id < BGPC_INITIAL_PEER_ID) continue;
        LocalSystemInfo::IpUpdate up;
        up.old_rte = e;
        up.del = true;
        if (local.install_into_ip) local.install_into_ip(up);
        (void)local.loc_rib.ith_entry_delete(i);
    }
}

// 3.8: the RESTART transition's own executive. Only an `Idle` connection is restarted, and each
// one is given a fresh identity first: no transport, no learned BGP identifier, and
// `locally_initiated` set -- the reference's reason for that last one is that a collision which
// happens afterwards would otherwise resolve against this record for ever. The child is invoked
// DIRECTLY, inside the recovery-wait interrupt, so its own `RECOVERY` condition sees that
// interrupt's type and code (4.1).
void Bgp::node_recovery_handle() {
    if (rt_ == nullptr) return;
    rt_->state = SpeakerState::Active;
    failure_time_.reset();
    passive_transport_conn_open();
    for (const ConnInfoPtr& c : rt_->local.conn_list) {
        if (c->bgp_connection_state != ConnState::Idle) continue;
        if (!c->bgp_connection_prohandle.valid()) continue;
        c->tcp_connection_id = -1;
        c->tcp_local_key = -1;
        c->transport_gone = false;
        c->neighbor_bgp_id = netaddr::Ipv4Address{};
        c->locally_initiated = true;
        (void)op_pro_invoke(c->bgp_connection_prohandle, nullptr);
    }
}

// ---- 12.5 fast external fallover ----------------------------------------------------------------

void Bgp::fast_fail_notify() {
    if (rt_ == nullptr) return;
    // Recovery notifications are ignored.
    if (op_intrpt_code().value_or(0) != IPC_INTRPT_TYPE_LINK_FAIL) return;
    const ip::FailRecEvent* ev = rt_->route_api.attached() ? &rt_->route_api.last_event() : nullptr;
    for (const ConnInfoPtr& c : rt_->local.conn_list) {
        if (!c->fast_external_fallover) continue;
        // It affects exactly one connection per observer event: the one whose next hop went
        // away. A connection that is not Established is not touched at all.
        if (c->bgp_connection_state != ConnState::Established) continue;
        if (ev != nullptr && rt_->route_api.attached()) {
            const netaddr::Ipv4Address peer = c->neighbor_ip_address.v4;
            if (rt_->route_api.fib().match(peer) != nullptr) continue;
        }
        // Invoked INSIDE the interrupt currently being handled, so the child's own
        // op_intrpt_type() is still Remote and its code is still the link-failure code.
        (void)op_pro_invoke(c->bgp_connection_prohandle, nullptr);
        collect_child_withdrawals(*c);
        break;
    }
}

// ---- the IP route indication --------------------------------------------------------------------

void Bgp::ext_rte_ind_active() {
    if (rt_ == nullptr) return;
    ip::RedistInfo* info = ip::RouteApi::redist_info_of_current_interrupt();
    if (info == nullptr) return;
    RedistRoute r;
    r.prefix = MpPrefix::of(info->rte_table_entry.prefix);
    r.metric = info->rte_table_entry.hops.empty() ? 0 : info->rte_table_entry.hops.front().metric;
    switch (info->redist_type) {
        case ip::RedistAction::Withdraw: r.action = RedistAction::Withdraw; break;
        case ip::RedistAction::Update:
        case ip::RedistAction::UpdateDirect: r.action = RedistAction::Update; break;
        case ip::RedistAction::Add: r.action = RedistAction::Add; break;
    }
    ip::Fib::redist_info_destroy(info);
    if (ext_rte_ind_handle(rt_->local, r)) {
        const std::size_t n = rt_->local.new_rte_list.size();
        if (n > 0) {
            (void)new_routes_propagate(rt_->local, nullptr, n, BGPC_REDIST_ROUTE_PEER_ID);
            for (const ConnInfoPtr& c : rt_->local.conn_list) {
                if (c->bgp_connection_state != ConnState::Established) continue;
                if (c->adj_rib_out.num_new_routes == 0) continue;
                if (!c->bgp_connection_prohandle.valid()) continue;
                (void)op_pro_invoke(c->bgp_connection_prohandle, nullptr);
                c->unreachable_rte_list.reset();
                c->unreachable_rte_exists = false;
            }
            rt_->local.new_rte_list.erase(rt_->local.new_rte_list.begin(),
                                          rt_->local.new_rte_list.begin() + static_cast<std::ptrdiff_t>(n));
        }
    }
}

void Bgp::ext_rte_ind_init_too() {
    // Before the speaker has started, an IGP route indication is absorbed: the payload is freed
    // and nothing else happens (3.2, state Init_too).
    ip::RedistInfo* info = ip::RouteApi::redist_info_of_current_interrupt();
    if (info != nullptr) ip::Fib::redist_info_destroy(info);
    if (rt_ != nullptr) rt_->state = SpeakerState::InitToo;
}

}  // namespace netlab::bgp
