#pragma once
// A line topology of routers, each running the routing core's control-plane process plus two
// routing protocols written on `netlab::process`: a small distance-vector protocol that floods
// its LAN prefix hop by hop, and a second protocol that originates whatever is redistributed
// into it. It is the scenario the convergence and determinism tests share.
//
// Node i (0 <= i < N) has
//   IF0  10.i.0.1/24          its LAN, the prefix it advertises
//   IF1  172.16.(i-1).2/24    the link towards node i-1 (absent on node 0)
//   IF2  172.16.i.1/24        the link towards node i+1 (absent on the last node)
// so the link between node i and node i+1 is 172.16.i.0/24 with node i at .1 and node i+1 at .2.
//
// The protocol modules of neighbouring nodes are joined by two packet streams with a one-way
// delay of `link_delay`, and nothing else crosses a node boundary. Node i therefore learns
// node j's LAN after |i - j| * link_delay, which is what the convergence test asserts.
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "netlab/process/kp.hpp"
#include "netlab/process/module.hpp"
#include "netlab/rtesupport/processes.hpp"
#include "netlab/rtesupport/registry.hpp"

namespace netlab::rtesupport::testing {

using namespace netlab::process;
using namespace netlab::process::kp;
using netlab::SimTime;
using netlab::netaddr::Ipv4Address;
using netlab::netaddr::Ipv4Prefix;

inline constexpr std::string_view kDvPdu = "rte_dv_pdu";

struct DvLink {
    int out_strm = 0;
    int in_strm = 0;
    std::int32_t iface = 0;
    Ipv4Address my_addr{};
    Ipv4Address peer_addr{};
};

struct DvConfig {
    std::string registry_name = "rip";
    RouteProto proto = RouteProto::Rip;
    std::int64_t admin_distance = 120;
    int node_index = 0;
    Ipv4Prefix lan{};
    std::vector<DvLink> links;
    bool floods = true;              // does it advertise over the links?
    bool redistribute_from_peer = false;  // install a matrix row from `peer_proto` into me
    RouteProto peer_proto = RouteProto::Ospf;
    bool originate_redistributed = false;  // install what is redistributed into me
};

struct DvRecord {
    std::vector<std::pair<SimTime, std::string>> installs;  // when each prefix was first installed
    std::size_t advertisements_sent = 0;
    std::size_t advertisements_received = 0;
    std::size_t redistributions = 0;
    std::vector<RedistType> redist_types;
};

// The per-module configuration and records, guarded because the partitions of a threaded run
// touch them concurrently during initialisation.
class DvRegistry {
public:
    static DvRegistry& get() {
        static DvRegistry r;
        return r;
    }
    void set(ObjId module, DvConfig cfg) {
        const std::lock_guard<std::mutex> lock(mu_);
        cfgs_[module] = std::move(cfg);
    }
    DvConfig config(ObjId module) {
        const std::lock_guard<std::mutex> lock(mu_);
        const auto it = cfgs_.find(module);
        return it == cfgs_.end() ? DvConfig{} : it->second;
    }
    std::shared_ptr<DvRecord> make_record(ObjId module) {
        const std::lock_guard<std::mutex> lock(mu_);
        auto r = std::make_shared<DvRecord>();
        recs_[module] = r;
        return r;
    }
    std::shared_ptr<DvRecord> record(ObjId module) {
        const std::lock_guard<std::mutex> lock(mu_);
        const auto it = recs_.find(module);
        return it == recs_.end() ? nullptr : it->second;
    }
    void clear() {
        const std::lock_guard<std::mutex> lock(mu_);
        cfgs_.clear();
        recs_.clear();
    }

private:
    std::mutex mu_;
    std::map<ObjId, DvConfig> cfgs_;
    std::map<ObjId, std::shared_ptr<DvRecord>> recs_;
};

// The distance-vector protocol. It is woken by the routing core, discovers IP through the
// process registry, registers itself with the common route table and then floods.
class DvProto final : public Process {
public:
    static constexpr std::string_view kModelName = "rte_dv_proto";
    static const FsmDef& table() {
        static const FsmDef def = [] {
            FsmDef d;
            d.model = std::string(kModelName);
            d.initial = "init";
            d.states = {{"init", true, "init_enter", "", "registers in the process registry"},
                        {"idle", false, "", "idle_exit", "the operational state"}};
            d.transitions = {{"init", "idle", "", "", "tr_0"}, {"idle", "idle", "", "", "tr_1"}};
            d.intrpts.begsim = true;
            return d;
        }();
        return def;
    }
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override {
        b.exec("init_enter", &DvProto::init_enter);
        b.exec("idle_exit", &DvProto::idle_exit);
    }

private:
    void init_enter() {
        module_ = op_id_self().value_or(kInvalidObjId);
        node_ = op_id_parent(module_).value_or(kInvalidObjId);
        cfg_ = DvRegistry::get().config(module_);
        rec_ = DvRegistry::get().make_record(module_);
        (void)oms::oms_pr_process_register(node_, module_, self(), cfg_.registry_name);
        (void)oms::oms_pr_attr_set(self(), "protocol", AttrValue{cfg_.registry_name});
    }

    CommonRouteTable* table_ptr() {
        if (core_ != nullptr) return &core_->table;
        const IpDiscovery ip = discover_ip(node_);
        if (!ip.ok) return nullptr;
        core_ = core_of(ip.module);
        return core_ != nullptr ? &core_->table : nullptr;
    }

    void idle_exit() {
        const auto type = op_intrpt_type().value_or(IntrptType::Invalid);
        const int code = op_intrpt_code().value_or(0);
        if (type == IntrptType::Stream) {
            on_advertisement();
            return;
        }
        if (code == kCodeRedistribute) {
            on_redistribution();
            return;
        }
        if (code == kCodeWakeOperate || code == kCodeWakeImport) on_wake();
    }

    void on_wake() {
        CommonRouteTable* t = table_ptr();
        if (t == nullptr) return;
        id_ = routeproc_id(cfg_.proto);
        t->install_routing_process(id_, self());
        if (cfg_.redistribute_from_peer) {
            (void)t->install_redist_matrix_entry(id_, routeproc_id(cfg_.peer_proto), 1, kBgpNotBgp, Family::Ipv4,
                                                 nullptr);
        }
        if (!cfg_.floods) return;
        originated_.insert(cfg_.lan.network().value());
        for (const DvLink& l : cfg_.links) advertise(l, cfg_.lan, 0);
    }

    void advertise(const DvLink& l, const Ipv4Prefix& prefix, std::int64_t metric) {
        auto pk = op_pk_create_fmt(kDvPdu);
        if (!pk) return;
        (void)op_pk_nfd_set_int64(*pk, "prefix", static_cast<std::int64_t>(prefix.network().value()));
        (void)op_pk_nfd_set_int32(*pk, "length", static_cast<std::int32_t>(prefix.length()));
        (void)op_pk_nfd_set_int64(*pk, "metric", metric);
        (void)op_pk_nfd_set_int64(*pk, "origin", static_cast<std::int64_t>(l.my_addr.value()));
        ++rec_->advertisements_sent;
        (void)op_pk_send(std::move(*pk), l.out_strm);
    }

    void on_advertisement() {
        const auto strm = op_intrpt_strm();
        if (!strm) return;
        auto pk = op_pk_get(*strm);
        if (!pk) return;
        ++rec_->advertisements_received;
        const auto net = op_pk_nfd_get_int64(*pk, "prefix").value_or(0);
        const auto len = op_pk_nfd_get_int32(*pk, "length").value_or(0);
        const auto metric = op_pk_nfd_get_int64(*pk, "metric").value_or(0);
        const auto origin = op_pk_nfd_get_int64(*pk, "origin").value_or(0);
        (void)op_pk_destroy(*pk);
        CommonRouteTable* t = table_ptr();
        if (t == nullptr) return;
        const Ipv4Prefix prefix{Ipv4Address{static_cast<std::uint32_t>(net)}, static_cast<unsigned>(len)};
        const DvLink* in = nullptr;
        for (const DvLink& l : cfg_.links) {
            if (l.in_strm == *strm) in = &l;
        }
        if (in == nullptr) return;
        if (prefix.network() == cfg_.lan.network()) return;  // my own prefix, never re-learned
        if (originated_.contains(prefix.network().value())) return;
        AddRequest req;
        req.prefix = Prefix::v4(prefix);
        req.next_hop = Address::v4(Ipv4Address{static_cast<std::uint32_t>(origin)});
        req.port = PortInfo{in->iface, 0};
        req.metric = static_cast<double>(metric + 1);
        req.proto = id_;
        req.admin_distance = cfg_.admin_distance;
        const AddResult r = t->add(req);
        if (r.outcome != AddOutcome::Created && r.outcome != AddOutcome::Replaced) return;
        originated_.insert(prefix.network().value());
        rec_->installs.emplace_back(op_sim_time().value_or(SimTime{}), prefix.to_string());
        for (const DvLink& l : cfg_.links) {
            if (l.in_strm == in->in_strm) continue;  // never back the way it came
            advertise(l, prefix, metric + 1);
        }
    }

    void on_redistribution() {
        RedistInfoPayload* p = redist_payload_of_current_interrupt();
        if (p == nullptr) return;
        ++rec_->redistributions;
        rec_->redist_types.push_back(p->redist_type);
        const RouteEntry entry = p->rte_table_entry;
        const RedistType type = p->redist_type;
        CommonRouteTable::redist_info_destroy(p);
        if (!cfg_.originate_redistributed) return;
        if (type != RedistType::Add && type != RedistType::Update) return;
        if (entry.dest_prefix.family != Family::Ipv4) return;
        const std::uint32_t key = entry.dest_prefix.a4.value();
        if (originated_.contains(key)) return;
        CommonRouteTable* t = table_ptr();
        if (t == nullptr || entry.next_hop_list.empty()) return;
        originated_.insert(key);
        AddRequest req;
        req.prefix = entry.dest_prefix;
        req.next_hop = entry.next_hop_list.front().next_hop;
        req.port = entry.next_hop_list.front().port;
        req.metric = entry.next_hop_list.front().route_metric + 1;
        req.proto = routeproc_id(cfg_.proto);
        req.admin_distance = cfg_.admin_distance;
        req.opt.indirect_next_hop = true;
        const AddResult r = t->add(req);
        if (r.outcome == AddOutcome::Created || r.outcome == AddOutcome::Replaced) {
            rec_->installs.emplace_back(op_sim_time().value_or(SimTime{}), entry.dest_prefix.to_string());
        }
    }

    ObjId module_ = kInvalidObjId;
    ObjId node_ = kInvalidObjId;
    DvConfig cfg_{};
    std::shared_ptr<DvRecord> rec_;
    RoutingCore* core_ = nullptr;
    RouteProcId id_ = routeproc_id(RouteProto::Rip);
    std::set<std::uint32_t> originated_;
};

// One line-topology scenario.
struct DvScenario {
    std::unique_ptr<Network> net;
    std::vector<ObjId> nodes;
    std::vector<ObjId> ip_modules;
    std::vector<ObjId> rip_modules;
    std::vector<ObjId> ospf_modules;

    DvScenario(int node_count, SimTime link_delay, NetworkConfig cfg, bool with_second_protocol) {
        clear_core_setups();
        DvRegistry::get().clear();
        route_info_store().clear();
        net = std::make_unique<Network>(cfg);
        register_models(net->models());
        (void)net->models().add<DvProto>(std::string(DvProto::kModelName));
        register_formats(net->formats());
        packet::FormatDef pdu;
        pdu.name = std::string(kDvPdu);
        // 64-bit integer fields: an IPv4 address with the top bit set does not fit a signed
        // 32-bit field, and the packet module refuses a value its field cannot hold.
        pdu.fields = {packet::FieldDef::int_("prefix", 64), packet::FieldDef::int_("length", 32),
                      packet::FieldDef::int_("metric", 32), packet::FieldDef::int_("origin", 64)};
        (void)net->formats().add(pdu);

        const auto partitions = cfg.partitions == 0 ? 1u : cfg.partitions;
        for (int i = 0; i < node_count; ++i) {
            const auto part = static_cast<kernel::PartitionId>(static_cast<unsigned>(i) % partitions);
            nodes.push_back(*net->add_node("R" + std::to_string(i), part));
        }
        for (int i = 0; i < node_count; ++i) {
            ModuleAttrs a;
            a.process_model = std::string(RteSupport::kModelName);
            ip_modules.push_back(*net->add_module(nodes[static_cast<std::size_t>(i)], "ip", ModuleKind::Processor, a));
            ModuleAttrs b;
            b.process_model = std::string(DvProto::kModelName);
            rip_modules.push_back(
                *net->add_module(nodes[static_cast<std::size_t>(i)], "rip", ModuleKind::Processor, b));
            if (with_second_protocol) {
                ospf_modules.push_back(
                    *net->add_module(nodes[static_cast<std::size_t>(i)], "ospf", ModuleKind::Processor, b));
            }
        }
        // Streams between the protocol modules of neighbouring nodes, both ways. At node i the
        // stream and interface towards i+1 is index `up_index(i)` and the one towards i-1 is
        // always index 1, so node 0 and the last node have one link interface and the others two.
        for (int i = 0; i + 1 < node_count; ++i) {
            StreamAttrs up;
            up.src_index = up_index(i);
            up.dest_index = 1;
            up.delay = link_delay;
            (void)net->add_stream(rip_modules[static_cast<std::size_t>(i)],
                                  rip_modules[static_cast<std::size_t>(i + 1)], up);
            StreamAttrs down;
            down.src_index = 1;
            down.dest_index = up_index(i);
            down.delay = link_delay;
            (void)net->add_stream(rip_modules[static_cast<std::size_t>(i + 1)],
                                  rip_modules[static_cast<std::size_t>(i)], down);
        }
        for (int i = 0; i < node_count; ++i) {
            set_core_setup(ip_modules[static_cast<std::size_t>(i)], node_setup(i, node_count));
            DvRegistry::get().set(rip_modules[static_cast<std::size_t>(i)], rip_config(i, node_count));
            if (with_second_protocol) {
                DvRegistry::get().set(ospf_modules[static_cast<std::size_t>(i)], ospf_config(i));
            }
        }
    }
    ~DvScenario() {
        net.reset();
        clear_core_setups();
        DvRegistry::get().clear();
        route_info_store().clear();
    }
    DvScenario(const DvScenario&) = delete;
    DvScenario& operator=(const DvScenario&) = delete;

    static Ipv4Address lan_addr(int i) {
        return Ipv4Address{static_cast<std::uint32_t>(0x0A000001u + (static_cast<std::uint32_t>(i) << 16))};
    }
    static Ipv4Prefix lan(int i) { return Ipv4Prefix{lan_addr(i), 24}; }
    // The link between node i and node i+1 is 172.16.i.0/24.
    static Ipv4Address link_addr(int link, int which) {
        return Ipv4Address{static_cast<std::uint32_t>(0xAC100000u + (static_cast<std::uint32_t>(link) << 8) +
                                                      static_cast<std::uint32_t>(which))};
    }

    // The stream (and interface) index node i uses towards node i+1.
    static int up_index(int i) { return i == 0 ? 1 : 2; }

    static CoreSetup node_setup(int i, int count) {
        CoreSetup s;
        s.gateway = true;
        s.record_history = true;  // the tests inspect the table's statistic and convergence history
        auto add = [&s](const std::string& name, Ipv4Address a, std::int32_t row, std::uint32_t protos) {
            netlab::ip::Iface f;
            f.name = name;
            f.primary.addr = a;
            f.primary.prefix = Ipv4Prefix{a, 24};
            f.has_address = true;
            f.addr_index = row;
            f.config_row = row;
            f.in_strm = row;
            f.out_strm = row;
            f.routing_protocols = protos;
            s.ifaces.add(f);
        };
        add("IF0", lan_addr(i), 0, rte_bit::rip | rte_bit::ospf);
        if (i > 0) add("IF1", link_addr(i - 1, 2), 1, rte_bit::rip);
        if (i + 1 < count) {
            add(i == 0 ? "IF1" : "IF2", link_addr(i, 1), up_index(i), rte_bit::rip);
        }
        return s;
    }

    static DvConfig rip_config(int i, int count) {
        DvConfig c;
        c.registry_name = "rip";
        c.proto = RouteProto::Rip;
        c.admin_distance = 120;
        c.node_index = i;
        c.lan = lan(i);
        c.floods = true;
        // Towards i-1: my address is link_addr(i-1, 2), the peer's is link_addr(i-1, 1).
        if (i > 0) c.links.push_back(DvLink{1, 1, 1, link_addr(i - 1, 2), link_addr(i - 1, 1)});
        // Towards i+1: my address is link_addr(i, 1), the peer's is link_addr(i, 2).
        if (i + 1 < count) {
            c.links.push_back(DvLink{up_index(i), up_index(i), up_index(i), link_addr(i, 1), link_addr(i, 2)});
        }
        return c;
    }

    static DvConfig ospf_config(int i) {
        DvConfig c;
        c.registry_name = "ospf";
        c.proto = RouteProto::Ospf;
        c.admin_distance = 110;
        c.node_index = i;
        c.lan = lan(i);
        c.floods = false;
        c.redistribute_from_peer = true;
        c.peer_proto = RouteProto::Rip;
        c.originate_redistributed = true;
        return c;
    }

    void run(double seconds) { (void)net->run_until(SimTime::from_seconds(seconds)); }

    RoutingCore* core(int i) { return core_of(ip_modules[static_cast<std::size_t>(i)]); }

    // A text digest of every node's forwarding table and of what every protocol saw: a pure
    // function of the simulation's results, in a fixed order.
    std::string digest() {
        std::string out;
        for (std::size_t i = 0; i < ip_modules.size(); ++i) {
            out += "node " + std::to_string(i) + "\n";
            RoutingCore* c = core(static_cast<int>(i));
            if (c == nullptr) {
                out += "  (no core)\n";
                continue;
            }
            for (const RouteEntry* e : c->table.entries()) {
                out += "  " + e->dest_prefix.to_string() + " " + std::string(proto_name(protocol_of(e->route_src_proto))) +
                       " d=" + std::to_string(e->admin_distance) + " hops=";
                for (const NextHop& h : e->next_hop_list) {
                    out += h.next_hop.to_string() + "@" + std::to_string(h.port.iface) + "/" +
                           std::to_string(static_cast<std::int64_t>(h.route_metric)) + ",";
                }
                out += " bk=" + std::to_string(e->backup_list.size()) + "\n";
            }
            out += "  golr=";
            out += c->table.gateway_of_last_resort() != nullptr ? c->table.gateway_of_last_resort()->dest_prefix.to_string()
                                                                : std::string("none");
            out += " entries=" + std::to_string(c->table.num_entries());
            out += " injections=" + std::to_string(c->redist_injections) + "\n";
            for (const ObjId m : {rip_modules[i], i < ospf_modules.size() ? ospf_modules[i] : kInvalidObjId}) {
                if (m == kInvalidObjId) continue;
                const auto r = DvRegistry::get().record(m);
                if (!r) continue;
                out += "  proto sent=" + std::to_string(r->advertisements_sent) +
                       " recv=" + std::to_string(r->advertisements_received) +
                       " redist=" + std::to_string(r->redistributions) + " installs=";
                for (const auto& [at, prefix] : r->installs) {
                    out += prefix + "@" + std::to_string(at.ps()) + ",";
                }
                out += "\n";
            }
        }
        return out;
    }
};

}  // namespace netlab::rtesupport::testing
