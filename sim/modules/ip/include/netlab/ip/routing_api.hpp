#pragma once
// The interface the wave-4 routing protocols (OSPF, RIP, BGP, IS-IS, EIGRP) use.
//
// A routing protocol lives in its own processor module of the same node and reaches IP exactly
// as OPNET's protocols do:
//
//  1. it is woken by a remote interrupt from `ip_dispatch` with code 0 ("operate") or 1 ("the
//     forwarding table will be imported, stall"), after the interface table exists;
//  2. it finds the IP process through the process registry
//     (`oms_pr_process_discover(node, "ip", {{"protocol", "ip"}})`) and takes the shared module
//     data from the handle it gets, which is what `RouteApi::attach` wraps;
//  3. it reads the interface table (`interfaces()`) and installs routes
//     (`install`/`withdraw`/`withdraw_next_hop`);
//  4. it registers for link and node up/down events (`subscribe_events`) and is then invoked
//     with a forced remote interrupt carrying one of the observer codes -9001..-9004; the event
//     details are in `last_event()`.
//
// Everything here is deterministic: routes are keyed by prefix in a Patricia tree, next hops are
// ordered as they were installed, and the only random choice (which equal-cost next hop a packet
// takes) draws from the calling process's own RNG stream.
#include <cstdint>
#include <optional>
#include <vector>

#include "netlab/process/kp.hpp"
#include "netlab/ip/fib.hpp"
#include "netlab/ip/iface.hpp"
#include "netlab/ip/module_data.hpp"

namespace netlab::ip {

// What a protocol installs. `source_id` separates two instances of the same protocol (OSPF
// process id, BGP AS number); it is part of the owner identity in the FIB.
struct RouteSpec {
    netaddr::Ipv4Prefix prefix{};
    netaddr::Ipv4Address next_hop{};
    std::int32_t out_iface = kIfaceInvalid;  // kIfaceInvalid = resolve from the next hop
    std::int32_t minor_port = 0;
    double metric = 0;
    RouteProto proto = RouteProto::Static;
    std::int64_t source_id = 0;
    std::optional<std::uint32_t> admin_distance;  // nullopt = the protocol's default
    bool indirect_next_hop = false;               // the next hop need not be on a local network
};

class RouteApi {
public:
    RouteApi() = default;
    explicit RouteApi(ModuleData* md) : md_(md) {}

    // Finds the IP process of `node` and wraps its module data. Must run inside a process
    // invocation; returns an unattached API when the node has no IP module.
    static RouteApi attach(process::ObjId node);
    bool attached() const { return md_ != nullptr; }

    // ---- routes ------------------------------------------------------------------------------
    AddResult install(const RouteSpec& spec);
    // The protocol has no route left to `prefix`.
    bool withdraw(const netaddr::Ipv4Prefix& prefix, RouteProto proto, std::int64_t source_id = 0);
    // One next hop of `prefix` disappeared; the entry survives while other hops remain.
    bool withdraw_next_hop(const netaddr::Ipv4Prefix& prefix, netaddr::Ipv4Address next_hop, RouteProto proto,
                           std::int64_t source_id = 0);
    // Re-installation hook: the FIB calls it when this protocol's backup route must become
    // active again because the owner withdrew (spec 13.2).
    void set_install_hook(RouteProto proto, std::int64_t source_id, InstallHook hook);
    // Redistribution (spec 13.6): a protocol registers its own process with the table and is
    // then told about every FIB change by a *process interrupt* with code `kCodeRedistribute`
    // (-100) carrying an `ip_ext_route` ICI, whose single `redist info` attribute holds
    // {entry copy, redistribution type, table}. It must be called from inside an invocation of
    // the protocol's own process, which is where the handle comes from.
    //
    // A callback would run inside the installing protocol's own call; the interrupt runs as a
    // separate event at the same simulation time, after the installer returned, and that
    // difference is observable in the event order.
    // `redist_sources` names the source protocols this process redistributes from. A process
    // registered without any is never interrupted for a route change, which is the state of a
    // protocol that has not configured redistribution.
    bool register_routing_process(RouteProto proto, std::int64_t source_id,
                                  std::vector<RouteProto> redist_sources = {});
    void unregister_routing_process(RouteProto proto, std::int64_t source_id);
    // The payload of the interrupt currently being handled, or nullptr. The caller owns it and
    // frees it with `Fib::redist_info_destroy`.
    static RedistInfo* redist_info_of_current_interrupt();

    const Fib& fib() const { return md_->fib; }
    Fib& fib() { return md_->fib; }

    // ---- interfaces --------------------------------------------------------------------------
    const IfaceTable& interfaces() const { return md_->ifaces; }
    bool is_gateway() const { return md_->gateway; }
    // `Passive RIP Routing` (spec 6.5): a host that runs RIP without being a gateway. A routing
    // protocol needs it because IP wakes it on such a node too, and RIP's own gateway test is
    // "gateway or passive RIP" (sim/docs/spec-rip.md 4.6).
    bool passive_rip() const { return md_->passive_rip; }
    // Marks an interface's link up or down from inside the node (the same work the observer's
    // -9001/-9002 events do): connected and local routes appear or vanish at once.
    void set_link_state(std::int32_t iface, bool up);

    // ---- link-local multicast membership -----------------------------------------------------
    // A link-state routing protocol receives its protocol packets on a well-known group address
    // (OSPF's 224.0.0.5 and 224.0.0.6, RIPv2's 224.0.0.9). Full multicast routing is out of
    // scope, so membership is the minimum IP needs in order to deliver such a datagram upward:
    // a per-interface set of accepted group addresses consulted by the local-delivery test. A
    // datagram for a group this interface has not joined is dropped exactly as before.
    void multicast_join(std::int32_t iface, netaddr::Ipv4Address group);
    void multicast_leave(std::int32_t iface, netaddr::Ipv4Address group);
    bool multicast_joined(std::int32_t iface, netaddr::Ipv4Address group) const;

    // ---- events ------------------------------------------------------------------------------
    // Registers `module` to be invoked with a forced remote interrupt on every local link or
    // node failure/recovery, with codes -9001..-9004 (spec 12.4).
    void subscribe_events(process::ObjId module);
    void unsubscribe_events(process::ObjId module);
    const FailRecEvent& last_event() const { return md_->last_fail_rec; }

    // ---- diagnostics -------------------------------------------------------------------------
    std::vector<RouteEntry> routes() const { return md_->fib.entries(); }
    const std::optional<NextHop>& gateway_of_last_resort() const { return md_->fib.gateway_of_last_resort(); }

private:
    ModuleData* md_ = nullptr;
};

}  // namespace netlab::ip
