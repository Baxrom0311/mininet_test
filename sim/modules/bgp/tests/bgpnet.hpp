#pragma once
// A network harness for the two BGP process models: per node a `bgp` processor module, the real
// `tcp` module and a minimal IP relay that carries TCP segments between nodes by destination
// address.
//
// The relay is deliberately a stub rather than the real `ip` module: our `tcp` hands its
// datagrams down with an `inet_encap_req` ICI whose `dest_addr` is a string field, while
// `ip_encap` reads `dest_addr` as an integer, so the two do not interoperate yet (reported as an
// open item in sim/docs/bgp.md). Everything above the transport -- the two FSMs, the timers, the
// collision resolution, the import and export pipelines and the statistics -- is the real thing.
#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "bgpfix.hpp"
#include "netlab/bgp/processes.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/module.hpp"
#include "netlab/tcp/formats.hpp"
#include "netlab/tcp/tcp.hpp"

namespace netlab::bgp::testing {

// Where a datagram may go: a routing table of (destination address -> IP module) plus a set of
// links the test has brought down.
struct RelayScript {
    std::map<std::uint32_t, process::ObjId> routes;
    // Addresses whose link is down: a datagram towards one is dropped.
    std::vector<std::uint32_t> down;
    std::size_t dropped = 0;
    std::size_t carried = 0;

    bool is_down(std::uint32_t addr) const {
        return std::find(down.begin(), down.end(), addr) != down.end();
    }
};

class RelayIp final : public process::Process {
public:
    explicit RelayIp(std::shared_ptr<RelayScript> s) : script_(std::move(s)) {
        def_.model = "bgp_test_relay";
        def_.initial = "init";
        def_.states = {{"init", true, "relay_init", "", ""}, {"wait", false, "", "relay_event", ""}};
        def_.transitions = {{"init", "wait", "default", "", "tr_0"}, {"wait", "wait", "", "", "tr_1"}};
        def_.intrpts.begsim = true;
        def_.attributes = {process::AttrDef{"ip address", process::AttrValue{std::int64_t{0}}, "",
                                            "IPv4 address of this node", {}}};
    }
    const process::FsmDef& fsm() const override { return def_; }
    void bind(process::Binder& b) override {
        b.exec("relay_init", &RelayIp::init_enter);
        b.exec("relay_event", &RelayIp::event_exit);
    }

private:
    void init_enter() {
        using namespace process::kp;
        if (auto v = op_ima_obj_attr_get_int32(module().objid(), "ip address")) {
            addr_ = static_cast<std::uint32_t>(*v);
        }
        for (std::size_t i = 0; i < module().out_streams().size(); ++i) {
            if (module().out_streams()[i].dest_module != process::kInvalidObjId && i != 0) {
                out_peer_ = static_cast<int>(i);
            }
        }
    }

    void event_exit() {
        using namespace process::kp;
        const process::Interrupt& in = intrpt();
        if (in.type != process::IntrptType::Stream) return;
        auto pk = op_pk_get(in.strm);
        if (!pk) return;
        if (in.strm == 0) {
            std::uint32_t dest = 0;
            std::uint32_t src = addr_;
            if (in.ici) {
                dest = static_cast<std::uint32_t>(in.ici->get_uint("dest_addr").value_or(0));
                const auto s = static_cast<std::uint32_t>(in.ici->get_uint("src_addr").value_or(0));
                if (s != 0) src = s;
            }
            const auto it = script_->routes.find(dest);
            if (it == script_->routes.end() || out_peer_ < 0 || script_->is_down(dest) ||
                script_->is_down(addr_)) {
                ++script_->dropped;
                (void)op_pk_destroy(*pk);
                return;
            }
            auto ind = op_ici_create(tcp::kEncapIndIci);
            if (!ind) {
                (void)op_pk_destroy(*pk);
                return;
            }
            (void)ind->set_uint("src_addr", src);
            (void)ind->set_uint("dest_addr", dest);
            (void)ind->set_int("interface_received", 0);
            (void)ind->set_int("congestion_experienced", 0);
            (void)ind->set_int("Type of Service", 0);
            (void)ind->set_int("vrf_index", -1);
            (void)op_ici_install(*ind);
            ++script_->carried;
            (void)op_pk_send(std::move(*pk), out_peer_);
            (void)op_ici_install(std::nullopt);
            (void)op_ici_destroy(*ind);
            return;
        }
        // From the peer relay: hand it to the local TCP module with the indication ICI.
        if (in.ici) (void)op_ici_install(*in.ici);
        (void)op_pk_send(std::move(*pk), 0);
        (void)op_ici_install(std::nullopt);
    }

    std::shared_ptr<RelayScript> script_;
    process::FsmDef def_;
    std::uint32_t addr_ = 0;
    int out_peer_ = -1;
};

struct BgpNode {
    std::string name;
    process::ObjId node = process::kInvalidObjId;
    process::ObjId tcp = process::kInvalidObjId;
    process::ObjId relay = process::kInvalidObjId;
    process::ObjId bgp = process::kInvalidObjId;
    Ipv4Address addr{};
};

class BgpNet {
public:
    explicit BgpNet(process::NetworkConfig cfg = {}) : net_(std::make_unique<process::Network>(cfg)) {
        clear_bgp_setups();
        tcp::register_tcp(*net_);
        register_models(net_->models());
        (void)register_formats(net_->formats());
    }
    ~BgpNet() { clear_bgp_setups(); }
    BgpNet(const BgpNet&) = delete;
    BgpNet& operator=(const BgpNet&) = delete;

    process::Network& net() { return *net_; }
    std::shared_ptr<RelayScript> relay() { return relay_; }

    // Adds a node whose BGP module is configured with `setup` (its `router_id` and `as_number`
    // are filled in from the arguments when they are left unset).
    BgpNode& add(const std::string& name, std::string_view addr, BgpSetup setup,
                 kernel::PartitionId partition = 0) {
        BgpNode n;
        n.name = name;
        n.addr = a4(addr);
        n.node = *net_->add_node(name, partition);
        // TCP first, so its objid (and therefore its event order at time 0) precedes BGP's.
        process::ModuleAttrs tcp_attrs;
        tcp_attrs.process_model = "tcp_manager_v3";
        n.tcp = *net_->add_module(n.node, "tcp", process::ModuleKind::Processor, tcp_attrs);
        auto script = relay_;
        const std::string relay_model = "bgp_test_relay_" + name;
        (void)net_->models().add(relay_model, [script] {
            return std::unique_ptr<process::Process>(std::make_unique<RelayIp>(script));
        });
        process::ModuleAttrs relay_attrs;
        relay_attrs.process_model = relay_model;
        n.relay = *net_->add_module(n.node, "ip", process::ModuleKind::Processor, relay_attrs);
        net_->set_attr(n.relay, "ip address", process::AttrValue{static_cast<std::int64_t>(n.addr.value())});
        process::ModuleAttrs bgp_attrs;
        bgp_attrs.process_model = std::string(Bgp::kModelName);
        n.bgp = *net_->add_module(n.node, "bgp", process::ModuleKind::Processor, bgp_attrs);

        // bgp <-> tcp (application stream index 1 at the TCP side), tcp <-> relay (stream 0).
        (void)net_->add_stream(n.bgp, n.tcp, process::StreamAttrs{0, 1, SimTime{}, process::IntrptMethod::Scheduled});
        (void)net_->add_stream(n.tcp, n.bgp, process::StreamAttrs{1, 0, SimTime{}, process::IntrptMethod::Scheduled});
        (void)net_->add_stream(n.tcp, n.relay, process::StreamAttrs{0, 0, SimTime{}, process::IntrptMethod::Scheduled});
        (void)net_->add_stream(n.relay, n.tcp, process::StreamAttrs{0, 0, SimTime{}, process::IntrptMethod::Scheduled});
        relay_->routes[n.addr.value()] = n.relay;

        if (setup.router_id.is_unspecified()) setup.router_id = n.addr;
        if (setup.interfaces.empty()) setup.interfaces.push_back(Ipv4Prefix{n.addr, 24});
        setup.use_route_api = false;  // the relay is not the real IP module
        set_bgp_setup(n.bgp, std::move(setup));
        nodes_[name] = n;
        return nodes_[name];
    }

    // A link between two nodes' relays, with `delay` in each direction.
    void link(const std::string& a, const std::string& b, SimTime delay) {
        const BgpNode& na = nodes_.at(a);
        const BgpNode& nb = nodes_.at(b);
        (void)net_->add_stream(na.relay, nb.relay, process::StreamAttrs{1, 1, delay, process::IntrptMethod::Scheduled});
        (void)net_->add_stream(nb.relay, na.relay, process::StreamAttrs{1, 1, delay, process::IntrptMethod::Scheduled});
    }

    // Wakes BGP the way `ip_dispatch` does: a remote interrupt with code 0 ("operate").
    void wake(const std::string& name, double at = 0.001, int code = IP_OPERATE) {
        (void)net_->post_remote(nodes_.at(name).bgp, sec(at), code);
    }
    void wake_all(double at = 0.001, int code = IP_OPERATE) {
        for (const auto& [name, n] : nodes_) (void)net_->post_remote(n.bgp, sec(at), code);
    }

    // `final = false` leaves the run open so a test can continue it to a later horizon.
    process::KpStatus run(double until, bool final = true) { return net_->run_until(sec(until), final); }
    BgpNode& node(const std::string& name) { return nodes_.at(name); }
    SpeakerRuntime* speaker(const std::string& name) { return speaker_of(nodes_.at(name).bgp); }
    LocalSystemInfo* local(const std::string& name) {
        SpeakerRuntime* rt = speaker(name);
        return rt == nullptr ? nullptr : &rt->local;
    }
    std::vector<process::Sample> stat(const std::string& name, std::string_view stat_name,
                                      int index = process::kStatIndexNone) const {
        const auto* v = net_->local_stat(nodes_.at(name).bgp, stat_name, index);
        return v == nullptr ? std::vector<process::Sample>{} : *v;
    }
    // The non-zero samples of a pulse statistic, i.e. how many events it recorded.
    std::size_t stat_events(const std::string& name, std::string_view stat_name,
                            int index = process::kStatIndexNone) const {
        const auto s = stat(name, stat_name, index);
        return static_cast<std::size_t>(
            std::count_if(s.begin(), s.end(), [](const process::Sample& x) { return x.value != 0.0; }));
    }
    // The child process that serves a node's connection to `peer_addr`, or nullptr.
    BgpConn* child(const std::string& name, std::string_view peer_addr) {
        LocalSystemInfo* l = local(name);
        if (l == nullptr) return nullptr;
        process::ProcessorModule* m = net_->module(nodes_.at(name).bgp);
        if (m == nullptr) return nullptr;
        for (const ConnInfoPtr& c : l->conn_list) {
            if (!(c->neighbor_ip_address.v4 == a4(peer_addr))) continue;
            return dynamic_cast<BgpConn*>(m->process(c->bgp_connection_prohandle));
        }
        return nullptr;
    }
    ConnInfo* conn(const std::string& name, std::string_view peer_addr) {
        LocalSystemInfo* l = local(name);
        if (l == nullptr) return nullptr;
        for (const ConnInfoPtr& c : l->conn_list) {
            if (c->neighbor_ip_address.v4 == a4(peer_addr)) return c.get();
        }
        return nullptr;
    }

    // The state of a node's connection to `peer_addr`, or nullopt when there is none.
    std::optional<ConnState> conn_state(const std::string& name, std::string_view peer_addr) {
        LocalSystemInfo* l = local(name);
        if (l == nullptr) return std::nullopt;
        for (const ConnInfoPtr& c : l->conn_list) {
            if (c->neighbor_ip_address.v4 == a4(peer_addr)) return c->bgp_connection_state;
        }
        return std::nullopt;
    }
    std::size_t established(const std::string& name) {
        LocalSystemInfo* l = local(name);
        if (l == nullptr) return 0;
        return static_cast<std::size_t>(std::count_if(l->conn_list.begin(), l->conn_list.end(),
                                                      [](const ConnInfoPtr& c) {
                                                          return c->bgp_connection_state ==
                                                                 ConnState::Established;
                                                      }));
    }

private:
    std::unique_ptr<process::Network> net_;
    std::shared_ptr<RelayScript> relay_ = std::make_shared<RelayScript>();
    std::map<std::string, BgpNode> nodes_;
};

// A plain one-family neighbour row.
inline NeighborConfig peer_row(std::string_view address, AsNumber remote_as) {
    NeighborConfig n;
    n.address = a4(address);
    n.remote_as = remote_as;
    NeighborAfConfig af;
    af.family = AddrFamily::Ipv4;
    n.families.push_back(af);
    return n;
}

// A setup with one IPv4 address family and the given `network` statements.
inline BgpSetup speaker_setup(AsNumber as, std::vector<std::string> networks = {}) {
    BgpSetup s;
    s.as_number = as;
    s.config.router.as_number = as;
    AddrFamilyConfig af;
    af.family = AddrFamily::Ipv4;
    for (const std::string& text : networks) {
        const Ipv4Prefix prefix = p4(text);
        af.network_statements.push_back(NetworkStatement{prefix.network(), prefix.length()});
    }
    s.config.families.push_back(af);
    return s;
}

}  // namespace netlab::bgp::testing
