#include "netlab/multicast/node.hpp"

#include <algorithm>
#include <mutex>
#include <utility>

#include "netlab/multicast/custom_mrp.hpp"
#include "netlab/multicast/igmp.hpp"
#include "netlab/multicast/pim.hpp"

namespace netlab::multicast {

using namespace netlab::process;
using namespace netlab::process::kp;

// ---- statistics ------------------------------------------------------------------------------
void write_rate(const Stathandle& h, double value) {
    if (!h.valid()) return;
    (void)op_stat_write(h, value);
    (void)op_stat_write(h, 0.0);
}

// ---- logs ------------------------------------------------------------------------------------
std::string_view to_string(LogKind k) {
    switch (k) {
        case LogKind::IgmpHostConfigWarning: return "IGMP Host/Model_Configuration_Warning";
        case LogKind::IgmpHostInternalError: return "IGMP Host/Model_Internals_Error";
        case LogKind::IgmpRouterConfigWarning: return "IGMP Router/Model_Configuration_Warning";
        case LogKind::IgmpRouterInternalError: return "IGMP Router/Model_Internals_Error";
        case LogKind::PimConfigError: return "PIM-SM/Model_Configuration_Error";
        case LogKind::PimConfigWarning: return "PIM-SM/Model_Configuration_Warning";
        case LogKind::PimInternalError: return "PIM-SM/Model_Internals_Error";
        case LogKind::PimProtocolWarning: return "PIM-SM/Model_Internals_Warning";
        case LogKind::PimResults: return "PIM-SM/Results";
        case LogKind::PimPacketDrop: return "PIM-SM/Packet Drop";
        case LogKind::IpNotification: return "IP/Notification";
    }
    return "IP/Notification";
}

void McastLog::write(LogKind k, SimTime at, std::string text) {
    std::size_t& n = written_[k];
    if (n >= kMaxEntriesPerKind) return;
    ++n;
    entries_.push_back(LogEntry{k, at, std::move(text)});
}

void McastLog::accumulate(LogKind k, std::string text) { ++pending_[{static_cast<int>(k), std::move(text)}]; }

void McastLog::flush(SimTime at) {
    for (const auto& [key, count] : pending_) {
        std::string text = key.second;
        if (count > 1) text += " (" + std::to_string(count) + " occurrences)";
        write(static_cast<LogKind>(key.first), at, std::move(text));
    }
    pending_.clear();
}

std::size_t McastLog::count(LogKind k) const {
    return static_cast<std::size_t>(std::count_if(entries_.begin(), entries_.end(),
                                                  [k](const LogEntry& e) { return e.kind == k; }));
}

std::size_t McastLog::count_text(std::string_view needle) const {
    std::size_t n = 0;
    for (const LogEntry& e : entries_)
        if (e.text.find(needle) != std::string::npos) ++n;
    return n;
}

// ---- McastNode -------------------------------------------------------------------------------
namespace {

// The three module-level registries below are written while a run is in progress -- a node
// registers its module data when its root process initialises -- and a parallel run initialises
// the nodes of different partitions on different threads, so every access takes this mutex.
// Nothing is ever iterated for a result, so the lock cannot reach one.
std::mutex& registry_mutex() {
    static std::mutex m;
    return m;
}
std::map<ObjId, McastSetup>& setups() {
    static std::map<ObjId, McastSetup> m;
    return m;
}
std::map<ObjId, McastNode*>& nodes() {
    static std::map<ObjId, McastNode*> m;
    return m;
}
std::optional<SharedRpConfig>& shared_rp() {
    static std::optional<SharedRpConfig> s;
    return s;
}

}  // namespace

void set_mcast_setup(ObjId module, McastSetup setup) {
    const std::lock_guard<std::mutex> lk(registry_mutex());
    setups()[module] = std::move(setup);
    shared_rp().reset();
}

void clear_mcast_setups() {
    const std::lock_guard<std::mutex> lk(registry_mutex());
    setups().clear();
    nodes().clear();
    shared_rp().reset();
    PimBodyStore::instance().clear();
}

const McastSetup* mcast_setup_of(ObjId module) {
    const std::lock_guard<std::mutex> lk(registry_mutex());
    const auto it = setups().find(module);
    return it == setups().end() ? nullptr : &it->second;
}

McastNode* mcast_node_of(ObjId module) {
    const std::lock_guard<std::mutex> lk(registry_mutex());
    const auto it = nodes().find(module);
    return it == nodes().end() ? nullptr : it->second;
}

std::vector<ObjId> mcast_modules() {
    const std::lock_guard<std::mutex> lk(registry_mutex());
    std::vector<ObjId> out;
    out.reserve(setups().size());
    for (const auto& [id, s] : setups()) out.push_back(id);
    return out;
}

void reset_shared_rp_config() {
    const std::lock_guard<std::mutex> lk(registry_mutex());
    shared_rp().reset();
}

SharedRpConfig shared_rp_config() {
    const std::lock_guard<std::mutex> lk(registry_mutex());
    if (shared_rp()) return *shared_rp();
    SharedRpConfig cfg;
    // One pass over every configured node, in (module objid, row index) order. OPNET fills two
    // file-static lists in process-initialisation order instead, which is not reproducible
    // across partitions (deviation 26.7).
    for (const auto& [module, setup] : setups()) {
        (void)module;
        const auto iface_addr = [&setup](std::string_view name) -> std::optional<netaddr::Ipv4Address> {
            for (const ip::Iface& f : setup.ifaces.all()) {
                if (f.name == name && f.has_address) return f.primary.addr;
            }
            return std::nullopt;
        };
        if (setup.pim.auto_rp.map_agent_status) cfg.auto_rp_agent_found = true;
        const RpReadResult a = read_candidate_rp(setup.pim.auto_rp.candidates, false, iface_addr);
        cfg.auto_rp.insert(cfg.auto_rp.end(), a.entries.begin(), a.entries.end());
        const RpReadResult b = read_candidate_rp(setup.pim.bootstrap.candidates, true, iface_addr);
        cfg.bootstrap.insert(cfg.bootstrap.end(), b.entries.begin(), b.entries.end());

        // The candidate-BSR configuration: a priority of 0 together with an unconfigured local
        // interface means "not a BSR candidate" (spec 17.3).
        const BootstrapConfig& bs = setup.pim.bootstrap;
        if (bs.bsr_priority != 0 || bs.bsr_local_interface != kNotConfigured) {
            cfg.bootstrap_support = true;
            netaddr::Ipv4Address my_bsr{};
            if (const auto parsed = netaddr::Ipv4Address::parse(bs.bsr_local_interface); parsed) {
                my_bsr = *parsed;
            } else {
                for (const ip::Iface& f : setup.ifaces.all())
                    if (f.has_address && f.primary.addr.value() > my_bsr.value()) my_bsr = f.primary.addr;
            }
            // `preferred_bsr_find`: the result is computed and then discarded by the model, and
            // the "am I the BSR" state variable is never assigned, so the election has no effect
            // beyond setting the flag above (spec 17.3).
            if (bs.bsr_priority > cfg.best_bsr_priority ||
                (bs.bsr_priority == cfg.best_bsr_priority && !address_greater(cfg.best_bsr_address, my_bsr))) {
                cfg.best_bsr_priority = bs.bsr_priority;
                cfg.best_bsr_address = my_bsr;
            }
        }
    }
    shared_rp() = std::move(cfg);
    return *shared_rp();
}

void McastNode::resize_iface_flags() {
    mcast_flags.assign(setup.ifaces.size(), 0);
    igmp_flags.assign(setup.ifaces.size(), 0);
}

bool McastNode::iface_mcast_enabled(std::int32_t i) const {
    if (i < 0 || static_cast<std::size_t>(i) >= mcast_flags.size()) return false;
    return mcast_flags[static_cast<std::size_t>(i)] != 0;
}

void McastNode::set_iface_mcast_enabled(std::int32_t i, bool on) {
    if (mcast_flags.size() < setup.ifaces.size()) mcast_flags.resize(setup.ifaces.size(), 0);
    if (i < 0 || static_cast<std::size_t>(i) >= mcast_flags.size()) return;
    mcast_flags[static_cast<std::size_t>(i)] = on ? 1 : 0;
}

bool McastNode::iface_igmp_enabled(std::int32_t i) const {
    if (i < 0 || static_cast<std::size_t>(i) >= igmp_flags.size()) return false;
    return igmp_flags[static_cast<std::size_t>(i)] != 0;
}

void McastNode::set_iface_igmp_enabled(std::int32_t i, bool on) {
    if (igmp_flags.size() < setup.ifaces.size()) igmp_flags.resize(setup.ifaces.size(), 0);
    if (i < 0 || static_cast<std::size_t>(i) >= igmp_flags.size()) return;
    igmp_flags[static_cast<std::size_t>(i)] = on ? 1 : 0;
}

const ip::Iface* McastNode::iface(std::int32_t i) const {
    if (!setup.ifaces.valid(i)) return nullptr;
    return &setup.ifaces.at(i);
}

std::optional<netaddr::Ipv4Address> McastNode::iface_addr(std::int32_t i) const {
    const ip::Iface* f = iface(i);
    if (f == nullptr || !f->has_address) return std::nullopt;
    return f->primary.addr;
}

std::int32_t McastNode::iface_by_name(std::string_view name) const {
    const auto& all = setup.ifaces.all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].name == name) return static_cast<std::int32_t>(i);
    return kIfaceUndef;
}

bool McastNode::is_local_address(netaddr::Ipv4Address a) const {
    return setup.ifaces.by_address(a) != ip::kIfaceInvalid;
}

netaddr::Ipv4Address McastNode::highest_address() const {
    netaddr::Ipv4Address best{};
    for (const ip::Iface& f : setup.ifaces.all())
        if (f.has_address && f.primary.addr.value() > best.value()) best = f.primary.addr;
    return best;
}

std::optional<std::int32_t> McastNode::directly_attached(netaddr::Ipv4Address a) const {
    const auto& all = setup.ifaces.all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const ip::Iface& f = all[i];
        if (!f.has_address || f.is_loopback()) continue;
        if (f.primary.contains(a)) return static_cast<std::int32_t>(i);
        for (const ip::AddressRange& r : f.secondary)
            if (r.contains(a)) return static_cast<std::int32_t>(i);
    }
    return std::nullopt;
}

std::optional<McastNode::NextHop> McastNode::unicast_next_hop(netaddr::Ipv4Address a) const {
    if (a.is_unspecified()) return std::nullopt;
    if (const auto own = directly_attached(a); own) return NextHop{a, *own};
    if (setup.use_ip_fib) {
        ip::RouteApi api = ip::RouteApi::attach(node);
        if (api.attached()) {
            // A constant draw: the RPF lookup wants one deterministic answer, and OPNET's own
            // recursive lookup makes its choice inside IP.
            const ip::LookupResult r = api.fib().lookup(a, [] { return 0.0; });
            if (!r.found || r.loop) return std::nullopt;
            if (!r.port.is_real()) return std::nullopt;  // Null0 / LSP / MPLS: FAILURE
            return NextHop{r.next_hop, r.port.iface};
        }
    }
    // The module's own static table: longest prefix wins, ties by insertion order.
    const McastUnicastRoute* best = nullptr;
    for (const McastUnicastRoute& r : setup.routes) {
        if (!r.prefix.contains(a)) continue;
        if (best == nullptr || r.prefix.length() > best->prefix.length()) best = &r;
    }
    if (best == nullptr) return std::nullopt;
    if (best->iface == ip::kIfaceNull0 || best->iface < 0) return std::nullopt;
    const netaddr::Ipv4Address hop = best->next_hop.is_unspecified() ? a : best->next_hop;
    return NextHop{hop, best->iface};
}

void McastNode::count_discard(DiscardReason r) {
    ++datagrams_dropped;
    ++discards[r];
}

// ---- datagram builders -----------------------------------------------------------------------
std::optional<packet::Packet> build_igmp_dgram(const IgmpMsg& m, netaddr::Ipv4Address dest) {
    auto msg = op_pk_create_fmt(fmt_name::igmp);
    if (!msg) return std::nullopt;
    if (!igmp_set(*msg, m)) return std::nullopt;
    msg->set_abstract_size(kIgmpMsgBits);
    auto dgram = op_pk_create_fmt(ip::fmt_name::dgram_v4);
    if (!dgram) return std::nullopt;
    ip::Dgram d;
    d.dest = dest;
    d.protocol = ip::proto::igmp;
    d.ttl = 1;
    d.connection_class = 0;
    d.orig_len = static_cast<std::uint32_t>(kIgmpMsgBits / 8);
    d.frag_len = d.orig_len;
    d.original_size = ip::kIpv4HeaderBits + kIgmpMsgBits;
    if (!ip::dgram_set(*dgram, d)) return std::nullopt;
    dgram->set_abstract_size(ip::dgram_own_bits(d));
    dgram->encapsulate(std::move(*msg));
    return std::move(*dgram);
}

std::optional<packet::Packet> build_pim_dgram(packet::Packet pim_pk, std::uint64_t bits, netaddr::Ipv4Address dest,
                                              std::int32_t ttl, std::uint32_t tos) {
    auto dgram = op_pk_create_fmt(ip::fmt_name::dgram_v4);
    if (!dgram) return std::nullopt;
    ip::Dgram d;
    d.dest = dest;
    d.protocol = ip::proto::pim;
    d.ttl = ttl;
    d.tos = tos;
    d.connection_class = 0;
    d.orig_len = static_cast<std::uint32_t>(bits / 8);
    d.frag_len = d.orig_len;
    d.original_size = ip::kIpv4HeaderBits + bits;
    if (!ip::dgram_set(*dgram, d)) return std::nullopt;
    dgram->set_abstract_size(ip::dgram_own_bits(d));
    pim_pk.set_abstract_size(bits);
    dgram->encapsulate(std::move(pim_pk));
    return std::move(*dgram);
}

// ---- child -> IP -----------------------------------------------------------------------------
namespace {

// A free slot of the node's slab, or a new one. A `std::deque` keeps every pointer it has ever
// handed out valid, and nothing is ever erased from it, so the pointer the pending event carries
// stays good for as long as the node lives.
DeferredSend& acquire_send_slot(McastNode& node) {
    if (!node.free_send_slots.empty()) {
        const std::size_t i = node.free_send_slots.back();
        node.free_send_slots.pop_back();
        return node.send_slab[i];
    }
    node.send_slab.emplace_back();
    DeferredSend& fresh = node.send_slab.back();
    fresh.slot = node.send_slab.size() - 1;
    return fresh;
}

void release_send_slot(McastNode& node, DeferredSend& held) {
    if (held.dgram.valid()) (void)op_pk_destroy(held.dgram);
    held.node = nullptr;
    held.sender = kInvalidProId;
    held.iface = kIfaceUndef;
    held.minor = 0;
    node.free_send_slots.push_back(held.slot);
}

void deferred_send_trampoline(void* raw) {
    auto* held = static_cast<DeferredSend*>(raw);
    if (held == nullptr || held->node == nullptr) return;
    McastNode& node = *held->node;
    node.ptc.child_pkptr = std::move(held->dgram);
    node.ptc.child_process_id = held->sender;
    node.ptc.major_port = held->iface;
    // Both halves of the out port travel with the datagram, as they do in the reference: the
    // minor port is the custom hook's, and it is 0 for every other caller (spec 21.3).
    node.ptc.minor_port = held->minor;
    // The slot is free the moment its datagram has moved into the shared memory, and it must be
    // freed before the invocation, which may hand another datagram down from inside it.
    release_send_slot(node, *held);
    (void)op_pro_invoke(node.root, nullptr);
}

}  // namespace

void child_send_dgram(McastNode& node, ProId sender, packet::Packet dgram, std::int32_t out_iface,
                      std::int32_t out_minor) {
    const auto now = op_sim_time();
    if (!now) {
        if (dgram.valid()) (void)op_pk_destroy(dgram);
        return;
    }
    DeferredSend& held = acquire_send_slot(node);
    held.node = &node;
    held.sender = sender;
    held.dgram = std::move(dgram);
    held.iface = out_iface;
    held.minor = out_minor;
    const auto ev = op_intrpt_schedule_call(*now, out_iface, &deferred_send_trampoline, &held);
    if (!ev) release_send_slot(node, held);
}

// ---- failure / recovery ----------------------------------------------------------------------
// The node events use the observer's own codes; a link event encodes the interface in the code,
// the way `sim/modules/ip` injects one from outside a run (spec 20.1, deviation 20.25 there).
namespace {
constexpr int kCodeIfaceEventBase = -40000;
constexpr int kCodeIfaceEventSpan = 4096;
constexpr int iface_event_code(std::int32_t iface, bool fail) {
    return kCodeIfaceEventBase - 2 * static_cast<int>(iface) - (fail ? 0 : 1);
}
constexpr bool is_iface_event_code(int code) {
    return code <= kCodeIfaceEventBase && code > kCodeIfaceEventBase - 2 * kCodeIfaceEventSpan;
}
constexpr std::int32_t iface_of_event_code(int code) {
    return static_cast<std::int32_t>((kCodeIfaceEventBase - code) / 2);
}
constexpr bool is_fail_event_code(int code) { return ((kCodeIfaceEventBase - code) % 2) == 0; }
}  // namespace

int fail_rec_code(FailRecEvent ev) {
    switch (ev.kind) {
        case FailRecKind::NodeFail: return ip::kCodeNodeFail;
        case FailRecKind::NodeRecover: return ip::kCodeNodeRecover;
        case FailRecKind::LinkFail: return iface_event_code(ev.iface, true);
        case FailRecKind::LinkRecover: return iface_event_code(ev.iface, false);
    }
    return 0;
}

std::optional<FailRecEvent> fail_rec_of_code(int code) {
    if (code == ip::kCodeNodeFail) return FailRecEvent{FailRecKind::NodeFail, kIfaceUndef};
    if (code == ip::kCodeNodeRecover) return FailRecEvent{FailRecKind::NodeRecover, kIfaceUndef};
    if (is_iface_event_code(code)) {
        FailRecEvent ev;
        ev.iface = iface_of_event_code(code);
        ev.kind = is_fail_event_code(code) ? FailRecKind::LinkFail : FailRecKind::LinkRecover;
        return ev;
    }
    return std::nullopt;
}

KpStatus post_fail_rec(Network& net, ObjId module, FailRecEvent ev, SimTime at) {
    return net.post_remote(module, at, fail_rec_code(ev));
}

// ---- the root process ------------------------------------------------------------------------
McastDispatch::~McastDispatch() {
    if (node_ == nullptr) return;
    const std::lock_guard<std::mutex> lk(registry_mutex());
    const auto it = nodes().find(node_->module);
    if (it != nodes().end() && it->second == node_.get()) nodes().erase(it);
}

const FsmDef& McastDispatch::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = std::string(kModelDispatch);
        d.initial = "init";
        d.states = {
            {"init", true, "init_enter", "", "reads the configuration, creates the multicast children (spec 3)"},
            {"idle", false, "", "idle_exit", "waits for a datagram, an application request or a child send"},
        };
        d.transitions = {{"init", "idle", "", "", "tr_0"}, {"idle", "idle", "", "", "tr_1"}};
        d.intrpts.begsim = true;
        d.intrpts.endsim = true;
        d.doc = "the multicast part of ip_dispatch (spec 3, 4, 5)";
        return d;
    }();
    return def;
}

void McastDispatch::bind(Binder& b) {
    b.exec("init_enter", &McastDispatch::init_enter);
    b.exec("idle_exit", &McastDispatch::idle_exit);
}

void McastDispatch::init_enter() {
    const ObjId module = op_id_self().value_or(kInvalidObjId);
    node_ = std::make_unique<McastNode>();
    node_->module = module;
    node_->node = op_id_parent(module).value_or(kInvalidObjId);
    if (const McastSetup* s = mcast_setup_of(module); s != nullptr) node_->setup = *s;
    // The attribute interface the two children publish (spec 9.2, 9.3, 15.5) is read here, once,
    // before anything in the setup has been used: an attribute set away from its declared default
    // overrides the field a scenario installed in C++.
    apply_attribute_overrides(module, node_->setup);
    node_->root = self();
    {
        const std::lock_guard<std::mutex> lk(registry_mutex());
        nodes()[module] = node_.get();
    }
    node_->resize_iface_flags();

    // The start time: one draw from `Start Time`, clamped up to 5 s (spec 3).
    node_->start_time = std::max(kMinStartTime, node_->setup.start_time);

    // The interface flags of spec 2.1. On a host the IGMP bit is a copy of the multicast bit.
    for (std::size_t i = 0; i < node_->setup.ifaces.size(); ++i) {
        const auto idx = static_cast<std::int32_t>(i);
        const ip::Iface& f = node_->setup.ifaces.at(idx);
        if (node_->is_mcast_router()) {
            node_->set_iface_mcast_enabled(idx, true);
            node_->set_iface_igmp_enabled(idx, igmp_iface_enabled(node_->setup.igmp_router, f.name));
        } else {
            node_->set_iface_mcast_enabled(idx, node_->setup.host_multicast_mode);
            node_->set_iface_igmp_enabled(idx, node_->setup.host_multicast_mode);
        }
    }

    (void)op_pro_registry_register("ip_mcast");
    (void)op_pro_registry_attr_set(self(), "protocol", AttrValue{std::string("ip_mcast")});

    node_->stats.sent = op_stat_reg(stat_name::ip_mcast_sent, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
    node_->stats.received =
        op_stat_reg(stat_name::ip_mcast_received, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
    node_->stats.dropped_pkts =
        op_stat_reg(stat_name::ip_mcast_dropped_pkts, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
    node_->stats.dropped_bits =
        op_stat_reg(stat_name::ip_mcast_dropped_bits, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});

    create_children();
    register_default_groups();
}

void McastDispatch::create_children() {
    McastNode& n = *node_;
    n.igmp_ifaces.assign(n.setup.ifaces.size(), ProHandle{});
    if (n.setup.protocol != McastProtocol::AsSpecifiedOnInterface) {
        // A node whose multicast routing protocol is not PIM-SM gets a single custom child
        // instead, standard IGMP is never instantiated and RSVP is forced off (spec 1).
        if (n.is_mcast_router()) {
            const auto h = op_pro_create(kModelCustomMrp, &n);
            if (h) {
                n.custom_mrp = *h;
                (void)op_pro_invoke(*h, nullptr);
            }
        }
        return;
    }
    if (!n.is_mcast_router()) {
        const auto h = op_pro_create(kModelIgmpHost, &n);
        if (!h) {
            n.log.write(LogKind::PimConfigError, op_sim_time().value_or(SimTime{}), "the IGMP host child could not be created");
            return;
        }
        n.igmp_host = *h;
        (void)op_pro_invoke(*h, nullptr);
        return;
    }
    // PIM-SM is created BEFORE the IGMP router processes, because each of them is handed its
    // process handle and later invokes it directly (spec 3).
    PimArg arg;
    arg.kind = PimArg::Kind::Start;
    arg.start_time = n.start_time;
    const auto pim = op_pro_create(kModelPimSm, &n);
    if (!pim) {
        n.log.write(LogKind::PimConfigError, op_sim_time().value_or(SimTime{}), "the PIM-SM child could not be created");
        return;
    }
    n.pim_sm = *pim;
    (void)op_pro_invoke(*pim, &arg);

    for (std::size_t i = 0; i < n.setup.ifaces.size(); ++i) {
        const auto idx = static_cast<std::int32_t>(i);
        if (!n.iface_igmp_enabled(idx)) continue;
        const auto h = op_pro_create(kModelIgmpRteIntf, &n);
        if (!h) continue;
        n.igmp_ifaces[i] = *h;
        IgmpIfaceArg iarg;
        iarg.iface = idx;
        iarg.address = n.iface_addr(idx).value_or(netaddr::Ipv4Address{});
        iarg.intf_name = n.setup.ifaces.at(idx).name;
        iarg.pim_sm = n.pim_sm;
        iarg.start_time = n.start_time;
        (void)op_pro_invoke(*h, &iarg);
    }
}

void McastDispatch::register_default_groups() {
    McastNode& n = *node_;
    if (n.setup.protocol != McastProtocol::AsSpecifiedOnInterface) return;
    for (std::size_t i = 0; i < n.setup.ifaces.size(); ++i) {
        const auto idx = static_cast<std::int32_t>(i);
        if (!n.iface_igmp_enabled(idx)) continue;
        (void)n.registrations.register_addr(kAllSystems, idx, kNoPort);
        if (!n.is_mcast_router()) continue;
        (void)n.registrations.register_addr(kAllRouters, idx, kNoPort);
        (void)n.registrations.register_addr(kAllPimRouters, idx, kNoPort);
    }
}

void McastDispatch::idle_exit() {
    if (node_ == nullptr) return;
    if (invoke_mode() == InvokeMode::Direct) {
        handle_child_send();
        return;
    }
    const Interrupt& in = intrpt();
    switch (in.type) {
        case IntrptType::Stream: handle_arrival(in.strm); break;
        case IntrptType::Remote: {
            if (in.ici.has_value()) {
                handle_app_request();
                break;
            }
            handle_fail_rec(in.code);
            break;
        }
        case IntrptType::EndSim: node_->log.flush(op_sim_time().value_or(SimTime{})); break;
        default: break;
    }
}

void McastDispatch::handle_child_send() {
    McastNode& n = *node_;
    if (!n.ptc.child_pkptr.has_value()) return;
    packet::Packet dgram = std::move(*n.ptc.child_pkptr);
    n.ptc.child_pkptr.reset();
    const std::int32_t port = n.ptc.major_port;
    if (!forward_out(dgram, port)) {
        if (dgram.valid()) (void)op_pk_destroy(dgram);
    }
}

bool McastDispatch::forward_out(packet::Packet& dgram, std::int32_t major_port) {
    McastNode& n = *node_;
    if (n.node_failed) return false;
    std::int32_t i = major_port;
    bool unicast = false;
    netaddr::Ipv4Address unicast_hop{};
    if (i == kUnicastSend) {
        // A child asked IP to route the datagram: a Register towards the RP or a Register-Stop
        // towards a first-hop DR (spec 19.5). The unicast table names the outgoing interface and
        // the real next hop, and the interface need not be multicast enabled.
        const auto d = ip::dgram_get(dgram);
        const auto nh = d ? n.unicast_next_hop(d->dest) : std::nullopt;
        if (!nh) {
            n.log.write(LogKind::IpNotification, op_sim_time().value_or(SimTime{}),
                        "no unicast route for a PIM message to " + (d ? d->dest.to_string() : std::string("?")));
            n.count_discard(DiscardReason::NoRouteToRendezvousPoint);
            return false;
        }
        i = nh->iface;
        unicast = true;
        unicast_hop = nh->addr;
    }
    if (i == kIfaceUndef || i == ip::kIfaceInvalid) {
        // A locally generated multicast datagram with no interface named: on a gateway it is
        // handed up to PIM-SM, otherwise interface 0 is used (spec 5.1).
        if (n.is_gateway() && n.pim_sm.valid()) {
            n.ptc.child_pkptr = std::move(dgram);
            n.ptc.major_port = ip::kIfaceInvalid;
            n.ptc.minor_port = 0;
            (void)op_pro_invoke(n.pim_sm, nullptr);
            if (n.ptc.child_pkptr.has_value()) {
                packet::Packet left = std::move(*n.ptc.child_pkptr);
                n.ptc.child_pkptr.reset();
                (void)op_pk_destroy(left);
            }
            return true;
        }
        i = 0;
    }
    const ip::Iface* f = n.iface(i);
    if (f == nullptr || (!unicast && !n.iface_mcast_enabled(i))) {
        n.log.write(LogKind::IpNotification, op_sim_time().value_or(SimTime{}),
                    "cannot forward a multicast packet out of interface " + std::to_string(i));
        n.count_discard(DiscardReason::OutgoingInterfaceNoMulticast);
        write_rate(n.stats.dropped_pkts, 1);
        write_rate(n.stats.dropped_bits, static_cast<double>(dgram.size_bits()));
        return false;
    }
    if (f->is_loopback()) {
        n.log.write(LogKind::IpNotification, op_sim_time().value_or(SimTime{}),
                    "a multicast packet may not be sent out of loopback interface " + std::to_string(i));
        n.count_discard(DiscardReason::OutgoingInterfaceNoMulticast);
        return false;
    }
    // For IPv4 the next hop written into the ARP request is the outgoing interface's SUBNET
    // BROADCAST address, not the group address (spec 5.2). `ip_arp_v4` then sends the frame to
    // the MAC broadcast address with no ARP exchange, which is why there is no
    // IP-multicast-to-Ethernet-multicast mapping in OPNET 14.5 at all.
    const netaddr::Ipv4Address next_hop = unicast ? unicast_hop : f->primary.prefix.broadcast();
    auto d = ip::dgram_get(dgram);
    if (d) {
        d->next_addr = next_hop;
        if (d->src.is_unspecified() && f->has_address) d->src = f->primary.addr;
        (void)ip::dgram_set(dgram, *d);
    }
    ++n.datagrams_sent;
    write_rate(n.stats.sent, 1);
    // The per-packet trace is diagnostics for the tests and is unbounded, so it is written only
    // when it was asked for; the payload decode below has no other reader.
    if (n.setup.trace_sends) {
        McastNode::SentRecord rec;
        rec.time = op_sim_time().value_or(SimTime{});
        rec.iface = i;
        rec.dest = d ? d->dest : netaddr::Ipv4Address{};
        rec.next_hop = next_hop;
        rec.protocol = d ? d->protocol : 0;
        rec.bits = dgram.size_bits();
        if (const packet::Packet* payload = dgram.payload(); payload != nullptr) {
            if (const auto m = igmp_get(*payload); m.has_value()) {
                rec.msg_type = static_cast<std::int32_t>(m->type);
            } else if (const auto h = pim_header_get(*payload); h.has_value()) {
                rec.msg_type = static_cast<std::int32_t>(h->type);
            }
        }
        n.sent.push_back(rec);
    }
    const auto status = op_pk_send(std::move(dgram), i);
    return status.has_value();
}

void McastDispatch::handle_arrival(int instrm) {
    McastNode& n = *node_;
    auto pk = op_pk_get(instrm);
    if (!pk) return;
    if (n.node_failed) {
        // A failed node's modules are disabled, so nothing arrives at all (spec 20.1).
        (void)op_pk_destroy(*pk);
        return;
    }
    const auto higher_layer = static_cast<int>(n.setup.ifaces.size());
    const bool from_higher_layer = instrm == higher_layer;
    auto d = ip::dgram_get(*pk);
    if (!d) {
        (void)op_pk_destroy(*pk);
        return;
    }
    if (from_higher_layer) {
        // The higher layer names the outgoing interface in an `ip_rte_req_v4` ICI; without one
        // the invalid marker is used, which is the "hand it to PIM-SM" path of spec 5.1.
        std::int32_t port = ip::kIfaceInvalid;
        if (const packet::Ici* ici = pk->ici(); ici != nullptr) {
            if (const auto v = ici->get_int("multicast_major_port")) port = static_cast<std::int32_t>(*v);
        }
        if (!forward_out(*pk, port)) {
            if (pk->valid()) (void)op_pk_destroy(*pk);
        }
        return;
    }
    const std::int32_t iface = n.setup.ifaces.by_in_stream(instrm);
    if (!is_group(d->dest)) {
        // A unicast PIM message addressed to this node -- a Register at the RP, a Register-Stop
        // at a first-hop DR -- is delivered to PIM-SM through the ordinary local-delivery path
        // (spec 19.5). Anything else is the IP layer's unicast business, not ours.
        if (d->protocol == ip::proto::pim && n.is_local_address(d->dest) && n.pim_sm.valid()) {
            n.ptc.child_pkptr = std::move(*pk);
            n.ptc.type = McastPtcType::IgmpMessage;
            n.ptc.major_port = iface;
            n.ptc.minor_port = 0;
            (void)op_pro_invoke(n.pim_sm, nullptr);
            if (n.ptc.child_pkptr.has_value()) {
                packet::Packet left = std::move(*n.ptc.child_pkptr);
                n.ptc.child_pkptr.reset();
                (void)op_pk_destroy(left);
            }
            return;
        }
        (void)op_pk_destroy(*pk);
        return;
    }
    ++n.datagrams_received;
    write_rate(n.stats.received, 1);
    if (iface == ip::kIfaceInvalid) {
        // A multicast datagram with no receiving interface index ends the simulation (spec 4.5).
        (void)op_sim_end("a multicast datagram arrived with no receiving interface index", n.setup.node_name);
        (void)op_pk_destroy(*pk);
        return;
    }

    // ---- the forwarding core's lower-layer filter (spec 5.1, corrected) --------------------
    // A class-D datagram from the wire only reaches the protocol dispatch below when the
    // receiving interface is multicast enabled AND the node is either a multicast router or a
    // registered member of the group on that interface. Everything else is discarded here, which
    // is why a host that shares a segment with a PIM router never sees a Hello and so never
    // reaches the "not a multicast router" configuration error of spec 4.5.
    if (!n.iface_mcast_enabled(iface)) {
        n.count_discard(DiscardReason::MulticastOnBroadcastMedia);
        write_rate(n.stats.dropped_pkts, 1);
        write_rate(n.stats.dropped_bits, static_cast<double>(pk->size_bits()));
        (void)op_pk_destroy(*pk);
        return;
    }
    if (!n.is_mcast_router() && !n.registrations.accept(d->dest, iface, kNoPort)) {
        // "This packet was not filtered by the data link layer, just discard it": no statistic.
        n.count_discard(DiscardReason::MulticastOnBroadcastMedia);
        (void)op_pk_destroy(*pk);
        return;
    }

    // 1. IGMP on a node whose multicast routing protocol is PIM-SM.
    if (d->protocol == ip::proto::igmp && n.setup.protocol == McastProtocol::AsSpecifiedOnInterface) {
        if (!n.iface_igmp_enabled(iface)) {
            n.log.write(LogKind::IpNotification, op_sim_time().value_or(SimTime{}),
                        "an IGMP datagram arrived on interface " + std::to_string(iface) + " without IGMP enabled");
            ++n.igmp_dropped_no_igmp;
            n.count_discard(DiscardReason::None);
            (void)op_pk_destroy(*pk);
            return;
        }
        ProHandle child{};
        if (n.is_mcast_router()) {
            if (static_cast<std::size_t>(iface) < n.igmp_ifaces.size()) child = n.igmp_ifaces[static_cast<std::size_t>(iface)];
        } else {
            child = n.igmp_host;
        }
        if (!child.valid()) {
            (void)op_pk_destroy(*pk);
            return;
        }
        n.ptc.child_pkptr = std::move(*pk);
        n.ptc.type = McastPtcType::IgmpMessage;
        n.ptc.major_port = iface;
        n.ptc.minor_port = 0;
        (void)op_pro_invoke(child, nullptr);
        if (n.ptc.child_pkptr.has_value()) {
            packet::Packet left = std::move(*n.ptc.child_pkptr);
            n.ptc.child_pkptr.reset();
            (void)op_pk_destroy(left);
        }
        return;
    }

    // 2. PIM, or any class-D datagram on a multicast router.
    if (d->protocol == ip::proto::pim || n.is_mcast_router()) {
        if (d->protocol == ip::proto::ospf || d->protocol == ip::proto::eigrp) {
            // Delivered up if and only if the node is a registered member of that group on the
            // receiving interface, otherwise silently destroyed (spec 4.5).
            if (n.registrations.accept(d->dest, iface, kNoPort)) {
                deliver_up(std::move(*pk), iface);
            } else {
                (void)op_pk_destroy(*pk);
            }
            return;
        }
        if (!n.is_mcast_router()) {
            // Unreachable now that the forwarding-core filter above runs first; kept because it
            // is what the model does when a scenario is mis-built (spec 4.5, 20.5).
            n.log.write(LogKind::PimConfigError, op_sim_time().value_or(SimTime{}),
                        "the multicast child process does not exist on this node");
            (void)op_sim_end("a multicast/PIM packet arrived on a node that is not a multicast router",
                             n.setup.node_name);
            (void)op_pk_destroy(*pk);
            return;
        }
        const bool pim_sm = n.setup.protocol == McastProtocol::AsSpecifiedOnInterface;
        // A PIM control packet always goes to PIM-SM; otherwise a group this router is itself a
        // registered member of goes up to the higher layer, and anything else to the multicast
        // routing child (spec 4.5, corrected against the model's own branch order).
        ProHandle child{};
        if (pim_sm && d->protocol == ip::proto::pim) {
            child = n.pim_sm;
        } else if (n.registrations.accept(d->dest, iface, kNoPort)) {
            deliver_up(std::move(*pk), iface);
            return;
        } else {
            child = pim_sm ? n.pim_sm : n.custom_mrp;
        }
        if (!child.valid()) {
            n.count_discard(DiscardReason::NoMulticastRoute);
            (void)op_pk_destroy(*pk);
            return;
        }
        n.ptc.child_pkptr = std::move(*pk);
        n.ptc.type = McastPtcType::IgmpMessage;
        n.ptc.major_port = iface;
        n.ptc.minor_port = 0;
        (void)op_pro_invoke(child, nullptr);
        if (n.ptc.child_pkptr.has_value()) {
            packet::Packet left = std::move(*n.ptc.child_pkptr);
            n.ptc.child_pkptr.reset();
            (void)op_pk_destroy(left);
        }
        return;
    }

    // 3. the local-delivery path.
    if (!n.iface_mcast_enabled(iface)) {
        n.count_discard(DiscardReason::MulticastOnBroadcastMedia);
        write_rate(n.stats.dropped_pkts, 1);
        write_rate(n.stats.dropped_bits, static_cast<double>(pk->size_bits()));
        (void)op_pk_destroy(*pk);
        return;
    }
    if (n.registrations.dest_is_local(d->dest, iface)) {
        deliver_up(std::move(*pk), iface);
        return;
    }
    // A station that is not a member of the group receives the broadcast frame, accepts it at
    // the MAC layer and discards it here (acceptance 48).
    n.count_discard(DiscardReason::MulticastOnBroadcastMedia);
    write_rate(n.stats.dropped_pkts, 1);
    write_rate(n.stats.dropped_bits, static_cast<double>(pk->size_bits()));
    (void)op_pk_destroy(*pk);
}

void McastDispatch::deliver_up(packet::Packet dgram, std::int32_t iface) {
    (void)iface;
    McastNode& n = *node_;
    ++n.datagrams_delivered;
    const auto higher_layer = static_cast<int>(n.setup.ifaces.size());
    if (op_strm_max_index_out().value_or(-1) >= higher_layer) {
        if (op_pk_send(std::move(dgram), higher_layer).has_value()) return;
        return;
    }
    if (dgram.valid()) (void)op_pk_destroy(dgram);
}

void McastDispatch::handle_app_request() {
    McastNode& n = *node_;
    const Interrupt& in = intrpt();
    if (!in.ici.has_value()) return;
    const packet::Ici& ici = *in.ici;
    const auto type = ici.get_int("type").value_or(0);
    if (type != 0) return;  // RSVP / VPN: out of scope
    const auto mcast_type = static_cast<McastPtcType>(ici.get_int("mcast_type").value_or(-1));
    const auto group = netaddr::Ipv4Address{
        static_cast<std::uint32_t>(ici.get_int("multicast_group_address").value_or(0))};
    const auto major = static_cast<std::int32_t>(ici.get_int("multicast_major_port").value_or(0));
    const auto minor = static_cast<std::int32_t>(ici.get_int("multicast_minor_port").value_or(0));
    const auto app_port = static_cast<std::int32_t>(ici.get_int("multicast_application_port").value_or(kNoPort));
    const SimTime at = op_sim_time().value_or(SimTime{});

    if (n.setup.protocol != McastProtocol::AsSpecifiedOnInterface) {
        n.log.write(LogKind::IpNotification, at, "custom multicast: an application join/leave request is invalid");
        return;
    }
    if (n.is_mcast_router()) {
        n.log.write(LogKind::IpNotification, at,
                    "an application join/leave for group " + group.to_string() + " was refused: this node is a "
                    "multicast router");
        return;
    }
    // A failed node's modules are disabled, so an application request reaches nothing
    // (spec 20.1, correction 29.11).
    if (n.node_failed) return;
    n.ptc.type = mcast_type;
    n.ptc.ip_grp_addr = group;
    n.ptc.major_port = major;
    n.ptc.minor_port = minor;
    n.ptc.application_port = app_port;
    if (mcast_type == McastPtcType::AppJoin) {
        if (!n.iface_igmp_enabled(major)) {
            n.log.write(LogKind::IpNotification, at,
                        "an application join named interface " + std::to_string(major) + ", which is not multicast "
                        "enabled");
            return;
        }
        (void)n.registrations.register_addr(group, major, app_port);
        if (n.igmp_host.valid()) (void)op_pro_invoke(n.igmp_host, nullptr);
        return;
    }
    if (mcast_type == McastPtcType::AppLeave) {
        if (!n.iface_igmp_enabled(major)) {
            n.log.write(LogKind::IpNotification, at,
                        "an application leave named interface " + std::to_string(major) + ", which is not multicast "
                        "enabled");
            return;
        }
        (void)n.registrations.deregister(group, major, app_port);
        if (n.igmp_host.valid()) (void)op_pro_invoke(n.igmp_host, nullptr);
        return;
    }
    n.log.write(LogKind::IpNotification, at, "an invalid application multicast request was ignored");
}

void McastDispatch::handle_fail_rec(int code) {
    McastNode& n = *node_;
    const auto ev = fail_rec_of_code(code);
    if (!ev) return;
    if (ev->kind == FailRecKind::NodeFail) n.node_failed = true;
    if (ev->kind == FailRecKind::NodeRecover) n.node_failed = false;
    if (!n.pim_sm.valid()) return;
    // The observer invokes the PIM-SM process with its own payload, which `pim_fail_rec_invoke`
    // builds so PIM can tell it from a membership notification (spec 20.1).
    pim_fail_rec_invoke(n, *ev);
}

void register_models(Network& net) {
    register_formats(net.formats());
    (void)net.models().add<McastDispatch>(std::string(kModelDispatch));
    (void)net.models().add<IgmpHost>(std::string(kModelIgmpHost));
    (void)net.models().add<IgmpRouterIface>(std::string(kModelIgmpRteIntf));
    (void)net.models().add<IgmpRouterGroup>(std::string(kModelIgmpRteGrp));
    (void)net.models().add<PimSm>(std::string(kModelPimSm));
    (void)net.models().add<CustomMrp>(std::string(kModelCustomMrp));
}

}  // namespace netlab::multicast
