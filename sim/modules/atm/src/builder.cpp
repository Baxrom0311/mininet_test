#include "netlab/atm/builder.hpp"

#include <format>

namespace netlab::atm {

AtmBuilder::AtmBuilder(process::Network& net) : net_(net) { register_models(net_); }

SwitchNode AtmBuilder::add_switch(const std::string& name, int ports, const SwitchOptions& opt,
                                  kernel::PartitionId partition) {
    SwitchNode s;
    auto node = net_.add_node(name, partition);
    if (!node) return s;
    s.node = *node;
    process::ModuleAttrs a;
    a.process_model = std::string(model::atm_switch);
    auto mod = net_.add_module(s.node, "ATM_switch", process::ModuleKind::Processor, a);
    if (!mod) return s;
    s.module = *mod;

    SwitchSetup setup;
    for (int p = 0; p < ports; ++p) {
        SwitchPortConfig c;
        c.rate_bps = opt.rate_bps;
        c.name = std::format("P{}", p);
        c.queues.capacity_cells = opt.buffer_cells;
        c.queues.scheme = opt.scheme;
        c.queues.thresholds = opt.thresholds;
        setup.ports.push_back(std::move(c));
        setup.in_strm.push_back(p);
        setup.out_strm.push_back(p);

        AtmPort ap;
        ap.node = s.node;
        ap.module = s.module;
        ap.port = static_cast<PortId>(p);
        ap.in_strm = p;
        ap.out_strm = p;
        s.ports.push_back(ap);
    }
    setup.delays = opt.delays;
    switch_setups_[s.module] = std::move(setup);
    return s;
}

HostNode AtmBuilder::add_host(const std::string& name, const HostOptions& opt, kernel::PartitionId partition) {
    auto node = net_.add_node(name, partition);
    if (!node) return HostNode{};
    return attach_host(*node, opt);
}

HostNode AtmBuilder::attach_host(process::ObjId node, const HostOptions& opt) {
    HostNode h;
    h.node = node;
    process::ModuleAttrs a;
    a.process_model = std::string(model::atm_uni);
    auto mod = net_.add_module(h.node, "aal5", process::ModuleKind::Processor, a);
    if (!mod) return h;
    h.module = *mod;

    HostSetup setup;
    setup.port.rate_bps = opt.rate_bps;
    setup.port.name = "P0";
    setup.port.queues.capacity_cells = opt.buffer_cells;
    setup.port.queues.scheme = opt.scheme;
    setup.port.queues.thresholds = opt.thresholds;
    setup.reassembly_timeout = opt.reassembly_timeout;
    // Stream 0 is the higher layer in both directions; stream 1 is the line.
    setup.higher_in_strm = 0;
    setup.line_in_strm = 1;
    setup.higher_out_strm = 0;
    setup.line_out_strm = 1;
    host_setups_[h.module] = std::move(setup);

    h.port.node = h.node;
    h.port.module = h.module;
    h.port.port = 0;
    h.port.in_strm = 1;
    h.port.out_strm = 1;
    h.higher_in_strm = 0;
    h.higher_out_strm = 0;
    return h;
}

bool AtmBuilder::connect(const AtmPort& a, const AtmPort& b, SimTime delay) {
    process::StreamAttrs s;
    s.delay = delay;
    s.src_index = a.out_strm;
    s.dest_index = b.in_strm;
    const bool forward = net_.add_stream(a.module, b.module, s).has_value();
    process::StreamAttrs r;
    r.delay = delay;
    r.src_index = b.out_strm;
    r.dest_index = a.in_strm;
    const bool reverse = net_.add_stream(b.module, a.module, r).has_value();
    return forward && reverse;
}

std::int32_t AtmBuilder::add_cross_connect(SwitchNode& sw, PortId in_port, std::uint32_t in_vpi,
                                           std::uint32_t in_vci, PortId out_port, std::uint32_t out_vpi,
                                           std::uint32_t out_vci, ServiceCategory category,
                                           const TrafficDescriptor& contract, const UpcPolicy* policy,
                                           bool vp_switched, std::uint32_t weight) {
    auto it = switch_setups_.find(sw.module);
    if (it == switch_setups_.end()) return -1;
    ConnEntry e;
    e.in_port = in_port;
    e.in_vpi = in_vpi;
    e.in_vci = in_vci;
    e.out_port = out_port;
    e.out_vpi = out_vpi;
    e.out_vci = out_vci;
    e.vp_switched = vp_switched;
    e.category = category;
    e.contract = contract;
    e.policy = policy != nullptr ? *policy : UpcPolicy::for_category(category);
    e.status = ConnStatus::InUse;
    e.conn_ref = next_ref();
    e.name = std::format("{}:{}/{}->{}:{}/{}", in_port, in_vpi, in_vci, out_port, out_vpi, out_vci);
    const std::int32_t ref = e.conn_ref;
    it->second.weights[ref] = weight;
    it->second.connections.push_back(std::move(e));
    return ref;
}

std::int32_t AtmBuilder::add_host_connection(HostNode& host, std::uint32_t vpi, std::uint32_t vci,
                                             ServiceCategory category, netaddr::Ipv4Address next_hop,
                                             bool is_default, const TrafficDescriptor& contract,
                                             std::uint32_t weight) {
    auto it = host_setups_.find(host.module);
    if (it == host_setups_.end()) return -1;
    if (vpi > kMaxVpi || vci > kMaxVci || vci < kFirstUserVci) return -1;
    // Two outgoing connections on one VPI/VCI would be the same channel twice: the cells would
    // be indistinguishable on the wire and only one of the two would ever be policed.
    for (const HostConnection& existing : it->second.connections) {
        if (existing.vpi == vpi && existing.vci == vci) return -1;
    }
    HostConnection c;
    c.conn_ref = next_ref();
    c.vpi = vpi;
    c.vci = vci;
    c.category = category;
    c.contract = contract;
    c.policy = UpcPolicy::for_category(category);
    c.weight = weight;
    c.next_hop = next_hop;
    c.is_default = is_default;
    const std::int32_t ref = c.conn_ref;
    it->second.connections.push_back(c);
    return ref;
}

bool AtmBuilder::set_host_connection_next_hop(HostNode& host, std::size_t index,
                                              netaddr::Ipv4Address next_hop) {
    auto it = host_setups_.find(host.module);
    if (it == host_setups_.end() || index >= it->second.connections.size()) return false;
    it->second.connections[index].next_hop = next_hop;
    // A connection that serves a named next hop is no longer the catch-all: otherwise naming
    // one would have no effect at all, since the default is consulted first.
    it->second.connections[index].is_default = false;
    return true;
}

bool AtmBuilder::set_host_connection_default(HostNode& host, std::size_t index) {
    auto it = host_setups_.find(host.module);
    if (it == host_setups_.end() || index >= it->second.connections.size()) return false;
    for (std::size_t i = 0; i < it->second.connections.size(); ++i) {
        it->second.connections[i].is_default = i == index;
    }
    return true;
}

const HostSetup* AtmBuilder::host_setup(const HostNode& host) const {
    auto it = host_setups_.find(host.module);
    return it == host_setups_.end() ? nullptr : &it->second;
}

void AtmBuilder::set_host_strict_mapping(HostNode& host, bool strict) {
    auto it = host_setups_.find(host.module);
    if (it == host_setups_.end()) return;
    it->second.strict_mapping = strict;
}

void AtmBuilder::add_host_termination(HostNode& host, std::uint32_t vpi, std::uint32_t vci,
                                      ServiceCategory category) {
    auto it = host_setups_.find(host.module);
    if (it == host_setups_.end()) return;
    HostTermination t;
    t.vpi = vpi;
    t.vci = vci;
    t.category = category;
    it->second.terminating.push_back(t);
}

bool AtmBuilder::add_pvc(HostNode& src, HostNode& dst, const std::vector<PvcHop>& hops, ServiceCategory category,
                         const TrafficDescriptor& contract, const UpcPolicy* policy, std::uint32_t weight) {
    if (hops.empty()) return false;
    // The source end's VPI/VCI is the first hop's ingress key; the destination terminates the
    // last hop's egress key.
    const PvcHop& first = hops.front();
    const PvcHop& last = hops.back();
    if (add_host_connection(src, first.in_vpi, first.in_vci, category, {}, true, contract, weight) < 0) return false;
    add_host_termination(dst, last.out_vpi, last.out_vci, category);
    for (const PvcHop& h : hops) {
        if (h.sw == nullptr) return false;
        SwitchNode& s = const_cast<SwitchNode&>(*h.sw);
        if (add_cross_connect(s, h.in_port, h.in_vpi, h.in_vci, h.out_port, h.out_vpi, h.out_vci, category,
                              contract, policy, h.vp_switched, weight) < 0) {
            return false;
        }
    }
    return true;
}

void AtmBuilder::commit() {
    for (auto& [mod, setup] : switch_setups_) set_switch_setup(net_, mod, setup);
    for (auto& [mod, setup] : host_setups_) set_host_setup(net_, mod, setup);
}

}  // namespace netlab::atm
