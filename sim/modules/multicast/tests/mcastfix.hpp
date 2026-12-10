#pragma once
// Test scaffolding for the multicast module: a Network builder, a shared-segment repeater and a
// multicast application that joins, leaves, sources data and counts what it receives.
//
// The repeater (`mcast_test_hub`) stands in for an Ethernet segment: it copies every datagram
// arriving on one stream to every other stream, which is exactly what a broadcast segment does
// with the Ethernet BROADCAST frames IP multicast rides in (spec 5.2). Point-to-point links are
// a plain pair of streams.
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "netlab/multicast/custom_mrp.hpp"
#include "netlab/multicast/igmp.hpp"
#include "netlab/multicast/node.hpp"
#include "netlab/multicast/pim.hpp"

namespace netlab::multicast::testing {

using netlab::SimTime;
using netlab::netaddr::Ipv4Address;
using netlab::netaddr::Ipv4Prefix;
using namespace netlab::process;
using namespace netlab::process::kp;

inline Ipv4Address a4(std::string_view s) { return *Ipv4Address::parse(s); }

// ---- the application model -------------------------------------------------------------------
struct AppRequest {
    double at = 0;
    Ipv4Address group{};
    std::int32_t iface = 0;
    std::int32_t port = 1000;
    bool leave = false;
};

struct AppSource {
    double start = 0;
    double stop = 0;          // inclusive; one datagram is sent at `start`, then every `interval`
    double interval = 1.0;
    Ipv4Address group{};
    std::uint64_t payload_bits = 1000;
    std::int32_t major_port = ip::kIfaceInvalid;  // the invalid marker: let the node decide
    std::uint32_t tos = 0;
};

struct AppConfig {
    ObjId mcast_module = kInvalidObjId;
    Ipv4Address src_addr{};
    std::vector<AppRequest> requests;
    std::vector<AppSource> sources;
};

struct AppRecord {
    std::vector<std::pair<SimTime, Ipv4Address>> received;
    std::uint64_t sent = 0;
};

// The fixture's three registries are written while a run is in progress -- a stub process
// records its handle when it initialises -- and a parallel run initialises the nodes of
// different partitions on different threads, so every access takes one mutex. This is the same
// treatment `src/node.cpp` gives the module's own registries; without it two application nodes
// on two partitions race on the map itself.
namespace detail {
inline std::mutex& registry_mutex() {
    static std::mutex m;
    return m;
}
inline std::map<ObjId, AppConfig>& app_configs() {
    static std::map<ObjId, AppConfig> m;
    return m;
}
inline std::map<ObjId, std::shared_ptr<AppRecord>>& app_records() {
    static std::map<ObjId, std::shared_ptr<AppRecord>> m;
    return m;
}
}  // namespace detail

inline void app_config_put(ObjId module, AppConfig cfg) {
    const std::lock_guard<std::mutex> lk(detail::registry_mutex());
    detail::app_configs()[module] = std::move(cfg);
}
inline AppConfig app_config_get(ObjId module) {
    const std::lock_guard<std::mutex> lk(detail::registry_mutex());
    const auto it = detail::app_configs().find(module);
    return it == detail::app_configs().end() ? AppConfig{} : it->second;
}
inline void app_record_put(ObjId module, std::shared_ptr<AppRecord> rec) {
    const std::lock_guard<std::mutex> lk(detail::registry_mutex());
    detail::app_records()[module] = std::move(rec);
}
inline std::shared_ptr<AppRecord> app_record_get(ObjId module) {
    const std::lock_guard<std::mutex> lk(detail::registry_mutex());
    const auto it = detail::app_records().find(module);
    return it == detail::app_records().end() ? nullptr : it->second;
}

class TestApp final : public Process {
public:
    static constexpr std::string_view kModelName = "mcast_test_app";
    static const FsmDef& table() {
        static const FsmDef def = [] {
            FsmDef d;
            d.model = std::string(kModelName);
            d.initial = "init";
            d.states = {{"init", true, "init_enter", "", ""}, {"idle", false, "", "idle_exit", ""}};
            d.transitions = {{"init", "idle", "", "", "tr_0"}, {"idle", "idle", "", "", "tr_1"}};
            d.intrpts.begsim = true;
            return d;
        }();
        return def;
    }
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override {
        b.exec("init_enter", &TestApp::init_enter);
        b.exec("idle_exit", &TestApp::idle_exit);
    }

private:
    static constexpr int kSourceBase = 100000;

    void init_enter() {
        module_ = op_id_self().value_or(kInvalidObjId);
        cfg_ = app_config_get(module_);
        rec_ = std::make_shared<AppRecord>();
        app_record_put(module_, rec_);
        for (std::size_t i = 0; i < cfg_.requests.size(); ++i)
            (void)op_intrpt_schedule_self(cfg_.requests[i].at, static_cast<int>(i));
        for (std::size_t i = 0; i < cfg_.sources.size(); ++i)
            (void)op_intrpt_schedule_self(cfg_.sources[i].start, kSourceBase + static_cast<int>(i));
    }

    void idle_exit() {
        if (intrpt().type == IntrptType::Stream) {
            auto pk = op_pk_get(intrpt().strm);
            if (!pk) return;
            if (const auto d = ip::dgram_get(*pk); d) rec_->received.emplace_back(op_sim_time().value_or(SimTime{}), d->dest);
            (void)op_pk_destroy(*pk);
            return;
        }
        if (intrpt().type != IntrptType::Self) return;
        const int code = op_intrpt_code().value_or(-1);
        if (code >= kSourceBase) {
            send_data(static_cast<std::size_t>(code - kSourceBase));
            return;
        }
        if (code < 0 || static_cast<std::size_t>(code) >= cfg_.requests.size()) return;
        send_request(cfg_.requests[static_cast<std::size_t>(code)]);
    }

    void send_request(const AppRequest& r) {
        auto ici = op_ici_create(ip::fmt_name::rte_req_v4);
        if (!ici) return;
        (void)op_ici_attr_set_int32(*ici, "type", 0);
        (void)op_ici_attr_set_int32(*ici, "mcast_type", r.leave ? 1 : 0);
        (void)op_ici_attr_set_int64(*ici, "multicast_group_address", static_cast<std::int64_t>(r.group.value()));
        (void)op_ici_attr_set_int32(*ici, "multicast_major_port", r.iface);
        (void)op_ici_attr_set_int32(*ici, "multicast_minor_port", 0);
        (void)op_ici_attr_set_int32(*ici, "multicast_application_port", r.port);
        (void)op_ici_install(std::move(*ici));
        (void)op_intrpt_force_remote(0, cfg_.mcast_module);
        (void)op_ici_install(std::nullopt);
    }

    void send_data(std::size_t index) {
        if (index >= cfg_.sources.size()) return;
        const AppSource& s = cfg_.sources[index];
        const double now = op_sim_time_sec().value_or(0.0);
        auto payload = op_pk_create(s.payload_bits);
        if (!payload) return;
        auto dgram = op_pk_create_fmt(ip::fmt_name::dgram_v4);
        if (!dgram) return;
        ip::Dgram d;
        d.src = cfg_.src_addr;
        d.dest = s.group;
        d.protocol = ip::proto::udp;
        d.ttl = 32;
        d.tos = s.tos;
        d.orig_len = static_cast<std::uint32_t>(s.payload_bits / 8);
        d.frag_len = d.orig_len;
        d.original_size = ip::kIpv4HeaderBits + s.payload_bits;
        (void)ip::dgram_set(*dgram, d);
        dgram->set_abstract_size(ip::dgram_own_bits(d));
        dgram->encapsulate(std::move(*payload));
        auto ici = op_ici_create(ip::fmt_name::rte_req_v4);
        if (ici) {
            (void)op_ici_attr_set_int32(*ici, "multicast_major_port", s.major_port);
            dgram->set_ici(std::move(*ici));
        }
        ++rec_->sent;
        (void)op_pk_send(std::move(*dgram), 0);
        const double next = now + s.interval;
        if (next <= s.stop + 1e-9) (void)op_intrpt_schedule_self(next, kSourceBase + static_cast<int>(index));
    }

    ObjId module_ = kInvalidObjId;
    AppConfig cfg_{};
    std::shared_ptr<AppRecord> rec_;
};

// ---- the shared-segment repeater -------------------------------------------------------------
class TestHub final : public Process {
public:
    static constexpr std::string_view kModelName = "mcast_test_hub";
    static const FsmDef& table() {
        static const FsmDef def = [] {
            FsmDef d;
            d.model = std::string(kModelName);
            d.initial = "init";
            // A forced init state plus a begsim interrupt, so the first packet to arrive is
            // handled by `idle`'s exit executive rather than being left in the stream queue
            // while the first invocation merely enters the blocking state.
            d.states = {{"init", true, "", "", "entered at begsim"},
                        {"idle", false, "", "idle_exit", "repeat to every other stream"}};
            d.transitions = {{"init", "idle", "", "", "tr_0"}, {"idle", "idle", "", "", "tr_1"}};
            d.intrpts.begsim = true;
            return d;
        }();
        return def;
    }
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override { b.exec("idle_exit", &TestHub::idle_exit); }

private:
    void idle_exit() {
        if (intrpt().type != IntrptType::Stream) return;
        const int in = intrpt().strm;
        auto pk = op_pk_get(in);
        if (!pk) return;
        const int max_out = op_strm_max_index_out().value_or(-1);
        for (int i = 0; i <= max_out; ++i) {
            if (i == in) continue;
            auto copy = op_pk_copy(*pk);
            if (!copy) continue;
            (void)op_pk_send(std::move(*copy), i);
        }
        (void)op_pk_destroy(*pk);
    }
};


// ---- a stub PIM neighbour --------------------------------------------------------------------
// It sends hand-built PIM control messages into one interface of a target node, which is how the
// many branches of `join_prune_msg` are reached: the protocol itself only ever emits the one or
// two records a route entry needs.
struct PeerSend {
    double at = 0;
    PimType type = PimType::JoinPrune;
    JoinPruneBody join_prune{};
    double hello_holdtime = 105.0;
    netaddr::Ipv4Address src{};  // the source address of the datagram, i.e. the peer itself
};

struct PeerConfig {
    netaddr::Ipv4Address address{};
    std::vector<PeerSend> sends;
};

namespace detail {
inline std::map<ObjId, PeerConfig>& peer_configs() {
    static std::map<ObjId, PeerConfig> m;
    return m;
}
}  // namespace detail

inline void peer_config_put(ObjId module, PeerConfig cfg) {
    const std::lock_guard<std::mutex> lk(detail::registry_mutex());
    detail::peer_configs()[module] = std::move(cfg);
}
inline PeerConfig peer_config_get(ObjId module) {
    const std::lock_guard<std::mutex> lk(detail::registry_mutex());
    const auto it = detail::peer_configs().find(module);
    return it == detail::peer_configs().end() ? PeerConfig{} : it->second;
}
// Called between runs, with no run in progress.
inline void clear_test_registries() {
    const std::lock_guard<std::mutex> lk(detail::registry_mutex());
    detail::app_configs().clear();
    detail::app_records().clear();
    detail::peer_configs().clear();
}

class TestPimPeer final : public Process {
public:
    static constexpr std::string_view kModelName = "mcast_test_pim_peer";
    static const FsmDef& table() {
        static const FsmDef def = [] {
            FsmDef d;
            d.model = std::string(kModelName);
            d.initial = "init";
            d.states = {{"init", true, "init_enter", "", ""}, {"idle", false, "", "idle_exit", ""}};
            d.transitions = {{"init", "idle", "", "", "tr_0"}, {"idle", "idle", "", "", "tr_1"}};
            d.intrpts.begsim = true;
            return d;
        }();
        return def;
    }
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override {
        b.exec("init_enter", &TestPimPeer::init_enter);
        b.exec("idle_exit", &TestPimPeer::idle_exit);
    }

private:
    void init_enter() {
        module_ = op_id_self().value_or(kInvalidObjId);
        cfg_ = peer_config_get(module_);
        for (std::size_t i = 0; i < cfg_.sends.size(); ++i)
            (void)op_intrpt_schedule_self(cfg_.sends[i].at, static_cast<int>(i));
    }

    void idle_exit() {
        if (intrpt().type == IntrptType::Stream) {
            if (auto pk = op_pk_get(intrpt().strm); pk) {
                // No body release: every copy of one control datagram shares the store entry,
                // and the sender's ring owns it (correction 29.12).
                (void)op_pk_destroy(*pk);
            }
            return;
        }
        if (intrpt().type != IntrptType::Self) return;
        const int code = op_intrpt_code().value_or(-1);
        if (code < 0 || static_cast<std::size_t>(code) >= cfg_.sends.size()) return;
        send(cfg_.sends[static_cast<std::size_t>(code)]);
    }

    void send(const PeerSend& s) {
        auto pk = op_pk_create_fmt(fmt_name::pim_sm);
        if (!pk) return;
        PimHeader h;
        h.type = s.type;
        (void)pim_header_set(*pk, h);
        std::uint64_t bits = kPimHeaderBits;
        if (s.type == PimType::JoinPrune) {
            bits = join_prune_bits(s.join_prune);
            (void)pim_body_set(*pk, module_, s.join_prune);
        } else {
            HelloBody hb;
            hb.option_value = s.hello_holdtime;
            bits = kPimHeaderBits + kHelloBodyBits;
            (void)pim_body_set(*pk, module_, hb);
        }
        auto dgram = op_pk_create_fmt(netlab::ip::fmt_name::dgram_v4);
        if (!dgram) return;
        netlab::ip::Dgram d;
        d.src = s.src.is_unspecified() ? cfg_.address : s.src;
        d.dest = kAllPimRouters;
        d.protocol = netlab::ip::proto::pim;
        d.ttl = kPimControlTtl;
        d.orig_len = static_cast<std::uint32_t>(bits / 8);
        d.frag_len = d.orig_len;
        d.original_size = netlab::ip::kIpv4HeaderBits + bits;
        (void)netlab::ip::dgram_set(*dgram, d);
        dgram->set_abstract_size(netlab::ip::dgram_own_bits(d));
        pk->set_abstract_size(bits);
        dgram->encapsulate(std::move(*pk));
        (void)op_pk_send(std::move(*dgram), 0);
    }

    ObjId module_ = kInvalidObjId;
    PeerConfig cfg_{};
};

// ---- the network builder ---------------------------------------------------------------------
struct Node {
    ObjId node = kInvalidObjId;
    ObjId mcast = kInvalidObjId;
    ObjId app = kInvalidObjId;
    std::size_t ifaces = 0;
};

struct Net {
    std::unique_ptr<Network> net;
    std::map<std::string, Node> nodes;
    std::map<std::string, ObjId> hubs;
    SimTime stream_delay{};

    explicit Net(NetworkConfig cfg = {}) {
        clear_mcast_setups();
        clear_test_registries();
        net = std::make_unique<Network>(cfg);
        register_models(*net);
        (void)net->models().add<TestApp>(std::string(TestApp::kModelName));
        (void)net->models().add<TestHub>(std::string(TestHub::kModelName));
        (void)net->models().add<TestPimPeer>(std::string(TestPimPeer::kModelName));
    }
    ~Net() {
        net.reset();
        clear_mcast_setups();
        clear_test_registries();
    }
    Net(const Net&) = delete;
    Net& operator=(const Net&) = delete;

    // `McastSetup::trace_sends` for every node this fixture builds.
    bool trace_sends = true;

    Node& add_node(const std::string& name, McastSetup setup, kernel::PartitionId partition = 0) {
        Node n;
        n.node = *net->add_node(name, partition);
        n.ifaces = setup.ifaces.size();
        setup.node_name = name;
        // The per-packet send trace is off in a production run; the tests read it, so the
        // fixture asks for it on every node it builds, unless a test clears `trace_sends`
        // to check what a production run keeps.
        setup.trace_sends = trace_sends;
        ModuleAttrs a;
        a.process_model = std::string(kModelDispatch);
        n.mcast = *net->add_module(n.node, "ip_mcast", ModuleKind::Processor, a);
        set_mcast_setup(n.mcast, std::move(setup));
        nodes[name] = n;
        return nodes[name];
    }

    // Adds the application module and wires it to the node's higher-layer stream pair.
    void add_app(const std::string& name, AppConfig cfg) {
        Node& n = nodes[name];
        ModuleAttrs a;
        a.process_model = std::string(TestApp::kModelName);
        n.app = *net->add_module(n.node, "app", ModuleKind::Processor, a);
        cfg.mcast_module = n.mcast;
        app_config_put(n.app, std::move(cfg));
        const int hl = static_cast<int>(n.ifaces);
        StreamAttrs up;
        up.src_index = 0;
        up.dest_index = hl;
        up.delay = stream_delay;
        (void)net->add_stream(n.app, n.mcast, up);
        StreamAttrs down;
        down.src_index = hl;
        down.dest_index = 0;
        down.delay = stream_delay;
        (void)net->add_stream(n.mcast, n.app, down);
    }

    // A stub PIM neighbour wired into interface `iface` of `node`.
    ObjId add_peer(const std::string& name, const std::string& node, std::int32_t iface, PeerConfig cfg) {
        const ObjId n = *net->add_node(name);
        ModuleAttrs a;
        a.process_model = std::string(TestPimPeer::kModelName);
        const ObjId m = *net->add_module(n, "peer", ModuleKind::Processor, a);
        peer_config_put(m, std::move(cfg));
        connect(m, 0, nodes[node].mcast, iface);
        return m;
    }

    ObjId add_hub(const std::string& name) {
        const ObjId node = *net->add_node(name);
        ModuleAttrs a;
        a.process_model = std::string(TestHub::kModelName);
        const ObjId m = *net->add_module(node, "hub", ModuleKind::Processor, a);
        hubs[name] = m;
        return m;
    }

    // A point-to-point link between two nodes' interfaces.
    void link(const std::string& a, std::int32_t a_iface, const std::string& b, std::int32_t b_iface) {
        connect(nodes[a].mcast, a_iface, nodes[b].mcast, b_iface);
    }
    // Attaches a node's interface to a shared segment at the hub's given port.
    void attach(const std::string& hub, int port, const std::string& node, std::int32_t iface) {
        connect(nodes[node].mcast, iface, hubs[hub], port);
    }

    void connect(ObjId a, std::int32_t a_index, ObjId b, std::int32_t b_index) {
        StreamAttrs fwd;
        fwd.src_index = a_index;
        fwd.dest_index = b_index;
        fwd.delay = stream_delay;
        (void)net->add_stream(a, b, fwd);
        StreamAttrs rev;
        rev.src_index = b_index;
        rev.dest_index = a_index;
        rev.delay = stream_delay;
        (void)net->add_stream(b, a, rev);
    }

    void run(double seconds) { (void)net->run_until(SimTime::from_seconds(seconds)); }
    // Runs to `seconds` without finishing, so the test can inspect or change state and continue.
    void run_to(double seconds) { (void)net->run_until(SimTime::from_seconds(seconds), false); }

    McastNode* data(const std::string& name) { return mcast_node_of(nodes[name].mcast); }
    AppRecord* app_record(const std::string& name) {
        const std::shared_ptr<AppRecord> rec = app_record_get(nodes[name].app);
        // The fixture owns a reference for as long as the net lives, so the pointer stays valid.
        return rec == nullptr ? nullptr : rec.get();
    }
    ProcessorModule* module(const std::string& name) { return net->module(nodes[name].mcast); }

    template <class T>
    T* child(const std::string& name, ProHandle h) {
        ProcessorModule* m = module(name);
        if (m == nullptr || !h.valid()) return nullptr;
        return dynamic_cast<T*>(m->process(h));
    }
    IgmpHost* igmp_host(const std::string& name) {
        McastNode* d = data(name);
        return d == nullptr ? nullptr : child<IgmpHost>(name, d->igmp_host);
    }
    IgmpRouterIface* igmp_iface(const std::string& name, std::int32_t iface) {
        McastNode* d = data(name);
        if (d == nullptr || static_cast<std::size_t>(iface) >= d->igmp_ifaces.size()) return nullptr;
        return child<IgmpRouterIface>(name, d->igmp_ifaces[static_cast<std::size_t>(iface)]);
    }
    PimSm* pim(const std::string& name) {
        McastNode* d = data(name);
        return d == nullptr ? nullptr : child<PimSm>(name, d->pim_sm);
    }
    CustomMrp* custom(const std::string& name) {
        McastNode* d = data(name);
        return d == nullptr ? nullptr : child<CustomMrp>(name, d->custom_mrp);
    }
    std::size_t live_processes(const std::string& name) {
        ProcessorModule* m = module(name);
        return m == nullptr ? 0 : m->live_processes();
    }
};

// ---- setup builders --------------------------------------------------------------------------
inline ip::Iface make_iface(const std::string& name, std::string_view addr, unsigned prefix, std::int32_t index) {
    ip::Iface f;
    f.name = name;
    f.primary.addr = a4(addr);
    f.primary.prefix = Ipv4Prefix{f.primary.addr, prefix};
    f.has_address = true;
    f.addr_index = index;
    f.config_row = index;
    f.in_strm = index;
    f.out_strm = index;
    f.type = ip::IfaceType::Smart;
    f.lower = ip::LowerLayer::Lan;
    return f;
}

// A host node with `Multicast Mode` enabled on every interface.
inline McastSetup host_setup(const std::vector<std::pair<std::string, unsigned>>& addrs) {
    McastSetup s;
    s.gateway = false;
    s.multicast_routing = false;
    s.host_multicast_mode = true;
    s.igmp_sim_efficiency = false;
    s.pim_sim_efficiency = false;
    for (std::size_t i = 0; i < addrs.size(); ++i)
        (void)s.ifaces.add(make_iface("IF" + std::to_string(i), addrs[i].first, addrs[i].second,
                                      static_cast<std::int32_t>(i)));
    return s;
}

// A multicast router with PIM sparse mode and IGMP enabled on every interface.
inline McastSetup router_setup(const std::vector<std::pair<std::string, unsigned>>& addrs,
                               double start_time = kMinStartTime) {
    McastSetup s;
    s.gateway = true;
    s.multicast_routing = true;
    s.start_time = start_time;
    s.igmp_sim_efficiency = false;
    s.pim_sim_efficiency = false;
    s.pim.status = true;
    for (std::size_t i = 0; i < addrs.size(); ++i) {
        const std::string name = "IF" + std::to_string(i);
        (void)s.ifaces.add(make_iface(name, addrs[i].first, addrs[i].second, static_cast<std::int32_t>(i)));
        IgmpIfaceRow row;
        row.name = name;
        row.status = true;
        s.igmp_router.ifaces.push_back(row);
        PimIfaceRow prow;
        prow.name = name;
        prow.mode = PimMode::Sparse;
        s.pim.ifaces.push_back(prow);
    }
    return s;
}

inline void add_static_rp(McastSetup& s, std::string_view rp) {
    StaticRpRow row;
    row.address = std::string(rp);
    s.pim.static_rp.push_back(row);
}

inline void add_route(McastSetup& s, std::string_view prefix, unsigned len, std::string_view next_hop,
                      std::int32_t iface) {
    McastUnicastRoute r;
    r.prefix = Ipv4Prefix{a4(prefix), len};
    r.next_hop = next_hop.empty() ? Ipv4Address{} : a4(next_hop);
    r.iface = iface;
    s.routes.push_back(r);
}

}  // namespace netlab::multicast::testing
