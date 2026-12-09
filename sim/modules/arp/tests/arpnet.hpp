#pragma once
// Test fixture: nodes of `ip` + `arp` + `mac`, where `ip` and `mac` are deliberately minimal
// stand-ins for the modules of the later waves. They do exactly what ARP needs from its
// neighbours and nothing else:
//
//   * the IP stub publishes `protocol` = "ip", `module objid` and `module data` (the interface
//     table) in the process registry, hands packets down on a script and records what comes up;
//   * the MAC stub publishes `protocol` = "mac", `module objid` and `address`, and relays a
//     frame to its peers over a stream whose delay stands for transmission + propagation.
//
// Every MAC is wired to every other MAC, so a broadcast reaches all of them and a unicast
// reaches exactly the addressed one. The latency of one frame is therefore the stream delay,
// which makes the timing of an exchange a closed form the tests assert on.
#include <algorithm>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <tuple>
#include <string>
#include <utility>
#include <vector>

#include "netlab/arp/models.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/module.hpp"
#include "netlab/process/process.hpp"

namespace netlab::arp::testing {

using namespace netlab::process;
using namespace netlab::process::kp;

inline SimTime sec(double s) { return SimTime::from_seconds(s); }
inline SimTime us(double v) { return SimTime::from_seconds(v * 1e-6); }

// ---- the IP stub -------------------------------------------------------------------------------

// One scripted hand-down: "at `at`, ask ARP to resolve `next_hop` for a packet of `size_bits`".
struct IpRequest {
    SimTime at{};
    netaddr::Ipv4Address next_hop{};
    std::uint64_t size_bits = 1000;
    std::int32_t minor_port = 0;
    std::int64_t src_mac_addr = kMacBroadcast;  // HSRP virtual MAC, -1 = none
    std::int32_t family = kAddrFamilyV4;
};

// What came back up from ARP.
struct IpIndication {
    SimTime at{};
    packet::PacketId pk = 0;
    std::uint64_t size_bits = 0;
    std::int32_t minor_port = kMinorPortNone;
    bool had_ici = false;
};

struct IpHooks {
    IpInterfaceTable* table = nullptr;
    std::vector<IpRequest> script;
    // results
    std::vector<IpIndication> up;
    std::uint64_t sent_down = 0;
};

class IpStub final : public Process {
public:
    explicit IpStub(std::shared_ptr<IpHooks> h) : hooks_(std::move(h)) {
        def_.model = "test_ip";
        def_.initial = "init";
        def_.states = {{"init", true, "init", "", ""}, {"idle", false, "", "handle", ""}};
        def_.transitions = {{"init", "idle", "default", "", "tr_0"}, {"idle", "idle", "", "", "tr_1"}};
        def_.intrpts.begsim = true;
    }
    const FsmDef& fsm() const override { return def_; }
    void bind(Binder& b) override {
        b.exec("init", &IpStub::init_enter);
        b.exec("handle", &IpStub::handle);
    }

private:
    void init_enter() {
        const ObjId me = op_id_self().value_or(kInvalidObjId);
        Network* net = op_kp_network();
        if (net && hooks_->table) (void)publish_ip_module_data(*net, self(), me, *hooks_->table);
        for (std::size_t i = 0; i < hooks_->script.size(); ++i)
            (void)op_intrpt_schedule_self(hooks_->script[i].at, static_cast<int>(i));
    }
    void handle() {
        const Interrupt& in = intrpt();
        if (in.type == IntrptType::Self) {
            const auto i = static_cast<std::size_t>(in.code);
            if (i >= hooks_->script.size()) return;
            const IpRequest& r = hooks_->script[i];
            auto pk = op_pk_create(r.size_bits);
            if (!pk) return;
            Network* net = op_kp_network();
            if (!net) return;
            packet::Ici ici = make_ip_arp_req_v4(net->formats());
            (void)op_ici_attr_set_int32(ici, ici_attr::next_addr_family, r.family);
            (void)op_ici_attr_set(ici, ici_attr::next_addr_v4,
                                  packet::Value{static_cast<std::uint64_t>(r.next_hop.value())});
            (void)op_ici_attr_set_int32(ici, ici_attr::minor_port, r.minor_port);
            (void)op_ici_attr_set_int64(ici, ici_attr::src_mac_addr, r.src_mac_addr);
            (void)op_ici_install(std::move(ici));
            ++hooks_->sent_down;
            (void)op_pk_send(std::move(*pk), 0);
            (void)op_ici_install(std::nullopt);
            return;
        }
        if (in.type != IntrptType::Stream) return;
        auto pk = op_pk_get(in.strm);
        if (!pk) return;
        IpIndication ind;
        ind.at = in.time;
        ind.pk = pk->id();
        ind.size_bits = pk->size_bits();
        if (in.ici) {
            ind.had_ici = true;
            ind.minor_port = op_ici_attr_get_int32(*in.ici, ici_attr::minor_port).value_or(kMinorPortNone);
        }
        hooks_->up.push_back(ind);
        (void)op_pk_destroy(*pk);
    }

    std::shared_ptr<IpHooks> hooks_;
    FsmDef def_;
};

// ---- the MAC stub ------------------------------------------------------------------------------

// One frame seen by a MAC on its way down to the medium.
struct MacFrame {
    SimTime at{};
    std::int64_t dest_addr = 0;
    std::int64_t src_addr = 0;
    std::int32_t protocol_type = 0;
    std::int32_t vlan_id = 0;
    std::uint64_t size_bits = 0;
    std::string format;
};

struct MacHooks {
    std::int64_t address = 0;
    bool promiscuous = false;
    // frames handed down by ARP (this MAC is the transmitter)
    std::vector<MacFrame> sent;
    // frames delivered up to ARP (this MAC is the receiver)
    std::vector<MacFrame> received;
    // frames discarded because they were addressed to somebody else
    std::uint64_t filtered = 0;
    // VLAN id this MAC stamps on an untagged frame going up (0 = untagged, as a real MAC would)
    std::int32_t rx_vlan_id = kVlanNullVid;
    bool use_rx_vlan_override = false;
};

// Several MACs of a run append to these vectors from different partitions.
inline std::mutex& mac_mutex() {
    static std::mutex m;
    return m;
}

class MacStub final : public Process {
public:
    explicit MacStub(std::shared_ptr<MacHooks> h) : hooks_(std::move(h)) {
        def_.model = "test_mac";
        def_.initial = "init";
        def_.states = {{"init", true, "init", "", ""}, {"idle", false, "", "handle", ""}};
        def_.transitions = {{"init", "idle", "default", "", "tr_0"}, {"idle", "idle", "", "", "tr_1"}};
        def_.intrpts.begsim = true;
    }
    const FsmDef& fsm() const override { return def_; }
    void bind(Binder& b) override {
        b.exec("init", &MacStub::init_enter);
        b.exec("handle", &MacStub::handle);
    }

private:
    void init_enter() {
        me_ = op_id_self().value_or(kInvalidObjId);
        const ObjId node = op_topo_parent(me_).value_or(kInvalidObjId);
        if (auto h = oms::oms_pr_process_register(node, me_, self(), "test_mac"); h) {
            (void)oms::oms_pr_attr_set(*h, "protocol", AttrValue{std::string("mac")});
            (void)oms::oms_pr_attr_set(*h, "mac_type", AttrValue{std::string("eth_hub")});
            (void)oms::oms_pr_attr_set(*h, "module objid", AttrValue{static_cast<std::int64_t>(me_)});
            (void)oms::oms_pr_attr_set(*h, "address", AttrValue{hooks_->address});
        }
    }

    // Peer MACs, resolved on first use: (out stream index, peer address).
    void resolve_peers() {
        if (peers_resolved_) return;
        peers_resolved_ = true;
        auto macs = oms::oms_pr_process_discover(kInvalidObjId, "", {{"protocol", AttrValue{std::string("mac")}}});
        if (!macs) return;
        const int n = op_strm_max_index_out().value_or(-1);
        for (int i = 1; i <= n; ++i) {
            // Find the stream whose src index is i and take its far end.
            ObjId far = kInvalidObjId;
            const int assoc = op_topo_assoc_count(me_, OPC_TOPO_ASSOC_OUT, OPC_OBJTYPE_STRM).value_or(0);
            for (int k = 0; k < assoc; ++k) {
                auto sk = op_topo_assoc(me_, OPC_TOPO_ASSOC_OUT, OPC_OBJTYPE_STRM, k);
                if (!sk) continue;
                if (op_ima_obj_attr_get_int32(*sk, "src stream").value_or(-1) != i) continue;
                far = op_topo_connect(*sk, me_).value_or(kInvalidObjId);
                break;
            }
            if (far == kInvalidObjId) continue;
            for (const ProHandle h : *macs) {
                if (op_pro_mod_objid(h).value_or(kInvalidObjId) != far) continue;
                auto a = oms::oms_pr_attr_get(h, "address");
                if (!a) break;
                if (const auto* v = std::get_if<std::int64_t>(&*a)) peers_.push_back({i, *v});
                break;
            }
        }
    }

    void handle() {
        const Interrupt& in = intrpt();
        if (in.type != IntrptType::Stream) return;
        auto got = op_pk_get(in.strm);
        if (!got) return;
        packet::Packet pk = std::move(*got);
        resolve_peers();
        if (in.strm == 0) {
            transmit(std::move(pk), in);
        } else {
            deliver_up(std::move(pk), in);
        }
    }

    void transmit(packet::Packet pk, const Interrupt& in) {
        std::int64_t dest = kMacBroadcast;
        std::int32_t proto = 0;
        std::int32_t vid = kVlanNullVid;
        if (in.ici) {
            dest = op_ici_attr_get_int64(*in.ici, ici_attr::dest_addr).value_or(kMacBroadcast);
            proto = op_ici_attr_get_int32(*in.ici, ici_attr::protocol_type).value_or(0);
            vid = op_ici_attr_get_int32(*in.ici, ici_attr::vlan_id).value_or(kVlanNullVid);
        }
        MacFrame f;
        f.at = in.time;
        f.dest_addr = dest;
        f.src_addr = hooks_->address;
        f.protocol_type = proto;
        f.vlan_id = vid;
        f.size_bits = pk.size_bits();
        f.format = op_pk_format(pk).value_or(std::string{});
        {
            std::lock_guard lk(mac_mutex());
            hooks_->sent.push_back(f);
        }
        Network* net = op_kp_network();
        if (!net) {
            (void)op_pk_destroy(pk);
            return;
        }
        packet::Ici ind = make_eth_mac_ind(net->formats());
        (void)op_ici_attr_set_int64(ind, ici_attr::dest_addr, dest);
        (void)op_ici_attr_set_int64(ind, ici_attr::src_addr, hooks_->address);
        (void)op_ici_attr_set_int32(ind, ici_attr::protocol_type, proto);
        (void)op_ici_attr_set_int32(ind, ici_attr::vlan_id, vid);
        (void)op_ici_install(std::move(ind));
        if (dest == kMacBroadcast) {
            // A copy for every peer; the last one takes the original.
            for (std::size_t i = 0; i < peers_.size(); ++i) {
                if (i + 1 == peers_.size()) {
                    (void)op_pk_send(std::move(pk), peers_[i].first);
                } else if (auto c = op_pk_copy(pk)) {
                    (void)op_pk_send(std::move(*c), peers_[i].first);
                }
            }
            if (peers_.empty()) (void)op_pk_destroy(pk);
        } else {
            bool sent = false;
            for (const auto& p : peers_) {
                if (p.second != dest) continue;
                (void)op_pk_send(std::move(pk), p.first);
                sent = true;
                break;
            }
            if (!sent) (void)op_pk_destroy(pk);
        }
        (void)op_ici_install(std::nullopt);
    }

    void deliver_up(packet::Packet pk, const Interrupt& in) {
        std::int64_t dest = kMacBroadcast;
        std::int64_t src = kMacBroadcast;
        std::int32_t proto = 0;
        std::int32_t vid = kVlanNullVid;
        if (in.ici) {
            dest = op_ici_attr_get_int64(*in.ici, ici_attr::dest_addr).value_or(kMacBroadcast);
            src = op_ici_attr_get_int64(*in.ici, ici_attr::src_addr).value_or(kMacBroadcast);
            proto = op_ici_attr_get_int32(*in.ici, ici_attr::protocol_type).value_or(0);
            vid = op_ici_attr_get_int32(*in.ici, ici_attr::vlan_id).value_or(kVlanNullVid);
        }
        if (!hooks_->promiscuous && dest != kMacBroadcast && dest != hooks_->address) {
            std::lock_guard lk(mac_mutex());
            ++hooks_->filtered;
            (void)op_pk_destroy(pk);
            return;
        }
        if (hooks_->use_rx_vlan_override) vid = hooks_->rx_vlan_id;
        MacFrame f;
        f.at = in.time;
        f.dest_addr = dest;
        f.src_addr = src;
        f.protocol_type = proto;
        f.vlan_id = vid;
        f.size_bits = pk.size_bits();
        f.format = op_pk_format(pk).value_or(std::string{});
        {
            std::lock_guard lk(mac_mutex());
            hooks_->received.push_back(f);
        }
        Network* net = op_kp_network();
        if (!net) {
            (void)op_pk_destroy(pk);
            return;
        }
        packet::Ici up = make_eth_mac_ind(net->formats());
        (void)op_ici_attr_set_int64(up, ici_attr::dest_addr, dest);
        (void)op_ici_attr_set_int64(up, ici_attr::src_addr, src);
        (void)op_ici_attr_set_int32(up, ici_attr::protocol_type, proto);
        (void)op_ici_attr_set_int32(up, ici_attr::vlan_id, vid);
        (void)op_ici_install(std::move(up));
        (void)op_pk_send(std::move(pk), 0);
        (void)op_ici_install(std::nullopt);
    }

    std::shared_ptr<MacHooks> hooks_;
    FsmDef def_;
    ObjId me_ = kInvalidObjId;
    bool peers_resolved_ = false;
    std::vector<std::pair<int, std::int64_t>> peers_;  // (out stream index, peer address)
};

// ---- fixture -----------------------------------------------------------------------------------

struct HostSpec {
    std::string name = "host";
    netaddr::Ipv4Address ip{};
    unsigned prefix_length = 24;
    std::int64_t mac = 0;
    std::vector<Subinterface> subinterfaces;
    kernel::PartitionId partition = 0;
    bool ipv6 = false;
    bool shutdown = false;
    std::optional<CacheConfig> arp_params;  // written as the `ARP Parameters` row
};

struct Host {
    std::string name;
    ObjId node = kInvalidObjId;
    ObjId ip = kInvalidObjId;
    ObjId arp = kInvalidObjId;
    ObjId mac = kInvalidObjId;
    std::shared_ptr<IpHooks> ip_hooks;
    std::shared_ptr<MacHooks> mac_hooks;
    IpInterfaceTable* table = nullptr;
};

class Fixture {
public:
    explicit Fixture(NetworkConfig cfg = {}) : net_(cfg) {
        register_arp(net_);
        install_address_table(net_, addr_table_);
    }

    Network& net() { return net_; }
    AddressTable& address_table() { return addr_table_; }
    void set_sim_efficiency(bool on) {
        net_.set_sim_attr(kSimAttrSimEfficiency, AttrValue{std::string(on ? "Enabled" : "Disabled")});
    }

    Host& add_host(const HostSpec& spec) {
        tables_.push_back(std::make_unique<IpInterfaceTable>());
        IpInterfaceTable& tbl = *tables_.back();
        Interface intf;
        intf.name = spec.name + ".IF0";
        intf.port_num = 0;  // IP's out stream towards ARP
        intf.physical.primary = IpAddressRange{spec.ip, spec.prefix_length};
        intf.physical.ipv6_active = spec.ipv6;
        intf.subinterfaces = spec.subinterfaces;
        intf.shutdown = spec.shutdown;
        tbl.interfaces.push_back(intf);

        Host h;
        h.name = spec.name;
        h.table = &tbl;
        h.node = *net_.add_node(spec.name, spec.partition);
        h.ip_hooks = std::make_shared<IpHooks>();
        h.ip_hooks->table = &tbl;
        h.mac_hooks = std::make_shared<MacHooks>();
        h.mac_hooks->address = spec.mac;

        const std::string ip_model = "test_ip_" + spec.name;
        const std::string mac_model = "test_mac_" + spec.name;
        auto ih = h.ip_hooks;
        auto mh = h.mac_hooks;
        (void)net_.models().add(ip_model, [ih] { return std::unique_ptr<Process>(std::make_unique<IpStub>(ih)); });
        (void)net_.models().add(mac_model, [mh] { return std::unique_ptr<Process>(std::make_unique<MacStub>(mh)); });

        ModuleAttrs a;
        a.process_model = ip_model;
        h.ip = *net_.add_module(h.node, "ip", ModuleKind::Processor, a);
        a.process_model = kModelName;
        h.arp = *net_.add_module(h.node, "arp", ModuleKind::Processor, a);
        a.process_model = mac_model;
        h.mac = *net_.add_module(h.node, "mac", ModuleKind::Processor, a);

        // ip <-> arp (stream 0 both ways at ARP), arp <-> mac (stream 1 at ARP, 0 at the MAC).
        (void)net_.add_stream(h.ip, h.arp, StreamAttrs{0, 0, SimTime{}, IntrptMethod::Scheduled});
        (void)net_.add_stream(h.arp, h.ip, StreamAttrs{0, 0, SimTime{}, IntrptMethod::Scheduled});
        (void)net_.add_stream(h.arp, h.mac, StreamAttrs{1, 0, SimTime{}, IntrptMethod::Scheduled});
        (void)net_.add_stream(h.mac, h.arp, StreamAttrs{0, 1, SimTime{}, IntrptMethod::Scheduled});

        if (spec.arp_params) {
            const ObjId comp = *net_.add_compound(h.arp, kAttrCompound);
            const ObjId row = *net_.add_row(comp);
            const CacheConfig& c = *spec.arp_params;
            net_.set_attr(row, "Cache Size", AttrValue{static_cast<std::int64_t>(c.cache_size)});
            net_.set_attr(row, "Request Retry Limit", AttrValue{static_cast<std::int64_t>(c.request_retry_limit)});
            net_.set_attr(row, "Response Wait Time", AttrValue{c.response_wait_time});
            net_.set_attr(row, "Age Timeout", AttrValue{c.age_timeout});
            net_.set_attr(row, "Timer Granularity", AttrValue{c.timer_granularity});
            net_.set_attr(row, "Maximum Queue Size", AttrValue{static_cast<std::int64_t>(c.maximum_queue_size)});
        }
        hosts_.push_back(std::move(h));
        return hosts_.back();
    }

    // Wires every MAC to every other MAC. The stream index of host `other` at host `self` is the
    // rank of `other` among the hosts that are not `self`, counted from 1, so the wiring (and
    // with it the event order) is the same in every run.
    void connect_all(SimTime delay) {
        auto rank = [this](std::size_t self, std::size_t other) {
            int r = 1;
            for (std::size_t k = 0; k < hosts_.size(); ++k) {
                if (k == self) continue;
                if (k == other) return r;
                ++r;
            }
            return r;
        };
        for (std::size_t i = 0; i < hosts_.size(); ++i)
            for (std::size_t j = 0; j < hosts_.size(); ++j) {
                if (i == j) continue;
                (void)net_.add_stream(hosts_[i].mac, hosts_[j].mac,
                                      StreamAttrs{rank(i, j), rank(j, i), delay, IntrptMethod::Scheduled});
            }
    }

    void script(Host& h, std::vector<IpRequest> s) { h.ip_hooks->script = std::move(s); }

    KpStatus run(SimTime until) { return net_.run_until(until); }

    IpArpV4* arp_of(const Host& h) {
        ProcessorModule* m = net_.module(h.arp);
        if (!m) return nullptr;
        return dynamic_cast<IpArpV4*>(m->process(m->root()));
    }

    std::deque<Host>& hosts() { return hosts_; }
    Host& host(std::size_t i) { return hosts_[i]; }

    // Frames of a MAC in a canonical order, so that a run split over several partitions and
    // threads compares equal to a single-partition run.
    static std::vector<MacFrame> canonical(std::vector<MacFrame> v) {
        std::stable_sort(v.begin(), v.end(), [](const MacFrame& a, const MacFrame& b) {
            return std::tie(a.at, a.src_addr, a.dest_addr, a.protocol_type, a.vlan_id, a.size_bits, a.format) <
                   std::tie(b.at, b.src_addr, b.dest_addr, b.protocol_type, b.vlan_id, b.size_bits, b.format);
        });
        return v;
    }

private:
    Network net_;
    AddressTable addr_table_;
    std::vector<std::unique_ptr<IpInterfaceTable>> tables_;
    std::deque<Host> hosts_;
};

}  // namespace netlab::arp::testing
