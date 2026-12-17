# Module `ip` — the IP layer as process models

Library `netlab_ip`, namespace `netlab::ip`. The behaviour contract is
[`spec-ip-icmp.md`](spec-ip-icmp.md), written from the real OPNET 14.5 installation; its section
20 lists every deviation, including the ones this implementation makes (20.23–20.31). This file
describes the code: what is where, how a node is configured, and how the wave-4 routing protocols
plug in.

> **The reference's source was read against this module on 2026-12-18**, the day the
> clean-room rule was lifted, and it produced twenty recorded disagreements: I1-I20 and V2 in
> [`reference-findings.md`](reference-findings.md). That register is machine-checked and can
> only shrink. Anything there not marked VERIFIED is one reading's claim -- read both cited
> sides before acting on it.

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

## Validation against the reference simulator (2026-12-10)

`sim/validation` has one IP case, `ip-forward-chain`: one constant-bit-rate flow over four
point-to-point hops and three statically routed routers, `h1 - r1 - r2 - r3 - h2`, at an operating
point below congestion so that every compared number is exact. **The IP forwarding path is now
compared with the reference simulator**: ten paired seeds on each side, seven statistics, all
seven pass, five of them bit-identical, and the closed form agrees with both. The seven statistics
carry four quantities, and on the delay our side and the closed form are not independent parties -
see below and the case notes, which say what each row is worth. The numbers, the bands and the
provenance are in `sim/docs/validation.md` section 14 and
`sim/validation/cases/ip-forward-chain.md`.

What the comparison pins: the static-route lookup, the TTL decrement (as `IP.Number of Hops` =
33 - TTL at delivery, which is `routers + 1` = 4), one forwarding-CPU service per transit router,
per-hop losslessness (50 packets/s in and 50 out at the middle router), and that the end-to-end
delay accumulates exactly four hops and three services and nothing else.

What it does **not** pin, though the first write-up of it said otherwise: **our** 56-bit PPP
header, or any part of our per-hop serialisation. That case has no transmitter module, so it gives
every hop a constant stream delay it computes itself as
`prop + (dgram_bits + kPppHeaderBits)/rate`, and with `qos_scheme = None` no `ip_output_iface`
child is spawned, so nothing in our model puts a datagram on a wire at a bit rate; 99.86 % of the
compared 20.894 ms is that constant. MEASURED: with the case's interfaces set back to
`LowerLayer::Unspecified` every compared number is bit-identical and the case still passes 7/7. The
56 bits are pinned instead by `tests/test_ppp_framing.cpp`, as a size on the wire, with the add
path and the strip path isolated from each other; the reference side's own 56 bits are measured by
its delay (see the capture's decomposition). The case also reaches no queue at all - no
forwarding-CPU queue, no output interface queue, no QoS discipline, no drop - no fragmentation, no
TTL expiry, no ICMP and no multipath.

### What was MEASURED about the reference IP model

Each of these was read off a real run rather than inferred, and each one is a fact our own model or
our own scenario had to match:

| what | measured |
|---|---|
| the forwarding CPU's service | ONE service per forwarded datagram, of `1/Datagram Forwarding Rate`. Confirmed by setting the attribute to 10000 and to 100000 packets/s and reading `IP.Processing Delay (sec)` back as 1.0e-4 and 1.0e-5 s |
| `Datagram Forwarding Rate` | the `ip_dispatch` **process** model's default is 100,000 packets/s, but the router **node** model overrides it: a router left alone serves at 50,000. Measured twice over, by two routes: a reference run of a router with the attribute untouched reported `IP.Processing Delay (sec)` = 2.0e-5 s, and the node model read back from the written model promotes `Processing Scheme` = Central Processing with `Datagram Forwarding Rate` = 50000. A comparison that trusts the documented default is trusting a guess |
| `IP.Processing Delay (sec)` | the latency through the IP layer, written once per forwarded datagram as `now - the instant the datagram arrived at IP` (so with an empty CPU queue it is exactly one service time), and registered `OPC_STAT_LOCAL` only |
| the host's IP layer | charges no processing delay for a locally originated or delivered datagram. Two independent readings: the fixed part of the end-to-end delay is exactly 4 hops and **3** services, not 5; and the host node model of the scenario declares its own `Datagram Forwarding Rate` as **Infinity** (read back from the written model, 2026-12-10 - the attribute is promoted with that symbol, against the 100,000 the generator sets on each router), so the host charges nothing by construction rather than by configuration |
| PPP framing | 56 bits per datagram on a point-to-point interface, in the delay of every hop of **theirs**: with the forwarding rate set to 10000 and to 100000 packets/s, the part of their end-to-end delay that does not depend on it is 0.020864 s = 4 * (1 ms + 4216/1e6 s), i.e. 4216 bits and not 4160 on the wire. `ip::kPppHeaderBits` already had the value; this is the first time it was measured in an end-to-end delay rather than in a fragment size. It is a measurement of the reference simulator: our own framing does not enter that case's numbers at all, and is guarded by `tests/test_ppp_framing.cpp` instead |
| rate statistics' shape | a sample followed by a zero **at the same instant**, which is what our `stats.hpp` already does: the router's `IP.Traffic Received`/`Sent (packets/sec)` series carry 9900 samples for 4950 forwarded datagrams - two per datagram - and end at the instant of the last one, as does the generator's `Traffic Received (bits/sec)` (9900 samples, min 0, max 4000). So a `time-average` of these statistics agrees too, unlike the Ethernet `Load` of issue E-V5 |
| IP's local statistic set | packets only: `Traffic Sent`/`Received`/`Dropped (packets/sec)` plus their multicast and broadcast variants, `Processing Delay (sec)`, `Number of Hops <--`/`-->`, `Background Traffic Delay <-- (sec)`. There is no unicast bits-per-second statistic in it - the one `bits/sec` name is `Multicast Traffic Dropped (bits/sec)` - so a per-hop throughput in bits cannot be compared at IP on either side |
| statistic names | `IP.Number of Hops` is global and appears with no node path; the local ones are `<subnet>.<node>.<module>.<group>.<statistic>`, e.g. `chain.r2.ip.IP.Processing Delay (sec)`. IP's own delay is spelled `(sec)` while the traffic generator's is `(secs)` |

### Issue I-V1 (open, OURS, cosmetic): the host writes a processing delay of zero

Our `ip_dispatch` registers and writes `IP.Processing Delay (sec)` on a host that has no forwarding
CPU configured: h1 writes 4951 samples of 0.0 over a 100 s run. The reference's own hosts were not
probed for it in this capture, so this is not a measured disagreement - it is a statistic of ours
that may be publishing a number where the reference publishes nothing, and it is the reason the
host processing delay is left out of the case's comparison instead of compared badly ("zero against
unmeasured" is not a comparison).

The question this leaves open is narrower than first written. Whether their host charges a service
is **not** open: the host node model of that scenario declares its own `Datagram Forwarding Rate`
as Infinity (read back from the written model, 2026-12-10, and now in the table above; it promotes
no `Processing Scheme` value at all, unlike the router model), which says the same thing as the
delay decomposition. The one question a probe
would answer is whether their host **writes the statistic at all** - that is, whether our 4951
zeros have a counterpart or are a statistic we publish and they do not. It costs one probe on a
reference host in the next IP capture. Nothing compared today depends on it: no reduction of the
case reads it.

### Issue I-V2 (open, OURS, a coverage limit rather than a defect): no capture reaches our per-hop serialisation

`ip-forward-chain` is the only captured IP case, and it cannot compare the cost of one hop on our
side, only the number of hops: with no transmitter module in the process engine the case hands
every hop the constant stream delay `prop + (dgram_bits + kPppHeaderBits)/rate`, and at
`qos_scheme = None` no `ip_output_iface` child is spawned, so nothing in this module serialises a
datagram at a bit rate in that scenario. MEASURED (2026-12-10, while settling the review of that
case): setting its interfaces back to `LowerLayer::Unspecified` leaves every compared number
bit-identical.

Consequences, all of them limits on what may be claimed rather than wrong behaviour:

* our PPP framing and our per-hop serialisation are pinned by unit tests only:
  `tests/test_ppp_framing.cpp` for the 56 bits as a size on the wire (both places IP adds them -
  the forwarding core's send site and `ip_output_iface`'s - and the strip on arrival), and
  `tests/test_acceptance.cpp` for the output queue that paces departures at the rate configured
  for it (there an absolute `Maximum Reserved Bandwidth`, not the link's own rate).
  Both framing sites are mutation-checked: disabling either one fails `test_ppp_framing.cpp` and
  nothing else, the ip-forward-chain comparison included.
  Whether that queue's service time counts the 56 bits is not compared with the reference
  simulator at all;
* a reference comparison of the *forwarding-CPU queue* needs the link rate raised or the payload
  cut together with the interarrival, and a comparison of a *link or output-interface queue* needs
  the transmitter module (or a per-hop output queue) first;
* a case with a variable frame size cannot be built the way this one is at all.

Closing it is a kernel/process-engine task (a transmitter model), not an IP one, which is why it
is recorded here as a limit on the IP validation rather than as an IP defect.

## Known gaps

Listed as deviation 20.31 in the spec: the Slot Based processing scheme, the IP cloud, multicast,
MPLS, VRF, NAT, firewall and ACL/policy routing, compression delays, IPv6, tunnels and background
traffic. A multicast datagram is dropped with "Routing Blackhole"; the rest is absent.

IGMP and PIM-SM live in `sim/modules/multicast` (see `sim/docs/multicast.md`), under their own
root process rather than under `ip_dispatch`, so this module's forwarding core still has no
multicast branch of its own. Adopting it is a matter of calling that module's functions from
`ip_dispatch`; until then the only thing `ip` carries for it is the `mcast_type` attribute of the
`ip_rte_req_v4` ICI.

## ICI formats this module declares that another module declares differently

Found on 2026-12-17 by `netlab_format_agreement_tests`, which registers every module's formats
into its own registry and compares every name that more than one module declares. Each of these is
a defect: a format is found by name, so where two declarations disagree, the module that registers
second writes fields the registered format does not have, `set_*` returns an error the call site
discards, and the reader reads a field that was never set. Nothing distinguishes a value lost that
way from one never written. The test pins the list by name so that it can only shrink.

**The list is empty. All 21 names declared by more than one module agree, field for field.**

Three of this module's formats were on it and all three are closed: `ip_encap_req_v4` and
`ip_encap_ind_v4` on 2026-12-17 (below -- one of the two was losing addresses), and
`ip_arp_req_v4` later the same day, which was the last of the nine the census found anywhere.
`known_disagreements()` in `netlab_format_agreement_tests` is now `{}`, and the test fails in both
directions: a new disagreement fails the census, and a pin that no longer holds fails too.

For `ip_arp_req_v4` the recorded direction was backwards -- this module's single integer was the
lossy one, not `arp`'s three value attributes -- and reading the reference's *code* rather than its
ICI file is what settled it. `sim/docs/arp.md` and `sim/docs/validation.md` section 27 carry the
measurement; this module now declares the same six attributes and writes the family and the
address at both of its `ip_arp_req_v4` sites.

### `ip_encap_req_v4` / `ip_encap_ind_v4`, fixed 2026-12-17

Read off `ip/ip_encap_req_v4.ic.m` and `ip/ip_encap_ind_v4.ic.m`, each is thirteen attributes. The
request carries `RSVP Packet Route Info` sixth; this module's declaration left it out, so a
transport that filled it wrote into nothing. The indication carries `dest_addr` eighth, after
`Type of Service`; this module declared it second. Both are now the reference's list in the
reference's order, with `DF` appended to the request — that one attribute is ours on purpose
(spec 20.29), because no standard transport of the reference can ask for "do not fragment", and
`udp` now declares it too so the two agree.

**An ICI attribute is declared width-free.** The reference's `.ic.m` gives a kind and a default
and no width, which is the honest shape: an ICI is never transmitted, so a width describes
nothing. It is not merely redundant. A declared width is range-checked on every write
(`packet/src/record.cpp`), and an IPv4 address held as a positive `uint32` does not fit a *signed*
32-bit field — `src_addr` 192.168.0.1 is 3 232 235 521, which is ≥ 2³¹. `udp` declared the
indication's addresses at 32 bits, so whenever `udp` registered first:

```
udp first: src_addr declared 32 bits   set_int(3232235521) -> REFUSED  read back 0 -> 0.0.0.0
ip  first: src_addr declared 64 bits   set_int(3232235521) -> ok       read back 192.168.0.1
```

— measured on this machine against the development build (`bmerged`, Debug, ASan/UBSan) with the
exact write `ip/src/forwarding.cpp` makes. Both addresses of every indication were lost for any
address from 128.0.0.0 up, and `forwarding.cpp` discards the error, so nothing said so. After the
fix both orders read back 192.168.0.1 and `dest_addr` sits at index 7 in both.

`netlab_format_agreement_tests` holds this: the census pins the remaining disagreements by name
and fails in both directions, and a third test case asserts the two formats' field counts, the
positions of `RSVP Packet Route Info`, `Type of Service` and `dest_addr`, that the addresses are
width-free, and that the forwarding write round-trips — in both registration orders.

### `state_vars` describes our own state (2026-12-17)

This module's `FsmDef::state_vars` (and `temp_vars`) list the members its own classes declare, in
our names and our C++ types — not the reference's state-variable block, which is C in the
reference's header types and identifiers. `sim/CONTRACT.md`'s clean-room rule enumerates what may
be taken from the installation and a declaration is not on that list. The convention is in
`sim/docs/model-authoring.md`; the change and what it was measured against are in
`sim/docs/validation.md` section 28.
