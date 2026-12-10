#pragma once
// A network harness: router nodes carrying ip, ip_encap and one eigrp module, wired to each
// other by packet streams between their ip modules. This is where the process models, the
// attribute tree and the integration with IP are exercised; `eigrpfix.hpp` is the engine-only
// fixture beside it.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "netlab/eigrp/processes.hpp"
#include "netlab/ip/config.hpp"
#include "netlab/ip/processes.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/module.hpp"

namespace netlab::eigrp::testing {

using namespace netlab::process;
using netlab::SimTime;

inline SimTime sec(double s) { return SimTime::from_seconds(s); }

struct NetNode {
    std::string name;
    ObjId node = kInvalidObjId;
    ObjId encap = kInvalidObjId;
    ObjId ip = kInvalidObjId;
    ObjId eigrp = kInvalidObjId;
    std::size_t interfaces = 0;
};

// One interface of a test router: address, mask and the link data rate.
struct NetIface {
    std::string address;
    std::string mask = "255.255.255.0";
    double speed = 10'000'000.0;
    std::uint32_t mtu = 1500;
    // false: the IP interface carries no EIGRP routing-protocol bit and its EIGRP row says so,
    // which is the ordinary mixed-protocol router of spec 16.2.
    bool runs_eigrp = true;
    // The ASes the `AS(es)` attribute lists for this interface; empty = every AS of the node.
    std::vector<std::int32_t> ases;
    // `Delay`, in units of 10 us; -1 = "Default", i.e. the table of spec 7.5.
    double user_delay = -1.0;
};

class Topology {
public:
    explicit Topology(NetworkConfig cfg = {}) : net_(cfg) {
        ip::register_models(net_);
        eigrp::register_models(net_);
    }

    Network& net() { return net_; }

    // A router with EIGRP on every interface. `as` is the process id and the AS number.
    NetNode& add(const std::string& name, const std::vector<NetIface>& ifaces, std::int32_t as = 100,
                 NodeConfig ecfg = {}, kernel::PartitionId partition = 0) {
        NetNode n;
        n.name = name;
        n.node = *net_.add_node(name, partition);
        ModuleAttrs eigrp_attrs;
        eigrp_attrs.process_model = std::string(kModelRoot);
        n.eigrp = *net_.add_module(n.node, "eigrp", ModuleKind::Processor, eigrp_attrs);
        ModuleAttrs encap_attrs;
        encap_attrs.process_model = std::string(ip::kModelEncap);
        n.encap = *net_.add_module(n.node, "ip_encap", ModuleKind::Processor, encap_attrs);
        ModuleAttrs ip_attrs;
        ip_attrs.process_model = std::string(ip::kModelDispatch);
        n.ip = *net_.add_module(n.node, "ip", ModuleKind::Processor, ip_attrs);

        // ip_encap <-> ip on index 1/0, ip_encap <-> eigrp on index 2/0.
        (void)net_.add_stream(n.encap, n.ip, StreamAttrs{1, 0, SimTime{}, IntrptMethod::Scheduled});
        (void)net_.add_stream(n.ip, n.encap, StreamAttrs{0, 1, SimTime{}, IntrptMethod::Scheduled});
        (void)net_.add_stream(n.eigrp, n.encap, StreamAttrs{kOutStrm, 2, SimTime{}, IntrptMethod::Scheduled});
        (void)net_.add_stream(n.encap, n.eigrp, StreamAttrs{2, kInStrm, SimTime{}, IntrptMethod::Scheduled});

        ip::NodeIpConfig ipcfg;
        ipcfg.gateway = true;
        ipcfg.multipath_threshold = -1;
        ipcfg.processing.forwarding_rate = -1;
        for (std::size_t k = 0; k < ifaces.size(); ++k) {
            ip::IfaceConfig f;
            f.name = "IF" + std::to_string(k);
            f.address = ifaces[k].address;
            f.subnet_mask = ifaces[k].mask;
            f.mtu = ifaces[k].mtu;
            f.speed = ifaces[k].speed;
            f.in_stream = static_cast<std::int32_t>(k) + 1;
            f.out_stream = static_cast<std::int32_t>(k) + 1;
            f.routing_protocols = ifaces[k].runs_eigrp ? ip::rte_proto_bit::eigrp : 0u;
            ipcfg.interfaces.push_back(f);
        }
        ipcfg.loopbacks.push_back(ip::default_loopback());
        ip::apply_config(net_, n.ip, ipcfg);

        if (ecfg.processes.empty()) {
            AsConfig a;
            a.process_id = as;
            ecfg.processes.push_back(a);
        }
        if (ecfg.interfaces.empty()) {
            for (std::size_t k = 0; k < ifaces.size(); ++k) {
                IfaceConfig f;
                f.name = "IF" + std::to_string(k);
                f.runs_eigrp = ifaces[k].runs_eigrp;
                f.ases = ifaces[k].ases;
                f.user_delay = ifaces[k].user_delay;
                ecfg.interfaces.push_back(f);
            }
            // The loopback row, which carries no EIGRP.
            IfaceConfig lo;
            lo.name = "Loopback";
            lo.runs_eigrp = false;
            ecfg.interfaces.push_back(lo);
        }
        eigrp::apply_config(net_, n.eigrp, ecfg);

        n.interfaces = ifaces.size();
        nodes_[name] = n;
        order_.push_back(name);
        return nodes_[name];
    }

    void connect(const std::string& a, std::int32_t a_if, const std::string& b, std::int32_t b_if,
                 SimTime delay) {
        NetNode& na = nodes_.at(a);
        NetNode& nb = nodes_.at(b);
        auto s1 = net_.add_stream(na.ip, nb.ip, StreamAttrs{a_if + 1, b_if + 1, delay, IntrptMethod::Scheduled});
        auto s2 = net_.add_stream(nb.ip, na.ip, StreamAttrs{b_if + 1, a_if + 1, delay, IntrptMethod::Scheduled});
        if (s1) {
            net_.set_attr(*s1, "ip addr index", AttrValue{static_cast<std::int64_t>(a_if)});
            net_.set_attr(*s1, "ip addr index dest", AttrValue{static_cast<std::int64_t>(b_if)});
        }
        if (s2) {
            net_.set_attr(*s2, "ip addr index", AttrValue{static_cast<std::int64_t>(b_if)});
            net_.set_attr(*s2, "ip addr index dest", AttrValue{static_cast<std::int64_t>(a_if)});
        }
    }

    // `run_until` reports success even when a model called `op_sim_end`, which silently drops
    // everything after that instant, so the harness refuses to call such a run clean: a fatal
    // internal error must never again look like a finished scenario.
    KpStatus run(SimTime until, bool final = true) {
        const KpStatus s = net_.run_until(until, final);
        if (net_.sim_ended()) {
            FAIL_CHECK("the simulation was ended at " + std::to_string(net_.end_time().seconds()) +
                       " s: " + net_.end_message());
        }
        return s;
    }
    // The same run for a scenario that *expects* an `op_sim_end`.
    KpStatus run_allowing_sim_end(SimTime until, bool final = true) {
        return net_.run_until(until, final);
    }

    NetNode& node(const std::string& name) { return nodes_.at(name); }
    const std::vector<std::string>& names() const { return order_; }

    ModuleMemory* memory(const std::string& name) {
        ProcessorModule* m = net_.module(nodes_.at(name).eigrp);
        if (m == nullptr) return nullptr;
        return static_cast<ModuleMemory*>(m->modmem());
    }
    const ip::ModuleData* ip_data(const std::string& name) const {
        const ProcessorModule* m = net_.module(nodes_.at(name).ip);
        if (m == nullptr) return nullptr;
        return static_cast<const ip::ModuleData*>(m->modmem());
    }
    // The child process of AS index `k`, and its engine.
    EigrpAs* as_process(const std::string& name, std::size_t k = 0) {
        ModuleMemory* mm = memory(name);
        ProcessorModule* m = net_.module(nodes_.at(name).eigrp);
        if (mm == nullptr || m == nullptr || k >= mm->children.size()) return nullptr;
        return dynamic_cast<EigrpAs*>(m->process(mm->children[k]));
    }
    AsEngine* engine(const std::string& name, std::size_t k = 0) {
        EigrpAs* p = as_process(name, k);
        return p == nullptr ? nullptr : p->engine();
    }
    // Fails or recovers one interface of a node, which is how IP reports a link event.
    void fail_iface(const std::string& name, std::int32_t iface, SimTime at) {
        (void)ip::post_iface_event(net_, nodes_.at(name).ip, iface, true, at);
    }
    void recover_iface(const std::string& name, std::int32_t iface, SimTime at) {
        (void)ip::post_iface_event(net_, nodes_.at(name).ip, iface, false, at);
    }
    // Fails or recovers both ends of the link between two nodes.
    void fail_link(const std::string& a, std::int32_t a_if, const std::string& b, std::int32_t b_if,
                   SimTime at) {
        fail_iface(a, a_if, at);
        fail_iface(b, b_if, at);
    }
    void recover_link(const std::string& a, std::int32_t a_if, const std::string& b, std::int32_t b_if,
                      SimTime at) {
        recover_iface(a, a_if, at);
        recover_iface(b, b_if, at);
    }

    std::vector<Sample> stat(const std::string& name, std::string_view stat_name_,
                             int index = kStatIndexNone) const {
        const auto* s = net_.local_stat(nodes_.at(name).eigrp, stat_name_, index);
        return s == nullptr ? std::vector<Sample>{} : *s;
    }
    // Rate statistics are written as a sample followed by a zero: count the non-zero ones.
    std::size_t stat_count(const std::string& name, std::string_view stat_name_,
                           int index = kStatIndexNone) const {
        const auto s = stat(name, stat_name_, index);
        return static_cast<std::size_t>(
            std::count_if(s.begin(), s.end(), [](const Sample& x) { return x.value != 0.0; }));
    }
    double stat_sum(const std::string& name, std::string_view stat_name_, int index = kStatIndexNone) const {
        double total = 0;
        for (const Sample& s : stat(name, stat_name_, index)) total += s.value;
        return total;
    }

    // The structural invariants `tables.hpp` states, checked for every destination of every
    // node: the route list is cost-ordered, and while a destination is passive its `best_cost`
    // is the cost of its head route and its successor count fits its route list. Returns one
    // line per violation, so a test can assert the list is empty.
    std::vector<std::string> invariant_violations() {
        std::vector<std::string> out;
        for (const std::string& name : order_) {
            AsEngine* e = engine(name);
            if (e == nullptr) continue;
            for (const Destination& d : e->topology().dests()) {
                const std::string who = name + " " + d.prefix.to_string();
                for (std::size_t i = 1; i < d.routes.size(); ++i) {
                    if (d.routes[i].cost < d.routes[i - 1].cost) {
                        out.push_back(who + ": route list out of order at " + std::to_string(i));
                    }
                }
                if (d.successor_count < 0 ||
                    static_cast<std::size_t>(d.successor_count) > d.routes.size()) {
                    out.push_back(who + ": successor_count " + std::to_string(d.successor_count) +
                                  " outside a route list of " + std::to_string(d.routes.size()));
                }
                if (d.status == DestStatus::Passive && !d.routes.empty() &&
                    d.best_cost != d.routes.front().cost) {
                    out.push_back(who + ": passive best_cost " +
                                  std::to_string(static_cast<std::int64_t>(d.best_cost)) +
                                  " is not the head route's " +
                                  std::to_string(static_cast<std::int64_t>(d.routes.front().cost)));
                }
            }
        }
        return out;
    }

    // Every statistic series the run wrote, with the simulation time of every sample: the part of
    // a run that a timing-only divergence would move without changing a single converged table.
    // Modules are walked in creation order, their statistics in registration order, so this is a
    // pure function of the run and not of the partitioning.
    std::string stat_digest() const {
        std::string out;
        for (const auto& m : net_.modules()) {
            if (m == nullptr) continue;
            out += "module " + std::to_string(m->objid()) + " " + net_.hname(m->objid()) + "\n";
            for (const auto& st : m->stats()) {
                out += "  stat " + st.name + "[" + std::to_string(st.dim_index) + "] scope=" +
                       std::to_string(static_cast<int>(st.scope)) +
                       " written=" + std::to_string(static_cast<int>(st.written)) + " ";
                for (const Sample& x : st.samples) {
                    out += std::to_string(x.time.ps()) + ":" + std::to_string(x.value) + ",";
                }
                out += "\n";
            }
        }
        for (const std::string& name : net_.global_stat_names()) {
            out += "global " + name + " ";
            for (const Sample& x : net_.global_stat(name)) {
                out += std::to_string(x.time.ps()) + ":" + std::to_string(x.value) + ",";
            }
            out += "\n";
        }
        for (const std::string& line : net_.logs()) out += "log " + line + "\n";
        for (const RunError& e : net_.errors()) out += "error " + e.message + "\n";
        out += "ended=" + std::to_string(static_cast<int>(net_.sim_ended())) + " at=" +
               std::to_string(net_.end_time().ps()) + " late_cancels=" +
               std::to_string(net_.late_cancels()) + " remote_cancels=" +
               std::to_string(net_.remote_cancels()) + "\n";
        return out;
    }

    // A text digest of every node's EIGRP state and forwarding table: a pure function of the run.
    std::string digest() {
        std::string out;
        for (const std::string& name : order_) {
            out += "node " + name + "\n";
            AsEngine* e = engine(name);
            if (e == nullptr) {
                out += "  (no engine)\n";
                continue;
            }
            for (const Destination& d : e->topology().dests()) {
                out += "  " + d.prefix.to_string() + " " +
                       std::string(1, static_cast<char>(d.status)) + " fd=" +
                       std::to_string(static_cast<std::int64_t>(d.fd)) + " best=" +
                       std::to_string(static_cast<std::int64_t>(d.best_cost)) +
                       " sc=" + std::to_string(d.successor_count) +
                       " rc=" + std::to_string(d.route_count()) + " q=" + std::to_string(d.query_count) +
                       " role=" + std::to_string(static_cast<int>(d.summary_status)) + " routes=";
                for (const Route& r : d.routes) {
                    out += r.successor_addr.to_string() + "/" +
                           std::to_string(static_cast<std::int64_t>(r.cost)) + "/" +
                           std::to_string(static_cast<std::int64_t>(r.advertised_cost)) + ",";
                }
                out += "\n";
            }
            for (std::size_t i = 0; i < e->interfaces().num_interfaces(); ++i) {
                const Interface& f = e->interfaces().at(static_cast<std::int32_t>(i));
                if (!f.eigrp_used) continue;
                out += "  if" + std::to_string(i) + " nbrs=";
                for (const Neighbour& nb : f.neighbours) {
                    out += nb.address.to_string() + "/" + std::to_string(nb.hold_time) + ",";
                }
                out += "\n";
            }
            const ip::ModuleData* d = ip_data(name);
            if (d != nullptr) {
                for (const ip::RouteEntry& r : d->fib.entries()) {
                    out += "  fib " + r.prefix.to_string() + " proto=" +
                           std::to_string(static_cast<int>(r.proto)) + " d=" +
                           std::to_string(r.admin_distance) + " hops=";
                    for (const ip::NextHop& h : r.hops) {
                        out += h.addr.to_string() + "@" + std::to_string(h.port.iface) + "/" +
                               std::to_string(static_cast<std::int64_t>(h.metric)) + ",";
                    }
                    out += "\n";
                }
            }
            ModuleMemory* mm = memory(name);
            if (mm != nullptr) {
                out += "  sent=" + std::to_string(mm->packets_sent) +
                       " rcvd=" + std::to_string(mm->packets_received) +
                       " conv=" + std::to_string(mm->convergence_events) + "\n";
            }
        }
        // The converged structure alone would not notice a divergence that only moved events in
        // time, so the statistic series, the logs and the kernel's own counters are part of it.
        out += stat_digest();
        return out;
    }

private:
    Network net_;
    std::map<std::string, NetNode> nodes_;
    std::vector<std::string> order_;
};

// Shorthand for an interface list.
inline NetIface nif(const std::string& address, double speed = 10'000'000.0,
                    const std::string& mask = "255.255.255.0") {
    NetIface f;
    f.address = address;
    f.mask = mask;
    f.speed = speed;
    return f;
}

// A node configuration with simulation efficiency disabled, which is what the acceptance tests
// assume (spec 21 preamble).
inline NodeConfig no_sim_efficiency(NodeConfig cfg = {}) {
    cfg.sim_efficiency = SimEffMode::Disabled;
    return cfg;
}

}  // namespace netlab::eigrp::testing
