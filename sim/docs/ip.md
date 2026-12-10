# Module `ip` — the IP layer as process models

Library `netlab_ip`, namespace `netlab::ip`. The behaviour contract is
[`spec-ip-icmp.md`](spec-ip-icmp.md), written from the real OPNET 14.5 installation; its section
20 lists every deviation, including the ones this implementation makes (20.23–20.31). This file
describes the code: what is where, how a node is configured, and how the wave-4 routing protocols
plug in.

Everything here is a process model on `netlab::process`: a static FSM table, executives bound by
name, and the kernel reached only through the `op_*` KP layer — never a C++ class calling the
kernel directly.

## Processes

| Model name | Class | Spec | Role |
|---|---|---|---|
| `ip_dispatch` | `IpDispatch` | 6 | root: phase barriers, interface table, FIB, children, delivery up, reassembly, failure/recovery |
| `ip_rte_central_cpu` | `IpRteCentralCpu` | 12.1 | the Central Processing forwarding CPU: one FIFO memory buffer, one packet in service |
| `ip_output_iface` | `IpOutputIface` | 14.1 | one per interface with a queuing scheme: classification, enqueue tests, scheduling, departures |
| `ip_icmp` | `IpIcmp` | 15 | echo request generation per ping specification, echo reply, ping statistics |
| `ip_encap_v4` | `IpEncap` | 7 | protocol multiplexer between IP and the transports and routing protocols |

`register_models(Network&)` registers all five plus the packet and ICI formats.

The forwarding pipeline itself (spec 8, 9, 10) is free functions over the shared module data in
`netlab::ip::fwd`, exactly as OPNET keeps it in `ip_rte_support.ex.c` rather than in a process.

## Node layout and configuration

A node carries three modules: the transport (or any higher layer), `ip_encap` and `ip`. `ip_encap`
discovers its neighbours through the process registry (each registers a `protocol` attribute) and
maps them to stream indices through the streams' own `src stream` / `dest stream` attributes, which
is the method the spec describes. An interface stream is recognised by its `ip addr index`
attribute, which names the `Interface Information` row it serves (`ip addr index dest` names the
row at the receiving end when the stream joins two IP modules directly).

A node's IP configuration is the OPNET attribute tree of spec 16. `config.hpp` writes it from
plain structs and reads it back the way the model does:

```cpp
NodeIpConfig cfg;
cfg.gateway = true;                       // IP Gateway Function
cfg.interfaces = { ... };                 // Interface Information rows
cfg.loopbacks  = { default_loopback() };  // Loopback Interfaces
cfg.static_routes = { {"10.0.3.0", "255.255.255.0", "10.0.2.2", 1} };
cfg.processing.forwarding_rate = 50000;   // Datagram Forwarding Rate, -1 = Efficiency Mode
apply_config(net, ip_module, cfg);        // before the run
// ... and inside the ip_dispatch process:
const NodeIpConfig read_back = read_config(ip_module);
```

`sim/modules/ip/tests/ipnet.hpp` builds whole topologies from this and is the shortest way to see
it in use.

## Data model

- `IfaceTable` / `Iface` — the interface table of spec 3.1. The index into it is the handle used
  everywhere (routing records, route port info, the QoS map). Physical interfaces first, logical
  ones after; `first_loopback()` is the receiving index of a locally originated datagram.
- `Fib` — the common route table of spec 13 on `netaddr::Ipv4PrefixTable`: administrative
  distance, a backup list per entry promoted through per-protocol install hooks, multipath next
  hops chosen with probability proportional to `1/metric`, default routes held apart and condensed
  into one gateway of last resort, recursive resolution with loop detection and a 15-step limit,
  and the `Route Table` statistics through a sink.
- `ModuleData` — everything the children share (spec 3.2), installed with
  `op_pro_modmem_install` and reached with `op_pro_modmem_access`.
- `RteInfoPool` — the per-packet routing records of spec 3.3, addressed by generation-tagged
  handle rather than by pointer, so no pointer value can reach a result.
- `QueueManager` / `CarPolicer` — the QoS machinery of spec 14, owning their packets so that the
  analytic tests can drive them directly.

## Statistics

`stats.hpp` holds the names of spec 17 exactly as the real model registers them (verified against
every `op_stat_reg` call site in the IP sources) and `register_statistics` registers them all.
Rate statistics are written as a sample followed by a zero at the same time, which is the
convention the collector expects. `IP.Number of Hops -->` is registered but never written; see
deviation 20.26 for why a partition-independent run cannot write it.

## What the wave-4 routing protocols use

`routing_api.hpp`. A protocol lives in its own processor module of the same node and:

1. is woken by a remote interrupt from `ip_dispatch` with code 0 ("operate") or 1 ("the table
   will be imported, stall"). `ip_dispatch` sends it during initialisation, after the interface
   table, the connected routes and the static routes exist, to the single process registered
   under the protocol's name (`rip`, `igrp`, `ospf`, `bgp`, `eigrp`, `isis`) for every
   `Routing Protocol(s)` bit any interface of the node sets, from the highest bit down: IS-IS,
   EIGRP, BGP, OSPF, IGRP, RIP. A missing process is a warning, except for BGP, which is
   configured per node rather than per interface. Hosts that are neither routers nor passive-RIP
   wake nobody;
2. calls `RouteApi::attach(node)`, which finds the IP process through
   `oms_pr_process_discover(node, "ip", {{"protocol", "ip"}})` and wraps its shared module data;
3. reads `interfaces()` and installs routes with `install(RouteSpec)`, withdraws them with
   `withdraw(prefix, proto, source_id)` or `withdraw_next_hop(...)`, and registers
   `set_install_hook(proto, source_id, hook)` so a backup route of its own can be promoted when
   the current owner withdraws;
4. registers `subscribe_events(module)` and is then invoked with a forced remote interrupt
   carrying one of the observer codes −9001…−9004; `last_event()` names the code, the interface
   index and the time. `set_link_state(iface, up)` does the same work from inside the node.
5. may call `register_routing_process(proto, source_id, redist_sources)` to be told about the
   table's ADD/WITHDRAW/UPDATE/UPDATE_DIRECT changes, and `unregister_routing_process(proto,
   source_id)` to stop. Each change reaches the process as its own **process interrupt** with
   code `kCodeRedistribute` (−100) carrying an `ip_ext_route` ICI, whose single `redist info`
   attribute holds {entry copy, redistribution type, table}; the receiving protocol reads it with
   `redist_info_of_current_interrupt()` and frees it with `Fib::redist_info_destroy`. A callback
   would run inside the installing protocol's own call; the interrupt is a separate event at the
   same simulation time, and the difference is observable in the event order.

   `redist_sources` is the set of source protocols that process redistributes **from**, and it is
   the filter the standalone FIB has no redistribution matrix to compute: a change to a route of
   any other protocol builds no payload, creates no ICI and schedules no event for that process.
   It defaults to empty, so a protocol that has not configured redistribution is never
   interrupted. The processes are walked in ascending (protocol, source_id) order.

A protocol that wants a datagram to leave by one named interface (a hello, an IS-IS PDU) sets
`out_intf_index` in the `ip_encap_req_v4` ICI: IP then bypasses the lookup, takes the destination
as the next hop and sets the broadcast flag when the destination is that interface's broadcast
address. An index of -1 means "all interfaces".

`source_id` separates two instances of the same protocol (an OSPF process id, a BGP AS number) and
is part of the owner identity in the FIB, so two instances do not silently take each other's
routes.

Determinism rules a protocol must keep: install routes in a deterministic order, never iterate an
unordered container when the order can reach a result, and draw randomness only from its own
process RNG (`op_dist_*`). The FIB itself is ordered by prefix, and its one random choice (which
equal-cost next hop a packet takes) draws from the calling process's stream.

## Compatibility switches

Two module attributes, both off by default:

- `rfc icmp errors` — generate the ICMP errors RFC 792/1812 require (Destination Unreachable, Time
  Exceeded). OPNET generates none, so the default reproduces OPNET: TTL expiry, no-route and the
  DF drop are silent and only visible through `IP.Traffic Dropped` and a log line.
- `strict ping pattern key` — reproduce OPNET's unreachable fallback ping pattern, so a ping demand
  in a network without an "IP Attribute Config" node is ignored with a log (spec 15.2, 20.20).

## Tests

`tests/test_fib.cpp` (LPM against a brute-force reference, distance and backups, multipath,
defaults, recursion), `test_qos.cpp` (classification, every scheduler against its analytic share,
RED, CAR), `test_forwarding.cpp` (a four-node chain whose end-to-end delay is checked to the
picosecond, TTL, host rules, broadcast, shutdown interfaces, statistics semantics),
`test_frag.cpp` (the fragment arithmetic, PPP, DF, re-fragmentation, the 120 s reassembly flush),
`test_icmp.cpp` (the ping round trip, timers, sessions, both fallback modes),
`test_acceptance.cpp` (the live QoS queues, failure/recovery, the RouteApi contract, the
configuration round trip, the processing models) and `test_determinism.cpp` (a byte-identical
digest for 1/2/4 partitions and 1/2/4/8 threads).

## Known gaps

Listed as deviation 20.31 in the spec: the Slot Based processing scheme, the IP cloud, multicast,
MPLS, VRF, NAT, firewall and ACL/policy routing, compression delays, IPv6, tunnels and background
traffic. A multicast datagram is dropped with "Routing Blackhole"; the rest is absent.

IGMP and PIM-SM live in `sim/modules/multicast` (see `sim/docs/multicast.md`), under their own
root process rather than under `ip_dispatch`, so this module's forwarding core still has no
multicast branch of its own. Adopting it is a matter of calling that module's functions from
`ip_dispatch`; until then the only thing `ip` carries for it is the `mcast_type` attribute of the
`ip_rte_req_v4` ICI.
