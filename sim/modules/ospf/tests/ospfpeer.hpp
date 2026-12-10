#pragma once
// A programmable peer at the ip_encap seam.
//
// The real environment of an `ospf` module is `ip_encap`: it hands OSPF packets up on stream 0
// with an `ip_encap_ind_v4` ICI installed, and takes them back down on stream 0 with an
// `ip_encap_req_v4` ICI installed. This harness puts a scriptable module in that position, so a
// test can deliver a hand-crafted packet to a running OSPF process and see exactly what comes
// back -- which is what the database-exchange and LSA-arrival rules need.
//
// The node still carries a real `ip` module, because that is where OSPF reads its interface
// table and installs its routes.
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "netlab/ip/ip.hpp"
#include "netlab/ospf/processes.hpp"
#include "netlab/process/module.hpp"
#include "ospffix.hpp"

namespace netlab::ospf::testing {

using namespace netlab::process;
namespace ipm = netlab::ip;

// One packet the peer saw coming down from OSPF.
struct Seen {
    SimTime time{};
    MsgType type = MsgType::Hello;
    std::uint64_t bits = 0;
    Ipv4Address dest{};
    std::int32_t out_iface = -1;
    std::optional<HelloFields> hello;
    std::optional<DbaseDescFields> dd;
    std::optional<LsRequestFields> lsr;
    std::optional<LsUpdateFields> lsu;
    std::optional<LsAckFields> ack;
};

struct PeerConfig {
    // Each entry runs inside the peer's own process invocation at its time.
    std::vector<std::pair<double, std::function<void()>>> events;
    std::vector<Seen> log;
};
// The configuration is held by shared_ptr and handed to the process by its factory, so two
// fixtures can be alive at once -- object ids repeat across Networks, which a global store
// keyed by object id could not survive.
using PeerConfigPtr = std::shared_ptr<PeerConfig>;

// Sends `pk` up to OSPF with the indication ICI the real ip_encap installs. Must be called from
// inside the peer's invocation.
inline void peer_send_up(packet::Packet pk, Ipv4Address src, Ipv4Address dest, Ipv4Address iface_addr,
                         std::int32_t iface_index, std::uint32_t mtu = 1500) {
    using namespace kp;
    auto ici = op_ici_create(ipm::fmt_name::encap_ind_v4);
    if (!ici) {
        (void)op_pk_destroy(pk);
        return;
    }
    (void)op_ici_attr_set_int64(*ici, "src_addr", static_cast<std::int64_t>(src.value()));
    (void)op_ici_attr_set_int64(*ici, "dest_addr", static_cast<std::int64_t>(dest.value()));
    (void)op_ici_attr_set_int64(*ici, "interface_received", static_cast<std::int64_t>(iface_addr.value()));
    (void)op_ici_attr_set_int32(*ici, "incoming_intf_index", iface_index);
    (void)op_ici_attr_set_int32(*ici, "iface_mtu", static_cast<std::int32_t>(mtu));
    (void)op_ici_install(std::move(*ici));
    (void)op_pk_send(std::move(pk), 0);
    (void)op_ici_install(std::nullopt);
}

class PeerProcess final : public Process {
public:
    explicit PeerProcess(PeerConfigPtr cfg) : cfg_(std::move(cfg)) {}
    static constexpr std::string_view kModelName = "ospf_test_peer";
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
        b.exec("init_enter", &PeerProcess::init_enter);
        b.exec("idle_exit", &PeerProcess::idle_exit);
    }

private:
    void init_enter() {
        using namespace kp;
        module_ = op_id_self().value_or(kInvalidObjId);
        if (!cfg_) return;
        for (std::size_t k = 0; k < cfg_->events.size(); ++k) {
            (void)op_intrpt_schedule_self(SimTime::from_seconds(cfg_->events[k].first), static_cast<int>(k));
        }
    }

    void idle_exit() {
        using namespace kp;
        const IntrptType t = op_intrpt_type().value_or(IntrptType::Invalid);
        if (t == IntrptType::Self) {
            if (!cfg_) return;
            const auto k = static_cast<std::size_t>(op_intrpt_code().value_or(-1));
            if (k < cfg_->events.size() && cfg_->events[k].second) cfg_->events[k].second();
            return;
        }
        if (t != IntrptType::Stream) return;
        auto pk = op_pk_get(op_intrpt_strm().value_or(0));
        if (!pk) return;
        if (cfg_) {
            Seen s;
            s.time = op_sim_time().value_or(SimTime{});
            s.bits = pk->size_bits();
            if (const packet::Ici* ici = op_intrpt_ici().value_or(nullptr); ici != nullptr) {
                if (auto v = ici->get_int("dest_addr")) s.dest = Ipv4Address{static_cast<std::uint32_t>(*v)};
                if (auto v = ici->get_int("out_intf_index")) s.out_iface = static_cast<std::int32_t>(*v);
            }
            if (const auto ty = packet_type(*pk); ty) {
                s.type = *ty;
                switch (*ty) {
                    case MsgType::Hello: s.hello = parse_hello(*pk); break;
                    case MsgType::DbaseDesc: s.dd = parse_dbase_desc(*pk); break;
                    case MsgType::LsRequest: s.lsr = parse_ls_request(*pk); break;
                    case MsgType::LsUpdate: s.lsu = parse_ls_update(*pk); break;
                    case MsgType::LsAck: s.ack = parse_ls_ack(*pk); break;
                }
                cfg_->log.push_back(std::move(s));
            }
        }
        (void)op_pk_destroy(*pk);
    }

    ObjId module_ = kInvalidObjId;
    PeerConfigPtr cfg_;
};

// One node: ospf + peer + ip, with the ospf <-> peer stream pair.
class PeerFixture {
public:
    PeerFixture(std::string_view router_id, std::vector<std::pair<std::string, std::string>> ifaces,
                InterfaceType type = InterfaceType::PtToPt, std::uint64_t seed = 1,
                std::uint32_t mtu = 1500) {
        clear_ospf_setups();
        cfg_ = std::make_shared<PeerConfig>();
        NetworkConfig cfg;
        cfg.seed = seed;
        net_ = std::make_unique<Network>(cfg);
        ipm::register_models(*net_);
        register_models(net_->models());
        register_formats(net_->formats());
        auto shared = cfg_;
        (void)net_->models().add(std::string(PeerProcess::kModelName),
                                 [shared] { return std::unique_ptr<Process>(std::make_unique<PeerProcess>(shared)); });
        node_ = *net_->add_node("R");

        ModuleAttrs a;
        a.process_model = std::string(OspfRoot::kModelName);
        ospf_ = *net_->add_module(node_, "ospf", ModuleKind::Processor, a);
        ModuleAttrs p;
        p.process_model = std::string(PeerProcess::kModelName);
        peer_ = *net_->add_module(node_, "peer", ModuleKind::Processor, p);
        ModuleAttrs i;
        i.process_model = std::string(ipm::kModelDispatch);
        ip_ = *net_->add_module(node_, "ip", ModuleKind::Processor, i);
        (void)net_->add_stream(ospf_, peer_, StreamAttrs{0, 0, SimTime{}, IntrptMethod::Scheduled});
        (void)net_->add_stream(peer_, ospf_, StreamAttrs{0, 0, SimTime{}, IntrptMethod::Scheduled});

        ipm::NodeIpConfig ipcfg;
        ipcfg.gateway = true;
        ipcfg.processing.forwarding_rate = -1;
        for (std::size_t k = 0; k < ifaces.size(); ++k) {
            ipm::IfaceConfig f;
            f.name = "IF" + std::to_string(k);
            f.address = ifaces[k].first;
            f.subnet_mask = ifaces[k].second;
            f.speed = 1e7;
            f.mtu = mtu;
            f.routing_protocols = 1u << 2;
            ipcfg.interfaces.push_back(f);
        }
        ipcfg.loopbacks.push_back(ipm::default_loopback());
        ipm::apply_config(*net_, ip_, ipcfg);

        OspfSetup setup;
        setup.sim_efficiency = false;
        setup.record_history = true;
        ProcessConfig pc;
        pc.router_id_text = std::string(router_id);
        pc.start_time_fixed = 1.0;
        setup.processes = {pc};
        for (std::size_t k = 0; k < ifaces.size(); ++k) {
            InterfaceConfig ic;
            ic.name = "IF" + std::to_string(k);
            ic.iface_index = static_cast<std::int32_t>(k);
            ic.type = type;
            setup.interfaces.push_back(ic);
        }
        set_ospf_setup(ospf_, std::move(setup));
    }
    ~PeerFixture() {
        net_.reset();
        clear_ospf_setups();
    }
    PeerFixture(const PeerFixture&) = delete;
    PeerFixture& operator=(const PeerFixture&) = delete;

    // Must be called before the run: the peer schedules its events at begsim.
    void script(std::vector<std::pair<double, std::function<void()>>> events) {
        cfg_->events = std::move(events);
    }

    KpStatus run(double seconds, bool final = true) {
        return net_->run_until(SimTime::from_seconds(seconds), final);
    }
    Network& net() { return *net_; }
    ObjId ospf_module() const { return ospf_; }
    OspfModuleData* data() {
        ProcessorModule* m = net_->module(ospf_);
        return m == nullptr ? nullptr : static_cast<OspfModuleData*>(m->modmem());
    }
    OspfRouter* router() {
        OspfModuleData* md = data();
        return md == nullptr ? nullptr : md->router_at(0);
    }
    const std::vector<Seen>& seen() const { return cfg_->log; }
    std::size_t count(MsgType t) const {
        std::size_t n = 0;
        for (const Seen& s : cfg_->log) {
            if (s.type == t) ++n;
        }
        return n;
    }
    const Seen* last(MsgType t) const {
        for (auto it = cfg_->log.rbegin(); it != cfg_->log.rend(); ++it) {
            if (it->type == t) return &*it;
        }
        return nullptr;
    }

private:
    std::unique_ptr<Network> net_;
    ObjId node_ = kInvalidObjId;
    ObjId ospf_ = kInvalidObjId;
    ObjId peer_ = kInvalidObjId;
    ObjId ip_ = kInvalidObjId;
    PeerConfigPtr cfg_;
};

// The LSA list of one type in the router's first area.
inline const std::vector<LsaRef>* lsas_of(OspfRouter& r, LsaType t) {
    if (r.areas.empty()) return nullptr;
    return r.areas.front()->list_for(t);
}

// A Hello as a neighbour on `iface_addr`'s subnet would send it.
inline packet::Packet make_hello(Ipv4Address router_id, Ipv4Address mask, bool list_us, Ipv4Address our_id,
                                 int priority = 1, Ipv4Address dr = {}, Ipv4Address bdr = {},
                                 double hello_interval = 10.0, double dead_interval = 40.0,
                                 bool e_bit = true) {
    HelloFields f;
    f.hdr.router_id = router_id;
    f.hdr.area_id = Ipv4Address{};
    f.hdr.ospf_version = 2;
    f.network_mask = mask;
    f.hello_interval = hello_interval;
    f.dead_interval = dead_interval;
    f.router_priority = priority;
    f.designated_router = dr;
    f.backup_designated_router = bdr;
    f.options = e_bit ? msg_option::kExt : 0;
    if (list_us) f.neighbors.push_back(our_id);
    auto pk = build_hello(f);
    return pk ? std::move(*pk) : packet::Packet{};
}

inline packet::Packet make_dd(Ipv4Address router_id, int flags, std::int32_t seq,
                              std::vector<LsaHeader> headers = {}, int options = msg_option::kExt) {
    DbaseDescFields f;
    f.hdr.router_id = router_id;
    f.hdr.ospf_version = 2;
    f.options = options;
    f.ims_bits = flags;
    f.sequence_number = seq;
    f.headers = std::move(headers);
    auto pk = build_dbase_desc(f);
    return pk ? std::move(*pk) : packet::Packet{};
}

inline packet::Packet make_lsu(Ipv4Address router_id, std::vector<Lsa> lsas) {
    LsUpdateFields f;
    f.hdr.router_id = router_id;
    f.hdr.ospf_version = 2;
    f.lsas = std::move(lsas);
    auto pk = build_ls_update(f);
    return pk ? std::move(*pk) : packet::Packet{};
}

inline packet::Packet make_lsr(Ipv4Address router_id, std::vector<LsaHeader> headers) {
    LsRequestFields f;
    f.hdr.router_id = router_id;
    f.hdr.ospf_version = 2;
    f.headers = std::move(headers);
    auto pk = build_ls_request(f);
    return pk ? std::move(*pk) : packet::Packet{};
}

inline packet::Packet make_lsack(Ipv4Address router_id, std::vector<LsaHeader> headers) {
    LsAckFields f;
    f.hdr.router_id = router_id;
    f.hdr.ospf_version = 2;
    f.headers = std::move(headers);
    auto pk = build_ls_ack(f);
    return pk ? std::move(*pk) : packet::Packet{};
}

// A router-LSA of some other router, with one stub link.
inline Lsa make_router_lsa(Ipv4Address router_id, std::string_view stub_net, int cost, std::int32_t seq,
                           int age = 0) {
    Lsa l;
    l.header = lsa_header_create(LsaType::RouterLinks, router_id, router_id, seq);
    l.header.age = age;
    RouterLink k;
    k.link_id = a4(stub_net);
    k.link_data = a4("255.255.255.0");
    k.link_type = RouterLinkType::StubNet;
    k.link_cost = cost;
    l.router.links.push_back(k);
    return l;
}

}  // namespace netlab::ospf::testing
