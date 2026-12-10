# Behaviour specification: IP multicast (IGMP, PIM-SM, the multicast route table) as implemented in OPNET Modeler 14.5

Status: implementation-ready behaviour spec, written from a clean-room study of the real
OPNET 14.5 standard model library (`/home/user/opnet_std/std/`, read-only). Nothing here is copied
from OPNET files: only names, numbers, orderings, field layouts and observable behaviour are
recorded, described in my own words. Every claim carries a tag:

- **[V `file`]** — verified: I read it in that file of the real installation and the note says what
  I saw.
- **[U]** — unverified: reasoning, or a gap I could not close. Section 28 lists every one of them
  with the reason.

An independent fact-check pass has since gone through the document claim by claim against the same
installation. It re-read the three IGMP process models, `ip_pim_sm`, the two support files, the
multicast parts of the headers and the binary attribute records, corrected what it found wrong, and
closed four of the unverified items by decoding the attribute-record format (section 28.2). Where
that pass changed a number or a conclusion, the text below is the corrected version.

The reader is an engineer who will implement IGMP and PIM-SM in C++23 on `netlab::process` without
ever looking at OPNET. Section 25 says how it plugs into our existing modules and names the
`op_*` KPs the process module still lacks. Section 27 is the numbered acceptance-test list, and
section 28 is the list of everything that could not be verified.

Files inspected (all under `/home/user/opnet_std/std/`):
`ip/ip_igmp_host.pr.c`, `ip/ip_igmp_host.pr.m`, `ip/ip_igmp_rte_intf.pr.c`,
`ip/ip_igmp_rte_intf.pr.m`, `ip/ip_igmp_rte_grp.pr.c`, `ip/ip_igmp_rte_grp.pr.m`,
`ip/ip_igmp_support.ex.c`, `ip/ip_igmp.pk.m`, `ip/ip_pim_sm.pr.c`, `ip/ip_pim_sm.pr.m`,
`ip/ip_pim_sm_support.ex.c`, `ip/ip_pim_sm.pk.m`, `ip/ip_mcast_support.ex.c`,
`ip/ip_mcast_custom_rte_table.ex.c`, `ip/ip_custom_mrp.pr.c`, `ip/ip_custom_mrp.pr.m`,
`ip/ip_dispatch.pr.c`, `ip/ip_dispatch.pr.m`, `ip/ip_rte_support.ex.c`, `ip/ip_arp_v4.pr.c`,
`ip/ip_rte_req_v4.ic.m`, `ip/ip_rte_ind_v4.ic.m`, `ip/ip_notif_log_support.ex.c`,
`ip/ip_addr_v4.ex.c`, and the binaries `ip/ip_dispatch.pr.m`, `ip/ip_pim_sm.pr.m`,
`ip/ip_igmp_host.pr.m`, `ip/ip_igmp.pk.m`, `ip/ip_pim_sm.pk.m`,
`applications/gna_clsvr_mgr.pr.c`,
`include/ip_igmp_support.h`, `include/ip_pim_sm_support.h`, `include/ip_mcast_support.h`,
`include/ip_mcast_custom_rte_table.h`, `include/ip_rte_v4.h`, `include/ip_cmn_rte_table.h`,
`include/ip_addr_v4.h`, `include/ip_support.h`, `include/ip_notif_log_support.h`,
`include/ip_rte_support.h`.

Reading method: the `.pr.c` files are the generated C form of the process models and are plain
text, so FSM tables, executives and support procedures can be read directly. The `.pr.m`/`.pk.m`
files are binary; attribute names, descriptions and symbolic values come out with `strings`, and
numeric defaults and packet-field bit widths were taken out of the binary with a small Python
dumper that prints the bytes around a name (`/tmp/.../scratchpad/parse_attr.py`, not part of the
repo).

Scope: IPv4 multicast only — group membership (IGMP), the per-node multicast route table, the RPF
rule, PIM sparse mode in full, the "custom multicast routing protocol" hook, how a group address
reaches the link layer, and every attribute, statistic and log message on that path. IPv6
multicast, MSDP, MBGP, multicast QoS and the multicast parts of MPLS are out of scope; they are
mentioned only where they touch this path.

---------------------------------------------------------------------------------------------------

## Table of contents

1. What OPNET 14.5 actually models (and what it only pretends to)
2. Process inventory: what runs where
3. Creation order and the start-time rule
4. Group address handling: the registration list, the class-D test, well-known groups
5. From the multicast route table down to Ethernet
6. Packet formats, field by field
7. ICI formats
8. Shared memories and inter-process calls
9. IGMP: versions, attributes and the derived timers
10. Process `ip_igmp_host`: state table and algorithms
11. Process `ip_igmp_rte_intf`: state table, querier election, algorithms
12. Process `ip_igmp_rte_grp`: state table and algorithms
13. IGMP statistics and log messages
14. PIM-SM: data model (route entries, oif entries, neighbours, DR, RP)
15. Process `ip_pim_sm`: state table and event decoding
16. PIM-SM: hello, neighbour liveness and DR election
17. PIM-SM: RP discovery (static, auto-RP, bootstrap) and the group-to-RP hash
18. PIM-SM: join/prune processing, (\*,G) and (S,G) state, expiry and refresh
19. PIM-SM: data forwarding, register/register-stop, the SPT switchover rule, assert
20. PIM-SM: failure/recovery, RPF update, statistics, log messages, export tables
21. The custom multicast routing protocol hook (`ip_custom_mrp`)
22. Attribute tables, defaults and derived values (complete)
23. Statistics tables (complete)
24. Timers and constants (summary)
25. How this plugs into our modules, and the `op_*` KPs we still need
26. Deliberate simplifications and deviations (OPNET vs the RFCs, and ours vs OPNET)
27. Acceptance tests our C++ implementation must pass (53 numbered cases)
28. What I could NOT verify, and why
29. Corrections and clarifications from building the C++ implementation

---------------------------------------------------------------------------------------------------

## 1. What OPNET 14.5 actually models (and what it only pretends to)

OPNET's GUI offers per-interface multicast routing protocols `DVMRP`, `PIM-DM`, `PIM-SM` and
`PIM-SDM`, and per-interface IGMP versions 1, 2 and 3. Only a subset is simulated:

| Offered in the GUI | Simulated? | Evidence |
|---|---|---|
| PIM-SM | yes, in full | process model `ip_pim_sm` exists and is instantiated [V `ip_dispatch.pr.c`: `ip_rte_pim_sm_create_init` creates process `"ip_pim_sm"`] |
| PIM-DM, PIM-SDM, DVMRP | no | the per-interface `Routing Protocol(s)` attribute's own help text states that only PIM-SM is supported by the simulation engines, and no `.pr.m` for PIM-DM or DVMRP exists anywhere under `std/` [V `ip_dispatch.pr.m` strings; V directory listing of `std/ip/`] |
| IGMP version 1 / 2 / 3 selector | no | the per-interface `Version` attribute is explicitly marked as not affecting simulation behaviour [V `ip_dispatch.pr.m` strings: the `Version` attribute carries the "does not affect simulation behavior" marker] |
| What IGMP behaviour is actually coded | one version | the coded behaviour is IGMPv2: there are three message types (query, report, leave-group), a group-specific query, explicit leave, a querier election and a last-member-query procedure [V `ip_igmp_support.h`, `ip_igmp_rte_*.pr.c`] |
| Immediate-leave ACL, allowed-groups ACL, fast-switch groups, TTL threshold, CGMP, token-ring functional address, multicast rate limits, multicast route limits, multicast static routes, route maps for scoping | no | every one of these attributes carries the "does not affect simulation behavior" marker, or (route limits / rate limits / static multicast routes) is never read by any model source [V `ip_dispatch.pr.m` strings; V grep of `std/ip/*.c` for the attribute names] |

So an implementation that reproduces OPNET must implement **IGMPv2 + PIM-SM**, and must accept and
ignore the rest. There is no PIM-DM and no DVMRP to write. [V as above]

One more structural fact: the whole of IGMP is bypassed when the node's `Multicast Routing
Protocol` attribute is not `PIM-SM`. In that case a single `ip_custom_mrp` child is created
instead, standard IGMP is never instantiated, application join/leave requests are refused with a
log message, and RSVP is forced off on the node. [V `ip_dispatch.pr.c`, the
`if (mcast_rte_protocol == IpC_Rte_Pim_Sm) … else …` block that also sets
`module_data.rsvp_status = OPC_FALSE`]

---------------------------------------------------------------------------------------------------

## 2. Process inventory: what runs where

All multicast processes are children of the single `ip` processor module's root process
`ip_dispatch`; none of them owns a module, a stream or a queue. They reach the wire only by asking
the parent to send a datagram.

| Process model | Instances | Parent | Role |
|---|---|---|---|
| `ip_igmp_host` | exactly one, on a node that is **not** a multicast router | `ip_dispatch` | keeps the per-interface list of groups the local applications joined; sends reports and leaves; answers queries | [V `ip_dispatch.pr.c` `ip_rte_igmp_host_create_init`] |
| `ip_igmp_rte_intf` | one per IP interface with IGMP enabled, on a multicast router | `ip_dispatch` | the per-interface IGMP router side: querier/non-querier election, periodic general queries, demultiplexing of reports/leaves/group-specific queries to a per-group child | [V `ip_dispatch.pr.c` `ip_rte_igmp_rte_intf_create_init`] |
| `ip_igmp_rte_grp` | one per (interface, group) for which a report has been seen | `ip_igmp_rte_intf` | the per-group membership state machine on that interface: group membership timer, last-member-query retransmissions, notifies PIM-SM when the group gains or loses local members, destroys itself when the group times out | [V `ip_igmp_rte_intf.pr.c` `ip_igmp_rte_intf_create_invoke_child_process` creates `"ip_igmp_rte_grp"`] |
| `ip_pim_sm` | exactly one, on a multicast router | `ip_dispatch` | everything else: neighbours, DR election, RP discovery, the multicast route table, join/prune, register/register-stop, data forwarding, SPT switchover | [V `ip_dispatch.pr.c` `ip_rte_pim_sm_create_init`] |
| `ip_custom_mrp` | exactly one, on a multicast router whose multicast routing protocol is not PIM-SM | `ip_dispatch` | the user-extension hook; forwards along a table the user fills from outside | [V `ip_dispatch.pr.c` `ip_rte_custom_mrp_create_init`] |

Support code: `ip_igmp_support.ex.c` (attribute reading, IGMP packet and datagram construction,
group-element list helpers), `ip_pim_sm_support.ex.c` (all PIM message and state allocators, the
group-to-RP selection), `ip_mcast_support.ex.c` (the node's multicast address registration list),
`ip_mcast_custom_rte_table.ex.c` (the custom multicast table). `ip_rte_support.ex.c` holds the
multicast part of the forwarding decision.

A node is "a multicast router" exactly when the per-node attribute `Multicast Routing` under
`IP Multicasting` is `Enabled`; this is read once by `ip_dispatch` into a flag and is what
`ip_node_is_mcast_router()` tests. [V `ip_dispatch.pr.c`, reads `"Multicast Routing"` from the
first child of the `"ip multicast information"` compound attribute]

### 2.1 Interface-level enabling: two independent flags

Each interface record carries two separate bits [V `include/ip_rte_v4.h`: `flags` field with
`IPC_INTF_FLAG_MCAST_ENABLED` and `IPC_INTF_FLAG_IGMP_ENABLED`]:

- **multicast enabled** — set from `IP Multicasting → Interface Information → <name> → Status`.
  Controls whether a multicast datagram may be *forwarded out of*, or *accepted on*, this
  interface. On a PIM-SM router the PIM process may set it. On a host node it is taken from
  `IP Host Parameters → Multicast Mode`. [V `ip_dispatch.pr.c` around the interface-table build;
  `ip_rte_intf_mcast_enabled_set`]
- **IGMP enabled** — set from `IGMP Parameters → Interface Information → <name> → Status`
  (and the same under `Subinterface Information`). On a host it is simply a copy of the multicast
  flag. Controls whether an `ip_igmp_rte_intf` child is created, whether the default groups are
  registered, and whether an arriving IGMP datagram is accepted. [V `ip_dispatch.pr.c`
  `ip_igmp_iface_enabled` and the two call sites]

An IGMP datagram that arrives on an interface without the IGMP bit is dropped with a log message
and no further processing. [V `ip_dispatch.pr.c` `ip_dispatch_igmp_child_invoke`, calls
`ipnl_protwarn_mcast_igmp_pkt_on_unsupp_intf` then destroys the packet]

---------------------------------------------------------------------------------------------------

## 3. Creation order and the start-time rule

During `ip_dispatch`'s routing-information phase, after the interface table, the connected routes
and the static routes exist [V `ip_dispatch.pr.c`, the block quoted in section 1]:

```
if node.multicast_routing_protocol == PIM_SM:
    if not node.is_mcast_router:
        create child "ip_igmp_host"           # one, with the IP↔child shared memory
        invoke it once with no argument memory  (it initialises itself)
    else:
        s = outcome of the "Start Time" distribution of IP Multicasting
        if s < 5.0: s = 5.0
        create child "ip_pim_sm";  invoke it with &s      # PIM FIRST
        for each interface i with IGMP enabled:
            create child "ip_igmp_rte_intf"
            invoke it with an argument memory holding
                { interface_number = i,
                  ip_address       = interface i primary address,
                  intf_name        = interface i full name,
                  pim_sm_ph        = the PIM-SM process handle,
                  mcast_start_time = s }
    register the default multicast groups (section 4.3)
else:
    if node.is_mcast_router: create and invoke child "ip_custom_mrp"
    node.rsvp_status = false
```

Facts worth fixing in the implementation:

- **PIM-SM is created before the IGMP router processes**, because each IGMP router interface
  process is handed PIM-SM's process handle and later invokes it directly. [V `ip_dispatch.pr.c`,
  explicit ordering with a comment to that effect]
- **The same start time is used by PIM-SM and by every IGMP router interface process.** It is one
  draw from the node's `Start Time` distribution (default `constant (65)` seconds), clamped up to
  5 s. [V `ip_dispatch.pr.c`; V `ip_dispatch.pr.m` strings: `Start Time`, unit `seconds`, default
  `constant (65)`, plus the help text saying a value below 5 s becomes 5 s]
- Hosts have **no** start time: `ip_igmp_host` is live immediately and sends its first unsolicited
  report the moment an application joins. [V `ip_igmp_host.pr.c`: no start-time self interrupt]
- `ip_igmp_rte_grp` children are created lazily, on the first membership report for a group on
  that interface. [V `ip_igmp_rte_intf.pr.c` state `REPORT_RECVD`]

---------------------------------------------------------------------------------------------------

## 4. Group address handling

### 4.1 The class-D test

An IPv4 address is multicast iff its first octet is in `224 … 239` inclusive (`> 223 && < 240`).
[V `include/ip_addr_v4.h`, macro `ip_address_is_multicast`]

### 4.2 The node's multicast registration list

`ip_dispatch`'s shared module data owns one list of registration records; every entry is
`{ group address, interface index, application port }`. [V `include/ip_mcast_support.h`,
`InetT_Mcast_Addr_Info`; V `ip_dispatch.pr.c`, `module_data.mcast_addr_list_ptr`]

- `register(addr, intf, port)` — refuses (prints a minor ODB message and returns) if `addr` is not
  class D; otherwise appends the record **only if the lookup below finds nothing**. Note that the
  guard is the asymmetric lookup, not an equality test: registering `(G, i, -1)` when `(G, i, 5)` is
  already present adds nothing, because a queried port of `-1` matches any stored port. Exact
  duplicates are therefore impossible, and so are some non-duplicates; the list is append-ordered
  and linearly searched. [V `ip_mcast_support.ex.c` `Inet_Address_Multicast_Register`, whose only
  guard is `inet_mcast_addr_info_get (…) == OPC_NIL`]
- `deregister(addr, intf, port)` — removes the first matching record. With `port = -1`
  (`IP_MCAST_NO_PORT`) it matches on (address, interface) only. A deregistration that matches
  nothing prints a major ODB warning and does nothing. [V `ip_mcast_support.ex.c`
  `inet_mcast_addr_info_delete`]
- The lookup `get(list, addr, intf, port)` matches when: the ports are equal **or** the queried
  port is `-1`; and the interfaces are equal **or** the *stored* interface is `-1`
  (`IP_MCAST_ALL_INTFS`); and the addresses are equal. Note the asymmetry — a wildcard interface is
  only honoured on the stored side, a wildcard port only on the query side. [V
  `ip_mcast_support.ex.c` `inet_mcast_addr_info_get`]
- Two derived predicates: `accept(addr, intf, port)` (is this node a member?) and
  `dest_is_local(addr, intf)` (same with port `-1`). [V `include/ip_mcast_support.h` macros]

### 4.3 Well-known groups registered automatically

For every interface with IGMP enabled [V `ip_dispatch.pr.c` `ip_rte_default_mcast_addr_register`]:

| Group | Registered on | Constant |
|---|---|---|
| `224.0.0.1` all systems | every IGMP-enabled interface, host **and** router | `IPC_ALL_SYSTEMS_MULTICAST_ADDR` [V `include/ip_addr_v4.h`] |
| `224.0.0.2` all routers | only if the node is a multicast router | `IPC_ALL_ROUTERS_MULTICAST_ADDR` |
| `224.0.0.13` all PIM routers | only if the node is a multicast router | `IPC_ALL_PIM_ROUTERS_MULTICAST_ADDR` |

All three with `port = -1`. There is no other automatic registration on the IPv4 side.

### 4.4 How an application joins or leaves

The application manager builds two ICIs of format `ip_rte_req_v4` at configuration time, one for
joining and one for leaving, and sends them to the `ip` module as remote interrupts. [V
`applications/gna_clsvr_mgr.pr.c`: creates `ip_rte_req_v4` ICIs with `type = IpC_Rte_Mcast_Ici`,
`mcast_type = IpC_Igmp_Host_Join_Req` / `..._Leave_Req`, `multicast_major_port = 0`,
`multicast_minor_port = 0`, the group address, and the application's port]

`ip_dispatch` handles such an interrupt as follows [V `ip_dispatch.pr.c`
`ip_dispatch_handle_mcast_rsvp`]:

```
read type from the ICI
if type != Mcast:  (RSVP / VPN paths, out of scope)
if node.multicast_routing_protocol != PIM_SM:
    log "custom multicast: application join/leave is invalid"; ignore
else if node.is_mcast_router:
    log "join/leave refused: this node is a multicast router"; ignore  # see section 1
else:
    copy major_port, group address, mcast_type, application_port into the IP→child shared memory
    if mcast_type == Join:
        if interface[major_port].igmp_enabled:
            register(group, major_port, application_port)
            invoke the ip_igmp_host child                 # it will send the report
        else: log "invalid interface"
    if mcast_type == Leave:
        if interface[major_port].igmp_enabled:
            deregister(group, major_port, application_port)
            invoke the ip_igmp_host child                 # it will send the leave
        else: log "invalid interface"
    else (any other mcast_type): log "invalid application request"
destroy the ICI
```

Two consequences to reproduce: the registration happens in `ip_dispatch`, **before** the IGMP host
process runs, so the host process can already see the node as a member; and a multicast **router**
node can never have a local application member — the request is refused with a log. The only way
a router has local members is the static `Membership Groups` list (section 9.5).

### 4.5 Reception of a multicast datagram by the owning node

For an arriving datagram whose destination is class D, `ip_dispatch` splits three ways
[V `ip_dispatch.pr.c`, the protocol dispatch chain in the packet-arrival path]:

1. `protocol == IGMP` and the node's multicast protocol is PIM-SM → hand to the IGMP child
   (section 2.1 / 8.2).
2. `protocol == PIM`, **or** (the node is a multicast router and the destination is class D) →
   hand to the multicast routing child, with these pre-emptions in order:
   - `protocol == RSVP` → the RSVP forwarding path instead;
   - `protocol == OSPF` or `EIGRP` → delivered up to `ip_encap` if and only if the node is a
     registered member of that group on the receiving interface, otherwise silently destroyed;
   - otherwise → the PIM-SM (or custom) child. If the node is **not** a multicast router at this
     point, that is a fatal configuration error: a log entry is written and the simulation ends.
3. anything else → the normal unicast/local-delivery path.

If the node is a multicast router, the destination is class D, the protocol is not RSVP, and the
node is **not** itself a registered member of the group on the receiving interface, the datagram is
marked as "multicast data packet on a router" and is deliberately **not reassembled** before being
handed to the multicast child — fragments are forwarded as fragments. [V `ip_dispatch.pr.c`
`ip_dispatch_incoming_packet_info_get`, sets `ip_mcast_data_pkt_on_rte`]

A multicast datagram arriving without an `ip_rte_ind_v4` ICI, or with `intf_recvd_index == -1`,
ends the simulation with an error. [V same function, two `op_sim_end` calls]

---------------------------------------------------------------------------------------------------

## 5. From the multicast route table down to Ethernet

### 5.1 The multicast branch of the forwarding decision

The forwarding core calls a separate function for a class-D destination
(`ip_rte_mcast_datagram_dest_get`) instead of the unicast one, then sets the packet's transmission
type to MCAST. [V `ip_rte_support.ex.c`, the multicast branch — precisely:
`if (multicast_dest_addr) { … ip_rte_mcast_datagram_dest_get(…); intf_ici_fdstruct_ptr->pkt_dest_type = IPC_PKT_TXTYPE_MCAST; broadcast = (output_table_index == IP_BROADCAST_ALL_INTERFACES); }`]

The multicast decision is **not** a route-table lookup. It is "which single interface did the
caller name?":

```
if the datagram was handed down by a higher layer or by a child process:
    if multicast_major_port is the invalid marker:
        if the node is a gateway:  deliver to the higher layer (i.e. to PIM-SM), recvd_index = invalid
        else:                      multicast_major_port = 0
    (RSVP, IPv6 all-nodes, MANET special cases)
    i = multicast_major_port
    if interface[i] is multicast-enabled (or the destination is the MANET IMEP group):
        if interface[i] is a loopback:  log, FAIL
        next hop  := the IPv4 subnet broadcast address of interface i      # see 5.2
        out index := i
        SUCCESS
    else:
        log "cannot forward multicast packet out of this interface"
        count it in IP.Multicast Traffic Dropped; FAIL
else (the packet came from the lower layer):
    i = intf_recvd_index  (error-exit if -1)
    IPv6 all-nodes / IMEP: deliver up
    if interface[i] is not multicast-enabled:  count the drop; FAIL
    …
```

[V `ip_rte_support.ex.c` `ip_rte_mcast_datagram_dest_get`, read in full]

A failure here is reported as a discard with reason `"Multicast Packet on Broadcast Media"` when the
packet came from the lower layer and `"Outgoing Interface Does Not Support Multicast"` when it came
from the application. [V `ip_rte_support.ex.c`, the `got_datagram_info == FAILURE` block]

So: **the multicast routing decision lives entirely inside PIM-SM.** PIM-SM decides the set of
outgoing interfaces, then emits one copy per interface naming the interface in the shared memory;
the IP forwarding core only checks the named interface is multicast-capable.

### 5.2 Reaching the link layer

For IPv4 the next-hop address written into the ARP request is **the outgoing interface's subnet
broadcast address**, not the group address. The comment in the source says this is to make
subinterfaces on point-to-point links work. [V `ip_rte_support.ex.c`, the two
`inet_rte_v4intf_broadcast_addr_get (intf_info_ptr)` assignments in
`ip_rte_mcast_datagram_dest_get`]

`ip_arp_v4` then sends the frame to the MAC broadcast address: its first test is "if the next-hop
address is the broadcast address, **or is class D**, or is this interface's directed broadcast,
send to `ARPC_BROADCAST_ADDR`", with no ARP exchange and no cache lookup. [V `ip_arp_v4.pr.c`, the
`arp_packet_send (is_arp_packet, pkptr, ARPC_BROADCAST_ADDR, …)` branch]

**There is therefore no IP-multicast-to-Ethernet-multicast address mapping in OPNET 14.5.** No
`01:00:5e:xx:xx:xx` group MAC is ever computed; IP multicast is carried in Ethernet broadcast
frames. The GUI offers a "map multicast addresses to the token-ring functional address
0xC000.0004.0000, otherwise to FF:FF:FF:FF:FF:FF" switch, and that attribute carries the
"does not affect simulation behavior" marker. [V `ip_arp_v4.pr.c`; V `ip_dispatch.pr.m` strings]
The practical consequence for us: every station on a shared segment receives every multicast frame
and the filtering happens at the IP layer against the registration list of section 4.2, and a
switch cannot do IGMP snooping because there is nothing to snoop on in the MAC header. [U — I did
not read the bridge models to confirm they have no multicast handling of their own.]

### 5.3 Multicast statistics written on this path

| Statistic | Written when |
|---|---|
| `IP.Multicast Traffic Sent (packets/sec)` | a multicast datagram leaves the node [V `ip_dispatch.pr.c` registration; `ip_rte_support.ex.c` update site] |
| `IP.Multicast Traffic Received (packets/sec)` | a multicast datagram arrives |
| `IP.Multicast Traffic Dropped (packets/sec)` | the chosen (or receiving) interface is not multicast-enabled |
| `IP.Multicast Traffic Dropped (bits/sec)` | same event, in bits |

All four are local, scalar-indexed `OPC_STAT_INDEX_NONE`. [V `ip_dispatch.pr.c`
`ip_rte_stathandle_init`, exact names read from the `op_stat_reg` call sites]

---------------------------------------------------------------------------------------------------

## 6. Packet formats, field by field

### 6.1 `ip_igmp` — the IGMP message

[V `ip_igmp.pk.m`, names from `strings`, widths and defaults read out of the binary]

| # | Field | Type | Bits | Default | Meaning |
|---|---|---|---|---|---|
| 0 | `type` | integer, signed, big endian | 8 | unset | `17` query, `22` report, `23` leave group |
| 1 | `max resp time` | integer, signed, big endian | 8 | unset | maximum response time in **tenths of a second** |
| 2 | `checksum` | integer, signed, big endian | 16 | unset | **never written and never read by any model code** |
| 3 | `group address` | integer, signed, big endian | 32 | unset | the group, or 0 in a general query |

Total 64 bits = 8 bytes, the RFC 2236 size. The message type values are the real IGMP type codes:
`0x11 = 17`, `0x16 = 22`, `0x17 = 23`. [V `include/ip_igmp_support.h`,
`IpT_Igmp_Msg_Type { Membership_Query = 17, Membership_Report = 22, Leave_Group = 23 }`]

There is **no** IGMPv1 report type (`0x12`), no IGMPv3 membership report (`0x22`) and no source
list anywhere in the format. [V the format has exactly four fields]

Construction: all three messages are built by one helper that sets `type`, `max resp time` and
`group address` and leaves `checksum` untouched. [V `ip_igmp_support.ex.c`
`ip_igmp_create_igmp_msg`]

A general query is encoded as `type = 17, group address = 0`; a group-specific query as
`type = 17, group address = G`. The decoder returns the type and separately reports
"group-specific" when the type is query **and** the group address is non-zero. [V
`ip_igmp_support.ex.c` `ip_igmp_get_igmp_msg_type`]

### 6.2 The IP datagram that carries an IGMP message

One helper builds it [V `ip_igmp_support.ex.c` `ip_igmp_create_ipdgram`]:

| Datagram field | Value |
|---|---|
| `data` (nested packet) | the IGMP message |
| bulk size | the IGMP message's total size in bits (so the payload is modelled, not duplicated) |
| `fields.dest_addr` | the destination the caller gave (the group, `224.0.0.1` or `224.0.0.2`) |
| `fields.connection_class` | 0 |
| `fields.protocol` | IGMP |
| `fields.ttl` | **1** |
| `fields.orig_len` | IGMP size in bytes (= 8) |
| `fields.frag_len` | the same |
| `fields.original_size` | `160 + IGMP size in bits` (= 224 bits = 28 bytes: a 20-byte IPv4 header plus 8) |
| `fields.frag` | 0 |
| `fields.compression_method` | none |
| `fields.options_field_set` | false |

No source address is set here; the IP layer fills it from the outgoing interface. [U — I did not
re-read the source-address selection path for a child-originated multicast datagram, so "the
outgoing interface's primary address" is an inference from the unicast path.]

### 6.3 `ip_pim_sm` — the PIM message

[V `ip_pim_sm.pk.m`, names from `strings`, widths and defaults read out of the binary]

| # | Field | Type | Bits | Default | Meaning |
|---|---|---|---|---|---|
| 0 | `ver` | integer, signed, big endian | 4 | `2` | PIM version, fixed at 2 |
| 1 | `type` | integer, signed, big endian | 4 | unset | message type, see below |
| 2 | `reserved` | integer, signed, big endian | 8 | `0` | never read |
| 3 | `checksum` | integer, signed, big endian | 16 | unset | **never written and never read** |
| 4 | `message` | structure | 0 | unset | pointer to the per-type body structure (section 6.4) |
| 5 | `data pkt` | packet | 0 | unset | the encapsulated data packet, used by Register only |

The four header fields are 32 bits in total, matching the RFC 2362 PIM header. The body is carried
as a **structure field of declared size 0**, i.e. the message body costs no simulated bits unless
the sender adds them explicitly; and the encapsulated data packet in a Register message is a real
nested packet, so it does cost its own bits. [V the `.pk.m` binary: the two trailing fields have
size `0` and types `structure` / `packet`]

Message types [V `include/ip_pim_sm_support.h` `IpT_Pim_Sm_Msg_Type`]:

| Value | Name | Modelled? |
|---|---|---|
| 0 | Hello | yes |
| 1 | Register | yes |
| 2 | Register-Stop | yes |
| 3 | Join/Prune | yes |
| 4 | Bootstrap | declared only — see 17.1 |
| 5 | Assert | declared only — see 19.6 |
| 8 | Candidate-RP-Advertisement | declared only |
| −1 | invalid | sentinel |

Types 6 (Graft) and 7 (Graft-Ack), which only PIM-DM uses, are absent from the enumeration, which
is consistent with PIM-DM not being modelled.

### 6.4 The PIM message body structures

The `message` field holds a small wrapper `{ msg_type, pointer to the body }` so that the ODB
packet printer can dispatch on the type. [V `include/ip_pim_sm_support.h` `IpT_Pim_Sm_Msg`]

**Hello body** — a single option triple, not a list [V `IpT_Pim_Sm_Hello_Msg`]:

| Field | Type | Meaning |
|---|---|---|
| `option_type` | int | option type code |
| `option_len` | int | option length in **bytes** |
| `option_value` | double | the value |

Only one option is ever carried, the hold time. There is no generation ID, no DR priority option,
no LAN prune delay. [V the structure has exactly three scalar members; see 16.1 for the values]

**Register body** [V `IpT_Pim_Sm_Register_Msg`]:

| Field | Type | Meaning |
|---|---|---|
| `border_bit` | Boolean | B bit |
| `null_bit` | Boolean | N bit (null register) |

The encapsulated datagram travels in the packet's own `data pkt` field, not in the structure.

**Register-Stop body** [V `IpT_Pim_Sm_Register_Stop_Msg`]: `{ grp_addr, src_addr }` — the group
and the source that must stop being encapsulated. No group mask.

**Join/Prune body** [V `IpT_Pim_Sm_Join_Prune_Msg`]:

| Field | Type | Meaning |
|---|---|---|
| `upstream_neighbor_addr` | IPv4 address | the neighbour the message is addressed to |
| `upstream_neighbor_intf` | int | the interface index to reach it (local bookkeeping) |
| `num_grps` | int | number of group sets |
| `hold_time` | double, **seconds** | how long the receiver must keep the state |
| `join_prune_lptr` | list of group sets | the body |

Each group set [V `IpT_Pim_Sm_Join_Prune_List_Elem`]:

| Field | Meaning |
|---|---|
| `grp_addr` | the group |
| `num_join_src` / `num_prune_src` | counts |
| `join_src_lptr` / `prune_src_lptr` | lists of source records |

Each source record [V `IpT_Pim_Sm_Join_Prune_Src`]: `{ src_addr, wc_bit, rpt_bit }`. The source
address is the RP's address when `wc_bit` is set. **There is no mask length and no "number of
joined/pruned sources" encoded in bits** — the group mask field of the real protocol is absent.

### 6.5 Message sizes on the wire

Because the body is a zero-size structure, a PIM control message costs only the bits the sender
adds explicitly when it hands the packet to `ip_pim_sm_send_pkt`. All four senders do add bits;
the exact arithmetic is in sections 16.1, 18.6, 19.5 and 19.9, and the resulting sizes are:

| Message | Simulated size |
|---|---|
| Hello | 32 + 16 + 16 + 32 = **96 bits (12 bytes)** |
| Join/Prune | 32 + 32 + 32 + per group (64 + 32) + 64 per source record = **96 + 96·G + 64·S bits** |
| Register | 32 + 1 + 1 + 30 = 64 bits **plus the whole encapsulated datagram's bits** |
| Register-Stop | 32 + 32 + 32 = **96 bits (12 bytes)** |

[V `ip_pim_sm.pr.c`: the four `… = op_pk_total_size_get (pkptr) + …` expressions in
`ip_pim_sm_send_hello_msg`, `ip_pim_sm_create_and_send_join_prune_msg`,
`ip_pim_sm_send_register_msg` and `ip_pim_sm_send_register_stop_msg`; `op_pk_total_size_get` of a
freshly created `ip_pim_sm` packet is 32 because the two payload fields are declared size 0]

---------------------------------------------------------------------------------------------------

## 7. ICI formats

### 7.1 `ip_rte_req_v4` — application/higher layer to IP

The multicast-relevant attributes [V `ip/ip_rte_req_v4.ic.m`, attribute names, types and defaults
read with `strings`; the file encodes them as `name@type@default@`]:

| Attribute | Type | Default | Meaning |
|---|---|---|---|
| `type` | integer | `0` | `0` multicast request, `1` RSVP, `2` VPN [V `include/ip_rte_v4.h` `IpT_Rte_App_Ici_Type`] |
| `mcast_type` | integer | `OPC_INT_UNDEF` | `0` join, `1` leave [V `include/ip_igmp_support.h` `IpT_Igmp_Host_Ptc_Type`] |
| `multicast_group_address` | integer | (none) | the group |
| `multicast_major_port` | integer | (none) | the interface index to join on |
| `multicast_minor_port` | integer | (none) | the subinterface index |
| `multicast_application_port` | integer | `-1` | the application's port, or `-1` for "any" |
| `out_intf_index` | integer | `-50` | unrelated: forces an output interface |
| `src_mac_addr` | integer | `-1` | unrelated (HSRP) |

### 7.2 `ip_rte_ind_v4` — IP to the higher layer / inside IP

The multicast-relevant members of its `rte_info_fields` structure are `intf_recvd_index`,
`minor_port_received`, `multicast_major_port`, `multicast_minor_port` and `pkt_dest_type` (set to
the MCAST value for a multicast datagram). [V `ip_rte_support.ex.c`, all five are read or written
on the multicast path] [U — I did not dump `ip_rte_ind_v4.ic.m` itself, so the complete field list
of that ICI is outside this spec; the IP spec (`spec-ip-icmp.md` §5) already covers it.]

### 7.3 There is no IGMP ICI and no PIM ICI

Both protocols talk to IP through shared memory and procedure invocation, never through an ICI of
their own. [V no `.ic.m` file under `std/ip/` mentions IGMP or PIM]

---------------------------------------------------------------------------------------------------

## 8. Shared memories and inter-process calls

### 8.1 The IP→child shared memory

One structure per `ip` module, installed as the parent-to-child memory of every multicast child
[V `include/ip_rte_v4.h` `IpT_Ptc_Memory`]:

| Field | Used by |
|---|---|
| `child_process_id` | the child writes its own process id before invoking IP |
| `child_pkptr` | the packet being handed either way |
| `ip_mcast_ptc_info` | the multicast sub-structure, below |
| `intf_index` | ICMPv6 only |

The multicast sub-structure [V `include/ip_igmp_support.h` `IpT_Mcast_Ptc_Info`]:

| Field | Meaning |
|---|---|
| `type` | `-1` an IGMP message arrived, `0` application join, `1` application leave |
| `ip_grp_addr` | the group |
| `major_port` | the interface: the one an application joins on, or the one a message arrived on / must be sent on |
| `minor_port` | the subinterface |
| `application_port` | the joining application's port |

Because there is exactly one such structure per module, **it must be read immediately on
invocation**: a second invocation overwrites it. Our implementation must keep that single-slot
semantics, because the models rely on it (e.g. `ip_igmp_rte_grp` shares the very same memory as its
grandparent's child memory and uses it to talk to IP directly). [V `ip_igmp_rte_grp.pr.c`
`ip_igmp_rte_grp_sv_init`, which takes `op_pro_parmem_access()` and separately resolves
`ip_ph = parent(parent(self))`]

### 8.2 Child → IP: sending a datagram

All three IGMP processes and PIM-SM use the same idiom [V `ip_igmp_host.pr.c`
`ip_igmp_host_ip_process_invoke` and the two analogues]:

```
op_intrpt_schedule_call (now, interface_index, callback, ip_datagram)   # a procedure interrupt
# … later, in the callback, at the same simulated time:
shared.child_pkptr       = the datagram
shared.child_process_id  = my process id
shared.mcast.major_port  = interface_index
shared.mcast.minor_port  = 0
op_pro_invoke (the IP process, NIL)
```

The indirection through `op_intrpt_schedule_call` at the *current* time matters: it lets the child
finish its own executive (and its own state transition) before IP runs, and it serialises several
sends issued in one executive. An implementation that calls IP synchronously would reorder events
relative to OPNET. [V the pattern is used at every send site in all four processes]

Note `ip_igmp_rte_grp` invokes the **grandparent** (IP), not its parent. [V
`ip_igmp_rte_grp_ip_process_invoke` uses `ip_ph`]

### 8.3 IGMP router → PIM-SM: the membership notification

`ip_igmp_rte_grp` (and `ip_igmp_rte_intf` for static groups) invokes the PIM-SM process directly
with an argument memory [V `include/ip_igmp_support.h` `IpT_Igmp_Rte_Pim_Sm_Arg_Mem`;
`ip_igmp_rte_grp.pr.c` `ip_igmp_rte_grp_notify_router`]:

| Field | Meaning |
|---|---|
| `type` | `0` = "+" a local member appeared, `1` = "−" the last local member went away |
| `grp_addr` | the group |
| `intf_num` | the interface, or the marker `-5` (`IPC_IGMP_LOCAL_GROUP_IFACE`) meaning "statically configured, not learned from a report" |

The argument memory is allocated from a pooled memory and **is leaked**: `ip_igmp_rte_grp` never
frees it after `op_pro_invoke`, and PIM-SM does not free it either. [V `ip_igmp_rte_grp.pr.c`:
`ip_igmp_rte_pim_sm_arg_mem_alloc()` then `op_pro_invoke(...)`, no matching dealloc on that path]
Also note the pool is defined with the **wrong element size** — `sizeof (IpT_Igmp_Rte_Grp_Elem)`
instead of `sizeof (IpT_Igmp_Rte_Pim_Sm_Arg_Mem)` — which in the real build happens to be large
enough only by luck. [V `ip_igmp_support.ex.c` `ip_igmp_rte_pim_sm_arg_mem_alloc`] Our
implementation must not copy either bug; see 26.4e.

---------------------------------------------------------------------------------------------------

## 9. IGMP: versions, attributes and the derived timers

### 9.1 Where the attributes live

There are two separate attribute trees:

- **Host side**: module attribute `IGMP Parameters` on the `ip_igmp_host` process model itself,
  with one generic child holding two attributes. [V `ip_igmp_host.pr.m` strings; V
  `ip_igmp_host.pr.c` reads `"ip_igmp_host.IGMP Parameters"`, takes child 0 and reads two
  attributes from it]
- **Router side**: node attribute `IGMP Parameters` under `IP Multicasting` on the `ip` module,
  with a router-wide `Timers` group, a per-interface `Interface Information` list (each row with
  its own `Timers` group, `Membership Groups` list and `Subinterface Information` list). [V
  `ip_dispatch.pr.m` strings; V `ip_igmp_support.ex.c` `ip_igmp_read_attributes`]

Plus one **simulation** attribute, `IGMP Sim Efficiency`, read by both sides. [V
`ip_igmp_host.pr.m` strings and `ip_igmp_host.pr.c` / `ip_igmp_support.ex.c` both call
`ip_igmp_sim_eff_sim_attr_get`]

### 9.2 Host attributes

| Attribute | Unit | Default | Read by |
|---|---|---|---|
| `IGMP Parameters → Robustness Variable` | — | **2** | `ip_igmp_host` |
| `IGMP Parameters → Unsolicited Report Interval` | seconds | **10** | `ip_igmp_host` |

[V `ip_igmp_host.pr.m`: `Robustness Variable` help text states the default is 2 and that IGMP is
robust to `Robustness Variable − 1` losses; `Unsolicited Report Interval` carries unit `seconds`,
default encoded as the double 10.0, help text states 10 seconds]

### 9.3 The simulation attribute `IGMP Sim Efficiency`

Symbolic `Enabled` / `Disabled`, **default `Enabled`**. [V `ip_igmp_host.pr.m` strings: the
`Simulation Efficiency → IGMP Sim Efficiency` attribute lists `Enabled` first as the default and
its help text says that when enabled, IGMP queries and unsolicited membership reports are sent only
once, and when disabled they are sent throughout the run]

This single switch changes seven behaviours. Collected here because it is the most
consequential thing in the IGMP model and it is **on by default**:

| Site | With efficiency ON (default) | With efficiency OFF |
|---|---|---|
| host: joining a group | sends exactly one unsolicited report; the repeat counter is forced to 0 and no repeat timer is started | sends one report, sets the counter to `Robustness Variable − 1` and starts the repeat timer |
| router interface: after the first startup query | sends the one startup query and starts no query timer | starts the query timer with `Startup Query Interval` |
| router interface: on becoming querier after the other-querier timeout | sends one general query, starts no query timer | starts the query timer with `Query Interval` |
| router interface: on hearing a general query from a lower address | starts no other-querier-present timer (so it stays a non-querier forever) | starts/restarts that timer with `Querier Timeout` |
| router group: first report | notifies PIM "+" but starts no group membership timer (the group never expires) | starts the group membership timer with `Group Membership Interval` |
| router group: subsequent report | does not restart the group membership timer | restarts it |
| router group: group-specific query heard from the querier | does not restart the group membership timer | restarts it with `max resp time/10 × Last Member Query Count` |
| router group: leave received | **treated as an immediate expiry**: notifies PIM "−", removes itself from the parent's list and destroys itself | runs the last-member-query procedure (section 12) |

[V `ip_igmp_host.pr.c` join path; `ip_igmp_rte_intf.pr.c` states `START`, `NON-QUERIER` exit and
`QUERY_RECVD`; `ip_igmp_rte_grp.pr.c` `INIT` exit, `REPORT_RECVD`, `GS_QUERY_RECVD` and
`MEMBERS PRESENT` exit]

### 9.4 Router timer attributes, their defaults and the two magic values

Each timer exists twice: once router-wide under `IGMP Parameters → Timers`, once per interface
under `IGMP Parameters → Interface Information → <row> → Timers` (and again per subinterface). The
per-interface value is read first; if it equals `-2` the router-wide value is used instead. [V
`ip_igmp_support.ex.c` `ip_igmp_read_attributes`, which does exactly that for every timer]

Two symbolic values are encoded as negative integers [V `include/ip_igmp_support.h`]:

- `-1` = `Auto-Calculate` (`IP_IGMP_ATTR_SET_TO_AUTO_CALC`)
- `-2` = `Same as Router-Wide Setting` (`IP_IGMP_TIMER_SET_AS_ROUTER_SETS`)

| Attribute | Unit | Router-wide default | Per-interface default | Auto-calculate rule |
|---|---|---|---|---|
| `Robustness Variable` | — | **2** | `Same as Router-Wide Setting` | — |
| `Query Interval` | seconds | **60** | `Same as Router-Wide Setting` | — |
| `Query Response Time` | seconds | **10** | `Same as Router-Wide Setting` | — |
| `Querier Timeout` | seconds | **120** | `Same as Router-Wide Setting` | `Robustness × Query Interval + Query Response Time / 2` |
| `Startup Query Interval` | seconds | `Auto-Calculate` | `Same as Router-Wide Setting` | `Query Interval / 4` |
| `Startup Query Count` | — | `Auto-Calculate` | `Same as Router-Wide Setting` | `Robustness Variable` |
| `Last Member Query Interval` | **milliseconds** | **1000** | `Same as Router-Wide Setting` | — |
| `Last Member Query Count` | — | **2** | `Same as Router-Wide Setting` | `Robustness Variable` |
| `Group Membership Interval` | seconds | `Auto-Calculate` | `Same as Router-Wide Setting` | `Robustness × Query Interval + Query Response Time` |

[V `ip_dispatch.pr.m`: names, units, symbolic values and help texts from `strings`; the numeric
defaults 2, 60, 10, 1000 and 120 read directly out of the binary attribute records
(`0x02`, `0x3c`, `0x0a`, `0x3e8`, `0x78`); the auto-calculate formulas appear both in the help text
and, independently, as code in `ip_igmp_support.ex.c`]

The binary distinguishes a *literal* default from a *labelled* one, and that is what settles
`Querier Timeout`: each attribute record ends with the default value followed by the byte length of
an optional symbolic label, or `0xffffffff` for "no label". `Querier Timeout` (router-wide, at
offset 0x94353) holds the value `0x78` followed by `0xffffffff`, i.e. a bare 120 with no label,
exactly like `Query Interval` (`0x3c`), `Query Response Time` (`0x0a`), `Last Member Query Interval`
(`0x3e8`), `Robustness Variable` (`0x02`) and -- the one this table used to get wrong --
`Last Member Query Count` (`0x02`, at 0x9483d). Only **three** of the nine timers hold the value 0
followed by the label `Auto-Calculate`: `Startup Query Interval` (0x944f0), `Startup Query Count`
(0x9462d) and `Group Membership Interval` (0x949d4). So the effective default of `Querier Timeout`
is the literal **120 s**, not the auto-calculated 125 s, and that of `Last Member Query Count` is
the literal **2**, not the robustness variable (correction 29.16). [V the three labelled and six
unlabelled records read out of `ip_dispatch.pr.m`]

One more reading rule, easy to miss: `ip_igmp_read_attributes` resolves the interface row by
matching `intf_name` against each `Interface Information` row's `Name` and then each of that row's
`Subinterface Information` rows' `Name`. **If no row matches at all, the per-interface object id
stays invalid and is reset to the router-wide `Timers` object**, so every timer — including the ones
whose per-interface default is `Same as Router-Wide Setting` — is read from the router-wide group
directly. [V `ip_igmp_support.ex.c`, the
`if (igmp_iface_timers_attr_objid == OPC_OBJID_INVALID)` reset]

With the defaults, the derived values a router actually uses are therefore:

| Derived value | Default | Formula verified in |
|---|---|---|
| Startup Query Interval | **15 s** | `ip_igmp_support.ex.c`: `(1/4) × Query Interval` |
| Startup Query Count | **2** | `ip_igmp_support.ex.c`: `= Robustness Variable` |
| Last Member Query Count | **2** | the literal default; the `Auto-Calculate` rule `= Robustness Variable` applies only when it is selected (29.16) |
| Group Membership Interval | **130 s** | `ip_igmp_support.ex.c`: `Robustness × Query Interval + Query Response Interval` |
| Other-querier-present (Querier Timeout, if Auto) | **125 s** | `ip_igmp_support.ex.c`: `Robustness × Query Interval + Query Response Interval / 2` |
| Last-member group timer (`timer*`) | **2 s** | `ip_igmp_rte_grp.pr.c`: `(Last Member Query Interval / 1000) × Last Member Query Count` |

Important arithmetic detail: `Group Membership Interval`, `Querier Timeout` and the two counts are
**integers**, computed with an integer cast after a floating-point expression; `Startup Query
Interval` is likewise stored as an integer, so `Query Interval / 4` truncates. [V
`ip_igmp_support.ex.c`: all of these are `int` fields and the auto-calculate assignments cast to
`int`]

Validation and a bug to **not** reproduce:

- If `Query Response Time > Query Interval`, the model clamps the response time down to the query
  interval and writes a configuration warning. [V `ip_igmp_support.ex.c`, the log entry and the
  assignment]
- The robustness variable is read through the *wrong* guard: the code tests
  `query_response_interval == -2` — a field that has not been read yet, i.e. uninitialised heap —
  to decide whether to fall back to the router-wide robustness value. This is a genuine
  use-of-uninitialised-value bug in the shipped model. The practical effect is that a per-interface
  robustness value of `Same as Router-Wide Setting` (`-2`) may or may not be resolved, depending on
  heap contents. [V `ip_igmp_support.ex.c`, lines reading `"Robustness Variable"`: the second read
  is guarded by `igmp_attrs_ptr->query_response_interval == IP_IGMP_TIMER_SET_AS_ROUTER_SETS`
  before `query_response_interval` is ever assigned] Our implementation resolves `-2` for the
  robustness variable the same way as for every other timer; see deviation 26.4f.

### 9.5 Static membership groups on a router

Per IGMP interface row, `Membership Groups` is a list of rows each with an `Address` (plus a
`Source Hosts` sub-list that does not affect simulation). The addresses are parsed at
initialisation; a syntactically invalid address is skipped silently. If the list is empty the
attribute structure's group list is left as a null pointer. [V `ip_igmp_support.ex.c`
`ip_igmp_read_attributes`, the `"Membership Groups"` block, including `ip_address_string_test` and
the early return with a null list]

When the interface process leaves its START state it notifies PIM-SM with a "+" for every static
group, using the interface marker `-5` instead of a real interface index. [V
`ip_igmp_rte_intf.pr.c` `ip_igmp_rte_intf_notify_pim`]

There is **no** corresponding "−": a static group is never withdrawn. [V the function has only the
`Notify_Plus` path]

---------------------------------------------------------------------------------------------------

## 10. Process `ip_igmp_host`: state table and algorithms

Seven states, one of them the only blocking state. [V `ip_igmp_host.pr.c`, the FSM block read in
full: `FSM_STATE_ENTER_*` macros for state indices 0..6]

### 10.1 State table

| # | State | Kind | Enter executive |
|---|---|---|---|
| 0 | `INIT` | forced | initialise state variables; register the protocol name `igmp` with protocol number IGMP |
| 1 | `IDLE` | **unforced** (blocks) | nothing |
| 2 | `JOIN` | forced | `join_group(shared.mcast.ip_grp_addr, shared.mcast.major_port)` |
| 3 | `QUERY` | forced | handle a membership query (10.5) |
| 4 | `TIMER` | forced | `timer_expired(op_intrpt_code())` (10.6) |
| 5 | `REPORT` | forced | handle a report from another host (10.7) |
| 6 | `LEAVE` | forced | `leave_group(shared.mcast.ip_grp_addr, shared.mcast.major_port)` |

Transitions:

| From | Condition | To | Transition executive |
|---|---|---|---|
| `INIT` | default | `IDLE` | — |
| `IDLE` | `JOIN_GROUP` | `JOIN` | — |
| `IDLE` | `LEAVE_GROUP` | `LEAVE` | — |
| `IDLE` | `QUERY_RECVD` | `QUERY` | — |
| `IDLE` | `REPORT_RECVD` | `REPORT` | — |
| `IDLE` | `DELAY_TIMER_EXPD` | `TIMER` | — |
| `JOIN`, `QUERY`, `TIMER`, `REPORT`, `LEAVE` | default | `IDLE` | — |

The condition order in the `IDLE` exit is exactly: `JOIN_GROUP`, `LEAVE_GROUP`, `QUERY_RECVD`,
`REPORT_RECVD`, `DELAY_TIMER_EXPD`. There is **no default transition out of `IDLE`**, so an
unrecognised event is a fatal error: the exit executive ends the simulation with "An invalid event
has occurred." [V `ip_igmp_host.pr.c`: `FSM_INIT_COND (JOIN_GROUP)` … no `FSM_DFLT_COND`, and the
exit executive calls `ip_igmp_host_error` when the code is invalid]

### 10.2 Event decoding (the `IDLE` exit executive)

```
code = Invalid
if invoked directly by the kernel and the interrupt is a SELF interrupt:
    code = DELAY_TIMER_EXPD
else if invoked indirectly (by the parent IP process):
    switch shared.mcast.type:
      Join_Req  (0): code = JOIN_GROUP
      Leave_Req (1): code = LEAVE_GROUP
      Other    (-1):
          igmp_msg = shared.child_pkptr."data"     # take the IGMP message out of the datagram
          destroy shared.child_pkptr               # the datagram is discarded here
          write IGMP Traffic Received (bits/sec) = total size of igmp_msg, then 0
          write IGMP Traffic Received (packets/sec) = 1, then 0
          t = type(igmp_msg); gs = (t == query && group != 0)
          if t == query : code = QUERY_RECVD
          elif t == report: code = REPORT_RECVD
          # a leave-group message received by a host leaves code = Invalid → fatal
if code == Invalid: end the simulation with an error
```

[V `ip_igmp_host.pr.c` `ip_igmp_host_get_transition_code`, read in full]

Note the asymmetry: a host that receives a **leave-group** message (which it will, since a leave is
sent to `224.0.0.2` and a router is not the only member of that group on a shared segment… in
practice hosts are not members of `224.0.0.2`, so this does not normally happen) would abort the
run. [V the switch has no leave case and no default that sets a valid code]

### 10.3 Per-group state

One record per (group, interface) the node has joined [V `ip_igmp_host.pr.c`, the
`IpT_Igmp_Host_Grp_Elem` type]:

| Field | Meaning |
|---|---|
| `ip_grp_addr`, `interface` | the key |
| `delay_timer_evh`, `delay_timer_id`, `timer_on_flag` | the one delay timer of this group |
| `unsolicit_msg_count` | how many more unsolicited reports to send |
| `report_sent_flag` | whether this node sent the last report for the group |
| `num_of_apps` | how many local applications joined |

The records live in a list-of-lists indexed by interface: one inner list per IP interface, created
at initialisation with as many inner lists as the node has interfaces. The timer id is a
process-wide counter incremented on every new group record, so each timer has a unique id, and a
timer expiry is matched by scanning all interfaces and all groups for that id. [V
`ip_igmp_host.pr.c` `ip_igmp_host_sv_init` and `ip_igmp_host_timer_expired`]

### 10.4 Join

```
join_group(G, i):
    e = find(G, i)
    if e == none:
        e = new record { G, i, num_of_apps = 1,
                         delay_timer_id = next_timer_id++,
                         unsolicit_msg_count = Robustness Variable - 1,
                         report_sent_flag = true, timer_on_flag = false }
        if not sim_efficiency:
            e.timer_on_flag = true
            schedule self at now + Unsolicited Report Interval, code = e.delay_timer_id
        else:
            e.unsolicit_msg_count = 0
        append e to the inner list of interface i                 # tail
        msg = IGMP report, max resp time = 0, group = G
        write IGMP Traffic Sent (bits/sec) = size(msg), then 0
        write IGMP Traffic Sent (packets/sec) = 1, then 0
        datagram = IP(msg) with dest = G, ttl = 1
        send it out of interface i                                # section 8.2
    else:
        e.num_of_apps += 1                                        # nothing is sent
```

[V `ip_igmp_host.pr.c` `ip_igmp_host_join_grp`, read in full]

Two numbers to note: the unsolicited report's `max resp time` is **0**, and the repeat delay is the
**full** `Unsolicited Report Interval` (10 s), not a random value in `(0, interval]` as RFC 2236
specifies. [V the call `ip_igmp_create_igmp_msg (Report, 0, G)` and the
`op_intrpt_schedule_self (now + unsolicited_report_interval, …)`]

### 10.5 Query received

```
m = igmp_msg."max resp time"        # in tenths of a second
max_resp = m / 10.0                 # seconds
if the query is group-specific:
    G = igmp_msg."group address"
    e = find(G, arrival interface)
    start_timer(e, max_resp)        # see 10.5.1 — e may be NIL, see below
else:
    for every group record on the arrival interface: start_timer(e, max_resp)
destroy igmp_msg
```

[V `ip_igmp_host.pr.c` state `QUERY` enter executive]

**A group-specific query for a group the host has not joined dereferences a null record.** The code
calls `ip_igmp_host_get_grp_elem` and passes the result straight to the timer starter without a null
check. [V state `QUERY`: `grp_elem_ptr = ip_igmp_host_get_grp_elem (...)` then
`ip_igmp_host_start_timer_for_grp (grp_elem_ptr, max_resp_time)` with no test, while the `REPORT`
state does test for null] In practice the querier only sends group-specific queries for groups it
has members for, so it rarely fires; our implementation must ignore the query instead.

#### 10.5.1 Starting the delay timer

```
start_timer(e, max_resp):
    t = max_resp - uniform(max_resp)          # i.e. uniform in (0, max_resp]
    if e.timer_on_flag:
        remaining = scheduled_time(e.delay_timer_evh) - now
        if remaining > t:
            cancel the timer; reschedule at now + t with code e.delay_timer_id
        # else: leave the running timer alone
    else:
        e.timer_on_flag = true
        schedule self at now + t with code e.delay_timer_id
```

[V `ip_igmp_host.pr.c` `ip_igmp_host_start_timer_for_grp`] The draw is written as
`max_resp − uniform(max_resp)` precisely so that the result is in `(0, max_resp]` and never 0; our
implementation must use the same expression to stay bit-identical against a shared RNG stream, and
must draw exactly one value per group per query.

### 10.6 Delay timer expiry

```
find the (interface, group) whose delay_timer_id == interrupt code
    (scan interfaces in order, groups in list order; on no match, write a low-level error log and ignore)
e.timer_on_flag = false
if e.unsolicit_msg_count > 0:
    e.unsolicit_msg_count -= 1
    if e.unsolicit_msg_count > 0:
        e.timer_on_flag = true
        schedule self at now + Unsolicited Report Interval, code = e.delay_timer_id
e.report_sent_flag = true
msg = IGMP report, max resp time = 0, group = e.group
write the two IGMP Traffic Sent statistics
send IP(msg) to e.group, ttl 1, out of e.interface
```

[V `ip_igmp_host.pr.c` `ip_igmp_host_timer_expired`, read in full]

With the default robustness 2 and efficiency off, a join therefore produces exactly **two** reports:
the immediate one and one 10 s later (`unsolicit_msg_count` goes 1 → 0 and no further timer is
started). With efficiency on, exactly **one**.

### 10.7 Report received from another host (report suppression)

```
G = igmp_msg."group address"
e = find(G, arrival interface)
if e == none: write the "no group info" low-level error log
else:
    if e.timer_on_flag: cancel the delay timer, timer_on_flag = false
    e.report_sent_flag = false
    e.unsolicit_msg_count = 0          # never send another unsolicited report for this group
destroy igmp_msg
```

[V `ip_igmp_host.pr.c` state `REPORT` and `ip_igmp_host_cancel_timer_for_grp`]

Clearing `unsolicit_msg_count` is deliberate and is the model's own simplification: once any other
host has reported, this host gives up on its unsolicited repetitions entirely. [V the function, and
its comment block explaining the two assumptions behind it]

### 10.8 Leave

```
leave_group(G, i):
    scan the inner list of interface i for the record with group G
    if not found: write the "no group info" low-level error log; return
    e.num_of_apps -= 1
    if e.num_of_apps == 0:
        remove e from the list
        if e.timer_on_flag: cancel the delay timer
        if e.report_sent_flag:
            msg = IGMP leave-group, max resp time = 0, group = G
            write the two IGMP Traffic Sent statistics
            send IP(msg) to 224.0.0.2 (all routers), ttl 1, out of e.interface
        free e
```

[V `ip_igmp_host.pr.c` `ip_igmp_host_leave_grp`]

So a leave is sent **only** if this host sent the most recent report for the group — i.e. it was
not suppressed by another host's report. The destination is `224.0.0.2`, the group is in the
message body, and the TTL is 1.

---------------------------------------------------------------------------------------------------

## 11. Process `ip_igmp_rte_intf`: state table, querier election, algorithms

Six states. [V `ip_igmp_rte_intf.pr.c`, FSM block read in full]

### 11.1 State table

| # | State | Kind | Enter executive |
|---|---|---|---|
| 0 | `INIT` | forced | initialise; read the IGMP attributes for this interface name; register the protocol `igmp` (once per simulation, guarded by a file-static flag) |
| 5 | `START` | **unforced** | nothing — waits for the start-time self interrupt |
| 1 | `QUERIER` | **unforced** | nothing |
| 2 | `NON-QUERIER` | **unforced** | nothing |
| 3 | `REPORT_RECVD` | forced | find/create the per-group child and invoke it with the report |
| 4 | `QUERY_RECVD` | forced | become a non-querier: cancel the query timer, (re)start the other-querier-present timer |

`INIT`'s **exit** executive schedules the start self interrupt: `schedule self at now + start_time,
code 0`. `start_time` is the value handed down from `ip_dispatch` (section 3). [V
`ip_igmp_rte_intf.pr.c` `INIT` exit executive]

Transitions:

| From | Condition | To | Transition executive |
|---|---|---|---|
| `INIT` | default | `START` | — |
| `START` | `START_INTERRUPT` (= the process was invoked **directly**) | `QUERIER` | — |
| `START` | default | `START` | — |
| `QUERIER` | `REPORT_RECVD` | `REPORT_RECVD` | — |
| `QUERIER` | `QUERY_FRM_RTE_WITH_LOWER_ADDR` | `QUERY_RECVD` | — |
| `QUERIER` | `QUERY_TIMER_EXPD` | `QUERIER` | `timer_expired()` |
| `QUERIER` | `LEAVE_RECVD` | `QUERIER` | `leave_received(msg)` |
| `QUERIER` | default | `QUERIER` | — |
| `NON-QUERIER` | `REPORT_RECVD` | `REPORT_RECVD` | — |
| `NON-QUERIER` | `QUERY_FRM_RTE_WITH_LOWER_ADDR` | `QUERY_RECVD` | — |
| `NON-QUERIER` | `OTHER_QUERIER_PRES_TIMER_EXPD` | `QUERIER` | — |
| `NON-QUERIER` | `GS_QUERY_RECVD` | `NON-QUERIER` | `gs_query_received(msg)` |
| `NON-QUERIER` | default | `NON-QUERIER` | — |
| `REPORT_RECVD` | `PREV_STATE_QUERIER` | `QUERIER` | — |
| `REPORT_RECVD` | `PREV_STATE_NON_QUERIER` | `NON-QUERIER` | — |
| `QUERY_RECVD` | default | `NON-QUERIER` | — |

`prev_state` is written in the exit executive of `QUERIER` (to the querier code 0) and of
`NON-QUERIER` (to 1), and `REPORT_RECVD` uses it to return to the right one. Condition order in
both main states starts with `REPORT_RECVD`. [V the two exit executives and the two trans-condition
blocks]

Three asymmetries that are deliberate and must be reproduced:

- **A leave-group message is only acted on in `QUERIER`.** In `NON-QUERIER` it falls into the
  default self-transition and is ignored (the packet having already been destroyed by the decoder).
  [V the `NON-QUERIER` condition list has no `LEAVE_RECVD`]
- **A group-specific query is only acted on in `NON-QUERIER`.** A querier that somehow receives one
  ignores it. [V the `QUERIER` condition list has no `GS_QUERY_RECVD`]
- **The query timer can only expire in `QUERIER`** and the other-querier-present timer only in
  `NON-QUERIER`; both share one event handle, because only one of them is ever running. [V the
  single `timer_evh` state variable and `ip_igmp_rte_intf_start_timer`, which clears both flags and
  then sets one]

### 11.2 Event decoding

```
code = Default (-1)
if invoked directly and the interrupt is SELF:
    if interrupt code == 0: code = QUERY_TIMER_EXPD
    if interrupt code == 1: code = OTHER_QUERIER_PRES_TIMER_EXPD
else if invoked indirectly (by IP):
    igmp_msg = shared.child_pkptr."data"
    write IGMP Traffic Received (bits/sec) = size, then 0;  (packets/sec) = 1, then 0
    fields = shared.child_pkptr."fields"
    switch type(igmp_msg):
      query, group-specific:
            if my interface address < source address of the datagram:
                 write a low-level error log ("group-specific query from a higher address")
                 destroy igmp_msg                       # ignored
            else code = GS_QUERY_RECVD
      query, general:
            if my interface address > source address:   code = QUERY_FRM_RTE_WITH_LOWER_ADDR
            destroy igmp_msg                            # always: a query carries no further state
      report:      code = REPORT_RECVD
      leave group: code = LEAVE_RECVD
      default:     code = Default
    destroy shared.child_pkptr                          # the datagram
```

[V `ip_igmp_rte_intf.pr.c` `ip_igmp_rte_intf_get_transition_code`, read in full]

The address comparison is `ip_address_compare_fast`, which is `(int)(a − b)`: the signed reading
of the 32-bit **difference**, not a comparison of the two values. [V `include/ip_addr_v4.h`] It is
a circular relation and it agrees with neither a signed nor an unsigned comparison of the values in
general: `100.0.0.1 − 200.0.0.1` is `0x9C000000`, read signed negative, so 100.0.0.1 is the lower,
where the values compared as `int32` make it the higher; `16.0.0.0 − 144.0.0.1` is `0x7FFFFFFF`,
positive, so 16.0.0.0 is the higher, where the values compared as unsigned make it the lower. The
DR election (16.3) uses the same macro, so the two elections share one relation and an
implementation must reproduce that one. Addresses far enough apart for the difference to matter
need manual addressing on one segment, so a normal scenario cannot tell the three relations apart.

### 11.3 Querier election

OPNET's election is the IGMPv2 one, with the decision taken per received general query rather than
by keeping a "current querier" variable:

- Every interface process **starts as the querier** (the `START → QUERIER` transition) and
  immediately sends a general query. [V the `START` transition table]
- On receiving a **general** query whose source address is **lower** than this interface's address,
  the process moves to `QUERY_RECVD`: it cancels the query timer if running, cancels the
  other-querier-present timer if running, and (only if efficiency is off) starts the
  other-querier-present timer with `Querier Timeout`; then it falls through to `NON-QUERIER`. [V
  `QUERY_RECVD` enter executive]
- On receiving a general query from a **higher** address, nothing happens (the code stays `Default`
  and the state self-transitions). The lower-addressed router keeps querying. [V the decoder]
- When the other-querier-present timer expires, the process sends a general query, sets the startup
  counter to 0, starts the query timer with `Query Interval` (if efficiency is off) and transitions
  to `QUERIER`. [V the `NON-QUERIER` exit executive, which does this work *before* the transition]

With `IGMP Sim Efficiency` at its default `Enabled`, the other-querier-present timer is never
started, so **a router that has once heard a lower-addressed querier remains a non-querier for the
whole run** — which is the intended "send queries once" behaviour. [V the `if (… == OPC_FALSE)`
guard in `QUERY_RECVD`]

### 11.4 Sending queries

```
send_query():
    msg = IGMP query, max resp time = Query Response Time, group = 0     # a general query
    write IGMP Traffic Sent (bits/sec) = size(msg), then 0
    write IGMP Traffic Sent (packets/sec) = 1, then 0
    send IP(msg) to 224.0.0.1 (all systems), ttl 1, out of my interface
```

[V `ip_igmp_rte_intf.pr.c` `ip_igmp_rte_intf_send_query_msg`]

**Unit bug to be aware of**: `max resp time` is a field in tenths of a second (the host divides it
by 10), but the router writes `Query Response Time` into it **in seconds**. With the default of 10
this puts 10 in the field, which the host reads back as 1.0 s. So the hosts' report spread is
`Query Response Time / 10` seconds, not `Query Response Time`. [V the call
`ip_igmp_create_igmp_msg (Query, igmp_attrs_ptr->query_response_interval, 0)` against
`max_resp_time = tmp_max_resp_time / 10.0` in `ip_igmp_host.pr.c`] The same mismatch exists on the
group-specific query path (section 12.3), where it cancels out. We reproduce OPNET; see 26.2i.

### 11.5 START state: the packet-dropping window

While in `START` (i.e. before the start time), an indirect invocation means IP handed over an IGMP
datagram. The process destroys it and, the first time only, writes a log entry naming the start
time and the interface. [V `ip_igmp_rte_intf.pr.c` `START` exit executive, guarded by
`pkt_destroyed_in_start_logged`]

On the direct (start) invocation it: sends the first general query; decrements the startup counter;
if efficiency is off, starts the query timer with `Startup Query Interval`; tags the process for
the debugger with the interface address; and notifies PIM-SM of every static membership group. [V
same executive]

### 11.6 Query timer expiry (while querier)

```
send_query()
initial_query_msg_count -= 1
if initial_query_msg_count > 0: start query timer with Startup Query Interval
else:                          start query timer with Query Interval
```

[V `ip_igmp_rte_intf.pr.c` `ip_igmp_rte_intf_timer_expired`]

`initial_query_msg_count` starts at `Startup Query Count` (default 2 via auto-calculate). Note that
the counter is decremented once in the `START` executive and once per query-timer expiry, and that
this transition executive **ignores the efficiency flag** — so with efficiency on, the query timer
was never started and this never runs. With efficiency off and the defaults, the query schedule of
a querier is: `t = start_time` (query 1, counter 2→1), `+15 s` (query 2, counter 1→0), then every
`60 s`. [V the two decrement sites and the two timer values]

### 11.7 Report, leave and group-specific query demultiplexing

The interface process keeps one list of `{ group address, child process handle }`. [V
`include/ip_igmp_support.h` `IpT_Igmp_Rte_Grp_Elem`]

```
REPORT_RECVD:
    G = igmp_msg."group address"
    e = find(G)
    if e == none:
        child = create process "ip_igmp_rte_grp" with the same parent-to-child memory as mine
        arg = { ip_address = G, interface_number = my interface, pim_sm_ph, list_ptr = my list,
                igmp_attr_ptr = my attributes, the four IGMP statistic handles }
        shared.child_pkptr = igmp_msg        # the child owns and destroys it
        invoke child with arg;  free arg
        append { G, child } to my list       # tail
    else:
        shared.child_pkptr = igmp_msg
        invoke e.child with no argument memory

leave_received(msg) / gs_query_received(msg):
    G = msg."group address"
    e = find(G)
    if e == none: write the "no group info" low-level error log      # and leak msg
    else: shared.child_pkptr = msg; invoke e.child
```

[V `ip_igmp_rte_intf.pr.c` states `REPORT_RECVD`, functions `ip_igmp_rte_intf_leave_received`,
`ip_igmp_rte_intf_gs_query_received`, `ip_igmp_rte_intf_add_grp_elem`,
`ip_igmp_rte_intf_create_invoke_child_process`]

Note the lookup is by **group address only** — the interface is implicit, because this process
serves exactly one interface. The statistic handles are shared, so the per-group children's sends
are counted on the same `IGMP Router.*` statistics.

---------------------------------------------------------------------------------------------------

## 12. Process `ip_igmp_rte_grp`: state table and algorithms

Seven states, two of them blocking. One instance per (interface, group). [V
`ip_igmp_rte_grp.pr.c`, FSM block read in full]

### 12.1 State table

| # | State | Kind | Enter executive |
|---|---|---|---|
| 0 | `INIT` | forced | read the argument memory; compute the last-member group timer value |
| 1 | `MEMBERS PRESENT` | **unforced** | nothing |
| 2 | `CHECKING MEMBERS` | **unforced** | nothing |
| 3 | `REXMT_TIMER_EXPD` | forced | restart the retransmit timer, send a group-specific query |
| 4 | `LEAVE_RECVD` | forced | restart the group timer with `timer*`, start the retransmit timer, send a group-specific query |
| 5 | `GS_QUERY_RECVD` | forced | restart the group timer from the query's max-response time |
| 6 | `REPORT_RECVD` | forced | restart the group timer, cancel the retransmit timer |

`INIT`'s **exit** executive is where the first report is actually processed: it notifies PIM-SM
with "+", starts the group membership timer with `Group Membership Interval` (unless efficiency is
on), tags the process for the debugger, and destroys the IGMP message. [V `INIT` exit executive]

Transitions:

| From | Condition | To |
|---|---|---|
| `INIT` | default | `MEMBERS PRESENT` |
| `MEMBERS PRESENT` | `REPORT_RECVD` | `REPORT_RECVD` |
| `MEMBERS PRESENT` | `LEAVE_RECVD` | `LEAVE_RECVD` |
| `MEMBERS PRESENT` | `GS_QUERY_RECVD` | `GS_QUERY_RECVD` |
| `CHECKING MEMBERS` | `REXMT_TIMER_EXPD` | `REXMT_TIMER_EXPD` |
| `CHECKING MEMBERS` | `REPORT_RECVD` | `REPORT_RECVD` |
| `REXMT_TIMER_EXPD`, `LEAVE_RECVD`, `GS_QUERY_RECVD` | default | `CHECKING MEMBERS` |
| `REPORT_RECVD` | default | `MEMBERS PRESENT` |

Neither blocking state has a default transition, so an event neither state lists is fatal: the
exit executive ends the simulation with an "invalid event" error. In particular a
**group-specific query received while in `CHECKING MEMBERS`** (i.e. a second query from the querier
while we are already querying) is fatal, and a **leave received while in `CHECKING MEMBERS`** is
fatal. [V both exit executives: they test for `Invalid` and call `ip_igmp_rte_grp_error`, and the
condition lists are as tabulated] This is a real robustness hole in the shipped model; see 26.4m.

### 12.2 Event decoding and the two "destroy myself" paths

```
code = Invalid
if invoked directly and SELF:
    interrupt code 0 -> GROUP_TIMER_EXPD        (not in any transition list!)
    interrupt code 1 -> REXMT_TIMER_EXPD
else if invoked indirectly:
    switch type(shared.child_pkptr):
      query: if group-specific: max_resp = msg."max resp time"; code = GS_QUERY_RECVD
      report: code = REPORT_RECVD
      leave:  code = LEAVE_RECVD
    destroy shared.child_pkptr
```

[V `ip_igmp_rte_grp.pr.c` `ip_igmp_rte_grp_get_transition_code`]

The group-timer expiry is handled **inside the exit executives**, not by a transition:

```
# MEMBERS PRESENT exit, after decoding:
if code == GROUP_TIMER_EXPD  or  (sim_efficiency and code == LEAVE_RECVD):
    notify PIM-SM "-"
    delete my entry from my parent's group list                  # by group address
    cancel the retransmit timer if running
    destroy myself (op_pro_destroy)

# CHECKING MEMBERS exit, after decoding:
if code == GROUP_TIMER_EXPD:
    same four steps
```

[V both exit executives and `ip_igmp_rte_grp_destroy_self`]

So with efficiency **on**, a leave-group message removes the group immediately — no last-member
query at all. With efficiency **off**, a leave starts the last-member procedure.

### 12.3 The last-member query procedure

`timer*` (the shortened group timer used after a leave) is computed once at initialisation:

```
timer_star = (Last Member Query Interval / 1000) * Last Member Query Count       # seconds
           = (1000 / 1000) * 2 = 2 s with the defaults
```

[V `ip_igmp_rte_grp.pr.c` `ip_igmp_rte_grp_sv_init`]

```
LEAVE_RECVD (reached only from MEMBERS PRESENT):
    restart the group membership timer with timer_star           # cancel + start, unconditionally
    start the retransmit timer with Last Member Query Interval / 1000
    send a group-specific query                                 # below
    -> CHECKING MEMBERS

REXMT_TIMER_EXPD (reached only from CHECKING MEMBERS):
    start the retransmit timer again with Last Member Query Interval / 1000
    send a group-specific query
    -> CHECKING MEMBERS

REPORT_RECVD:
    if not sim_efficiency: restart the group membership timer with Group Membership Interval
    if the retransmit timer is running: cancel it
    -> MEMBERS PRESENT

GS_QUERY_RECVD (reached only from MEMBERS PRESENT, i.e. only on a non-querier):
    if not sim_efficiency:
        restart the group membership timer with (max_resp / 10) * Last Member Query Count
    -> CHECKING MEMBERS
```

[V the four enter executives, read in full]

The group-specific query the group process sends:

```
msg = IGMP query, max resp time = Last Member Query Interval (i.e. 1000), group = G
write the two IGMP Traffic Sent statistics
send IP(msg) to G itself, ttl 1, out of my interface
```

[V `ip_igmp_rte_grp.pr.c` `ip_igmp_rte_grp_send_gs_query_msg`]

Here the unit confusion of 11.4 cancels out by accident: the field gets 1000 (milliseconds written
into a tenths-of-a-second field), the receiving host divides by 10 and gets 100 s as its maximum
response time, so hosts answer within a uniformly drawn delay in `(0, 100]` s — far longer than the
2 s `timer*`. **With the default attributes, a leave therefore always expires the group after 2 s
even if a member is still present**, unless that member happens to draw a delay under 2 s
(probability 2 %). And a non-querier that receives such a group-specific query restarts its group
timer to `100 × 2 = 200 s`. These are the numbers a conformant reimplementation must produce. [V
the three expressions: the constructor call, the host's `/10.0`, and
`(max_resp / 10) * last_member_query_count` in `GS_QUERY_RECVD`]

### 12.4 Notifying PIM-SM

```
notify(type):      # type = "+" (0) or "-" (1)
    arg = alloc from the pooled memory
    arg.type = type;  arg.grp_addr = G;  arg.intf_num = my interface
    invoke the PIM-SM process with arg
```

[V `ip_igmp_rte_grp.pr.c` `ip_igmp_rte_grp_notify_router`] The allocation is never freed
(section 8.3).

---------------------------------------------------------------------------------------------------

## 13. IGMP statistics and log messages

### 13.1 Statistics

| Statistic name | Registered by | Scope | Unit | Written when |
|---|---|---|---|---|
| `IGMP Host.IGMP Traffic Sent (bits/sec)` | `ip_igmp_host` | local | bits | one sample equal to the IGMP message size in bits, immediately followed by a 0 sample, on every report and leave the host sends |
| `IGMP Host.IGMP Traffic Sent (packets/sec)` | `ip_igmp_host` | local | packets | sample 1 then 0, same events |
| `IGMP Host.IGMP Traffic Received (bits/sec)` | `ip_igmp_host` | local | bits | sample = size then 0, on every IGMP message the host receives (written in the event decoder, before the type is even known) |
| `IGMP Host.IGMP Traffic Received (packets/sec)` | `ip_igmp_host` | local | packets | 1 then 0, same event |
| `IGMP Router.IGMP Traffic Sent (bits/sec)` | `ip_igmp_rte_intf` | local | bits | size then 0, on every general query the interface sends **and** on every group-specific query its group children send (the handles are shared) |
| `IGMP Router.IGMP Traffic Sent (packets/sec)` | `ip_igmp_rte_intf` | local | packets | 1 then 0, same events |
| `IGMP Router.IGMP Traffic Received (bits/sec)` | `ip_igmp_rte_intf` | local | bits | size then 0, on every IGMP message the interface receives |
| `IGMP Router.IGMP Traffic Received (packets/sec)` | `ip_igmp_rte_intf` | local | packets | 1 then 0, same event |

[V `ip_igmp_host.pr.c` `ip_igmp_host_sv_init` (four `op_stat_reg` calls, names read exactly) and
`ip_igmp_host_igmp_msgs_sent_stat_update`; `ip_igmp_rte_intf.pr.c` `ip_igmp_rte_intf_sv_init` (four
more) and the statistic writes in `ip_igmp_rte_intf_send_query_msg` and the decoder;
`ip_igmp_rte_grp.pr.c`, which takes the four handles from its argument memory]

Every statistic registration uses `OPC_STAT_INDEX_NONE` and `OPC_STAT_LOCAL`; there are **no global
IGMP statistics** and no per-interface indexing. The "write the value, then write 0 at the same
time" convention is what makes a bucket-average collector produce a rate. [V all eight call sites]

One node has exactly one `IGMP Router.*` statistic *name* but one registration **per interface
process**, so on a router with N IGMP interfaces the same local statistic name is registered N
times. [U — what OPNET's collector does with N registrations of one local statistic name in one
module is not something I verified; our results module would need a defined rule.]

### 13.2 Log messages

Log handles, created once per simulation (file-static guard) [V `ip_igmp_host.pr.c`
`ip_igmp_host_log_handles_init`, `ip_igmp_rte_intf.pr.c` `ip_igmp_rte_log_handles_init`]:

| Handle | Category | Subject | Entry name | Max entries |
|---|---|---|---|---|
| host configuration warnings | Configuration | `IGMP Host` | `Model_Configuration_Warning` | 25 |
| host internal errors | Lowlevel | `IGMP Host` | `Model_Internals_Error` | 25 |
| router configuration warnings | Configuration | `IGMP Router` | `Model_Configuration_Warning` | 25 |
| router internal errors | Lowlevel | `IGMP Router` | `Model_Internals_Error` | 25 |

Entries written (summarised in my own words; the shipped text is not reproduced):

| Situation | Handle | Content |
|---|---|---|
| a report or an application leave names a group the host has no record of | host internal | names the group address and the interface number, says the message is ignored |
| a delay timer expired but no group record carries that timer id | host internal | says the timer is ignored |
| `Query Response Time` exceeds `Query Interval` | router configuration | says the query interval value is used instead |
| a group-specific query or a leave names a group the interface has no child for | router internal | names the group address, says the message is ignored |
| a group-specific query arrives from a router with a higher address | router internal | names the source address, says the message is ignored |
| an IGMP datagram arrives on an interface before the multicast start time | written through the shared IP notification-log helper | names the start time and the interface |
| an IGMP datagram arrives on an interface without IGMP enabled | shared IP notification log | names the interface |
| an application on a multicast router tries to join or leave | shared IP notification log | names the group and the interface |
| an application join/leave names an interface that is not multicast enabled | shared IP notification log | names the interface |

[V the `op_prg_log_entry_write` call sites in the three IGMP process models, and the
`ipnl_*` helper calls in `ip_dispatch.pr.c` and `ip_igmp_rte_intf.pr.c`]

Fatal errors (they end the run) [V the `op_sim_end` call sites]:

| Situation | Process |
|---|---|
| an unrecognised event in `IDLE` | `ip_igmp_host` |
| an unrecognised event in `MEMBERS PRESENT` or `CHECKING MEMBERS` | `ip_igmp_rte_grp` |
| no argument memory was passed by the parent | `ip_igmp_rte_intf`, `ip_igmp_rte_grp` |
| the `IGMP Parameters` attribute is missing on the module | IGMP support code |
| memory for the attribute structure or a pooled element could not be allocated | IGMP support code |
| a multicast datagram or an IGMP datagram arrives with no ICI, or with no receiving interface index | `ip_dispatch` |
| a multicast/PIM packet arrives on a node that is not a multicast router | `ip_dispatch` |

ODB trace strings: the IGMP processes all gate their traces on the trace tag `igmp` (or global
tracing). [V the `LTRACE_IGMP` macro in all three models]

---------------------------------------------------------------------------------------------------

---------------------------------------------------------------------------------------------------

## 14. PIM-SM: the data model

Everything PIM-SM knows lives in the state of the single `ip_pim_sm` process. There is no
per-interface and no per-group child process: one process, five containers.

### 14.1 The five containers

| Container | Type | Contents |
|---|---|---|
| multicast route table | ordered list | route entries, **(S,G) at the head, (\*,G) at the tail** |
| neighbour list | unordered list (tail insert) | one record per PIM neighbour heard from, on any interface |
| DR array | array indexed by IP interface index | one record per PIM-SM-enabled interface, `null` for the rest |
| interface array | array indexed by IP interface index | per-interface PIM status, hello period/holdtime, statistic handles |
| merged RP list + RP hash table | list + string-keyed hash table | group-to-RP configuration and its memoised answers |

[V `ip_pim_sm.pr.c` state-variable block, read in full: `mcast_rte_table_lptr`, `nbr_lptr`,
`dr_array`, `intf_array`, `rp_lptr` + `rp_hash_table_ptr`]

The route table is **registered in the node's process registry** under the attribute name
`"multicast route table"` and the DR array under `"multicast dr list"`, both as raw pointers, so
RSVP and the observer can read them. The merged RP list and the RP hash table are registered as
`"Group to RP Table"` and `"RP Hash Table"`. [V `ip_pim_sm_sv_init`, the four `oms_pr_attr_set`
calls] Our implementation needs the same four published handles if we ever add RSVP.

### 14.2 The route entry

[V `include/ip_pim_sm_support.h` `IpT_Pim_Sm_Rte_Entry`, every field; defaults from
`ip_pim_sm_support.ex.c` `ip_pim_sm_rte_entry_alloc`]

| Field | Type | Initial value | Meaning |
|---|---|---|---|
| `src_addr` | IPv4 | invalid | the source S, **or the RP's address** for a (\*,G) entry |
| `grp_addr` | IPv4 | invalid | the group G |
| `wc_flag` | bool | false | WC bit: "this entry matches any source" |
| `rpt_flag` | bool | false | RPT bit: "this entry is on the RP tree" |
| `spt_flag` | bool | false | SPT bit: "this entry is on the source tree" |
| `in_intf` | int | `OPC_INT_UNDEF` | the RPF (incoming) interface index |
| `in_intf_addr` | IPv4 | invalid | the RPF **next-hop address** (not the local interface address) |
| `out_intf_table_lptr` | list | empty list | the oif list, section 14.3 |
| `pkt_count_lptr` | list | **null** | per-source byte counters; created lazily, only on (\*,G) entries |
| `send_register_msgs` | bool | **true** | false while a register-suppression timer runs |
| `send_reg_stop_msgs` | bool | **true** | false while a register-stop-suppression timer runs |
| `data_timeout_evhandle` | event | — | the (S,G) inactivity timer |
| `send_reg_stop_evhandle` | event | — | the register-stop rate limiter |
| `send_reg_evhandle` | event | — | the register-suppression timer |

Note `in_intf_addr` holds the **upstream neighbour's** address, which is what a Join/Prune is
addressed to; the name is misleading. [V every assignment to it: either `next_hop_addr` from
`ip_pim_sm_rpf_intf_calc`, or the source address when the source is directly attached]

Only four combinations of the three flags are legal, and the model classifies every entry into
exactly one of them [V `ip_pim_sm.pr.c` `IpT_Pim_Sm_Rte_Entry_Type` and
`ip_pim_sm_determine_entry_type`]:

| Type name used here | WC | RPT | SPT | Meaning |
|---|---|---|---|---|
| **ST** — shared tree | 1 | 1 | 0 | the (\*,G) entry; `src_addr` = RP |
| **SG-RPT** | 0 | 1 | 0 | (S,G) entry still pointing at the RP; used to carry a (S,G)RPT prune |
| **SG-SPT** | 0 | 0 | 1 | (S,G) entry on the source tree |
| **SG** | 0 | 0 | 0 | (S,G) entry created but not yet switched to the source tree |

Any other combination is a fatal error: the classifier's default arm ends the simulation. [V the
`default:` arm of the switch calls `ip_pim_sm_error`]

### 14.3 The oif (outgoing interface) entry

[V `IpT_Pim_Sm_Out_Intf_Table_Entry`; defaults from `ip_pim_sm_out_intf_table_entry_alloc`]

| Field | Type | Initial value | Meaning |
|---|---|---|---|
| `out_intf` | int | `OPC_INT_UNDEF` | the interface index, or `-5` meaning "deliver locally" (a statically configured group) |
| `local_entry` | bool | false | there are group members on this interface's own LAN (learned from IGMP) |
| `downstream_entry` | bool | false | a downstream router has joined through this interface |
| `out_intf_addr` | IPv4 | invalid | the address of the downstream router that joined |
| `hold_time` | double, seconds | **210.0** | the holdtime the downstream router asked for |
| `last_update_time` | double | now | when the last Join/Prune for this oif arrived |
| `timeout_evhandle` | event | — | the oif expiry event |

The expiry time of an oif is `last_update_time + hold_time`. [V the macro
`ip_pim_sm_expire_time_get`] The initial `210.0` is never used in practice because every creation
path passes a holdtime explicitly; it matters only if our implementation reuses the default.

**The two flags are the whole of the local-vs-downstream bookkeeping**, and they are what makes a
leave safe: an oif is only removed when *both* are clear. The oif expiry timer only runs for the
downstream case; a `local_entry` oif has `hold_time` = infinite (`0xffff`) and so never times out.
[V `ip_pim_sm_oif_table_add`: the `local_member_joined == TRUE` arm sets only `local_entry` and
schedules nothing; the `rte_plus` call site passes `IPC_PIM_INFINITE_HOLDTIME`]

### 14.4 The neighbour entry

[V `IpT_Pim_Sm_Nbr_Entry`; defaults from `ip_pim_sm_nbr_entry_alloc`]

| Field | Type | Initial value | Meaning |
|---|---|---|---|
| `nbr_ip_addr` | IPv4 | invalid | the neighbour's interface address (the source address of its Hello) |
| `intf_num` | int | `OPC_INT_UNDEF` | the interface the Hello arrived on |
| `dr_flag` | bool | false | this neighbour is the DR on that interface |
| `hold_time` | double, seconds | **105.0** | the holdtime the neighbour advertised |
| `last_update_time` | double | now | when its last Hello arrived |

Expiry is again `last_update_time + hold_time`. The default `105.0` equals 3.5 x the default hello
period of 30 s and is never used (a Hello always carries a holdtime).

**There is no per-neighbour timeout event.** Only the DR has one. Non-DR neighbours are garbage
collected lazily, during a DR election, by walking the list and dropping every entry whose expiry
time has passed. A neighbour that goes silent therefore stays in the list, indefinitely, until
something triggers an election on *its* interface. [V `ip_pim_sm_perform_dr_election`, the sweep
at the top of its loop; its comment states that removing neighbours this way is deliberate, to
avoid one timeout event per neighbour]

### 14.5 The DR entry

[V `IpT_Pim_Sm_Dr_Entry`]

| Field | Type | Meaning |
|---|---|---|
| `dr_ip_addr` | IPv4 | the DR's address on this interface |
| `i_am_dr_flag` | bool | this router is the DR |
| `nbr_entry_ptr` | pointer | the neighbour record of the DR, `null` when `i_am_dr_flag` |
| `timeout_evhandle` | event | the DR's hold-time expiry, only scheduled when the DR is a neighbour |

### 14.6 The per-interface record

[V `ip_pim_sm.pr.c` `IpT_Pim_Intf`]

| Field | Meaning |
|---|---|
| `pim_sm_status` | PIM-SM is enabled on this interface (section 16.0) |
| `hello_period` | seconds, from the `Hello Interval` attribute |
| `hello_holdtime` | seconds, from `Hello Holdtime`, or `0xffff` for infinite |
| `stat_handle_ptr` | the four per-interface multicast statistic handles plus background-traffic state |
| `hello_evhandle` | the periodic hello event for this interface |

### 14.7 The node-wide timer record

[V `IpT_Pim_Sm_Timer_Info`]

| Field | Unit | Meaning |
|---|---|---|
| `join_prune_period` | seconds | periodic Join/Prune interval |
| `join_prune_holdtime` | seconds, or `0xffff` | holdtime placed in Join/Prune messages |
| `data_timeout` | seconds, or `0xffff` | (S,G) inactivity timeout |
| `rpf_update_period` | seconds, or `0xffff` | periodic RPF re-check interval |
| `join_prune_evhandle`, `rpf_update_evhandle`, `data_rate_timer_evhandle` | — | the three node-wide self interrupts |

`0xffff` (65535) is the sentinel "infinite" used everywhere in PIM-SM — in holdtimes on the wire,
in the oif and neighbour records, and in these timer fields. A timer whose period is `0xffff` is
**not scheduled at all**; it is not scheduled 65535 s later. [V `IPC_PIM_INFINITE_HOLDTIME` in
`include/ip_pim_sm_support.h` and every `!= IPC_PIM_INFINITE_HOLDTIME` guard before an
`op_intrpt_schedule_*`]

### 14.8 Route-entry lookup — three different functions

This is the single most error-prone part of the model and an implementation must reproduce all
three.

**(a) `exact(G, A, wc)`** — "give me the entry with this group, this address and this WC bit",
ignoring the incoming interface. Because the table is ordered with (S,G) at the head and (\*,G) at
the tail, the search is one-sided: for `wc = true` it walks **from the tail** and stops at the
first non-WC entry; for `wc = false` it walks **from the head** and stops at the first WC entry.
[V `ip_pim_sm_mcast_rte_entry_get`] For a (\*,G) entry, `A` must be the RP's address, because the
RP's address is what is stored in `src_addr`.

**(b) `forward(G, S, iif)`** — "give me the entry to forward this datagram with", the one used for
data and for decapsulated Register payloads. It walks **from the head** (so (S,G) first, (\*,G)
only afterwards) and applies the RPF check:

```
for each entry e in table, head to tail:
    if e.grp_addr != G:  continue
    if e is an (S,G) entry:                       # wc_flag == false
        if e.src_addr != S: continue
        if e.in_intf == UNDEF or iif == UNDEF: return e      # "I am the RP", or caller says don't check
        if e.in_intf == iif: return e                        # RPF check passed
        if e.spt_flag:      return NOT_FOUND                 # RPF check failed on an SPT entry: DROP
        # otherwise fall through and keep looking (the (*,G) entry may still match)
    else:                                          # (*,G) entry
        if e.in_intf == UNDEF or iif == UNDEF: return e
        if e.in_intf == iif: return e
return NOT_FOUND
```

[V `ip_pim_sm_support.ex.c` `ip_pim_sm_support_mcast_rte_entry_get`, read in full]

Three things to copy exactly: an `in_intf` of `OPC_INT_UNDEF` means "this router is the RP, accept
from anywhere"; an `iif` of `OPC_INT_UNDEF` from the caller means "do not RPF-check" (RSVP uses
this); and **a failed RPF check on an SPT entry aborts the whole search and drops the packet**,
whereas a failed RPF check on a non-SPT (S,G) entry lets the (\*,G) entry be used instead.

**(c) the directly-attached test** — `ip_rte_dest_local_network(addr)`, which answers "is this
address on one of my own subnets, and on which interface". This is what decides "am I the first-hop
router for this source". [V the macro `ip_pim_sm_addr_directly_attached`]

### 14.9 Insertion order is load-bearing

`add(entry, wc)` inserts at the **tail** when `wc` is true and at the **head** when it is false.
[V `ip_pim_sm_mcast_rte_entry_add`] Three algorithms depend on it: lookup (a), lookup (b), and the
data-rate timer sweep, which walks from the tail and stops at the first non-WC entry because only
(\*,G) entries carry byte counters. An implementation that uses a hash map must keep two separate
ordered views, or re-derive the order.

---------------------------------------------------------------------------------------------------

## 15. Process `ip_pim_sm`: state table and event decoding

### 15.1 State table

Three states; one line of real work and thirteen self-loops. [V `ip_pim_sm.pr.c`, FSM block read
in full]

| # | State | Kind | Enter executive |
|---|---|---|---|
| 0 | `INIT` | forced | (empty) |
| 1 | `IDLE` | unforced (blocking) | (empty) |
| 2 | `START` | unforced (blocking) | (empty) |

| From | To | Condition | Action |
|---|---|---|---|
| `INIT` | `START` | default | `ip_pim_sm_do_init()` — section 15.2 |
| `START` | `IDLE` | the process was invoked **directly** (the start self interrupt) | — (the work is in the `START` exit executive) |
| `START` | `START` | default (any indirect invocation) | — (the packet is destroyed; see 15.3) |
| `IDLE` | `IDLE` | `RTE_PLUS` | `rte_plus()` — a local member joined (18.1) |
| `IDLE` | `IDLE` | `JOIN_PRUNE_MSG` | `join_prune_msg()` (18.4) |
| `IDLE` | `IDLE` | `DATA_PKT` | `data_pkt()` (19.1) |
| `IDLE` | `IDLE` | `REGISTER_MSG` | `register_msg()` (19.4) |
| `IDLE` | `IDLE` | `HELLO_MSG` | `hello_msg()` (16.2) |
| `IDLE` | `IDLE` | `RTE_MINUS` | `rte_minus()` (18.2) |
| `IDLE` | `IDLE` | `DATA_RATE_TIMER_EXPD` | `data_rate_timer_expired()` (19.8) |
| `IDLE` | `IDLE` | `REGISTER_STOP_MSG` | `register_stop_msg()` (19.5) |
| `IDLE` | `IDLE` | `RPF_UPDATE` | `rpf_update()` (20.2) |
| `IDLE` | `IDLE` | `DR_TIMEOUT` | `dr_timeout()` (16.4) |
| `IDLE` | `IDLE` | `SEND_JOIN_PRUNE_MSG` | `send_periodic_join_prune_msg()` (18.6) |
| `IDLE` | `IDLE` | `SEND_HELLO_MSG` | `send_hello_msg(COMPUTE_INTERFACE)` (16.1) |
| `IDLE` | `IDLE` | `FAILURE_RECOVERY` | `fail_recover()` (20.1) |

OPNET evaluates transition conditions in declaration order and takes the first true one. Here they
are mutually exclusive (one transition code per event), so order does not matter — but our FSM
table must still be a first-match table, because the IGMP processes (sections 11, 12) do have
overlapping conditions. The declared order is: `RTE_PLUS, JOIN_PRUNE_MSG, DATA_PKT, REGISTER_MSG,
HELLO_MSG, RTE_MINUS, DATA_RATE_TIMER_EXPD, REGISTER_STOP_MSG, RPF_UPDATE, DR_TIMEOUT,
SEND_JOIN_PRUNE_MSG, SEND_HELLO_MSG, FAILURE_RECOVERY`. [V the `FSM_INIT_COND`/`FSM_TEST_COND`
sequence]

The `IDLE` **exit** executive decodes the event once, into a `transition_code`, and calls
`ip_pim_sm_error`, which ends the simulation, if the code is invalid. [V the `IDLE` exit block]

### 15.2 `do_init()`

```
sv_init()                                     # section 15.4
determine_efficiency_status()                 # section 15.5
register with the failure/recovery observer for ALL failure/recovery interrupt types
register the higher-layer protocol name "pim" with protocol number IpC_Protocol_Pim
read the module attribute "IP Multicast Group-to-RP Table" (boolean)
    if set: open the OT (report) output file
schedule a DIRECT self interrupt at now + start_time, code IPC_PIM_SM_START = 2
if join_prune_holdtime != INFINITE:
    schedule self at now + start_time + join_prune_period, code IPC_PIM_SM_SEND_JOIN_PRUNE_MSG = 4
if rpf_update_period != INFINITE:
    schedule self at now + start_time + 50.0, code IPC_PIM_SM_RPF_UPDATE = 3
```

[V `ip_pim_sm_do_init`, read in full]

Two oddities worth copying: the first periodic Join/Prune is gated on the **holdtime** being
finite, not on the period; and the first RPF update is scheduled at a hard-coded constant offset of
`IPC_PIM_SM_RPF_TIMER_OFFSET = 50` seconds after the start time, not at one RPF period.
[V `#define IPC_PIM_SM_RPF_TIMER_OFFSET 50` and both schedule calls]

`start_time` comes from the argument memory the parent `ip_dispatch` passed — the same value IGMP
uses, computed once per node. [V `start_time_ptr = (double*) op_pro_argmem_access ()` in
`ip_pim_sm_sv_init`; section 3 of this document for how `ip_dispatch` computes it]

### 15.3 `START`: the packet-dropping window and the deferred RP-list merge

Between `do_init()` and the start-time self interrupt the process sits in `START`. Its exit
executive distinguishes the two ways it can be woken:

```
if invoked INDIRECTLY (by IP, or by the IGMP router process):
    arg_mem = argument memory
    if arg_mem == null:                       # it was IP, so there is a packet
        destroy the datagram in the shared memory
        if not yet logged:  write the "packet dropped in START" log entry; set the flag
    # if arg_mem != null it was IGMP: the notification is silently discarded,
    #   and the argument memory is leaked
    stay in START
else (invoked DIRECTLY — this is the start interrupt):
    if auto_rp_support and auto_rp_agent_found:   merge the auto-RP list into the RP list
    if not auto_rp_agent_found and auto_rp_list exists:  log "no mapping agent configured"
    send_hello_msg(ALL_INTERFACES)
    if bootstrap_support and bootstrap_rp_list exists:   merge the bootstrap list into the RP list
    elif not bootstrap_support and bootstrap_rp_list exists: log "no preferred BSR"
    if the end-of-simulation log callback is not yet scheduled:
        schedule ipnl_protwarn_mcast_endsim_log_write at ENDSIM; set the (file-static) flag
    schedule the group-to-RP table export if configured
    export the multicast group table if configured
    go to IDLE
```

[V the `START` exit executive, read in full]

Three implementation-relevant facts:

1. **Any datagram IP hands to PIM-SM before `start_time` is destroyed**, and exactly one log entry
   is written about it per process (a per-process flag, not a global one).
2. An IGMP join notification that arrives before `start_time` is **silently lost** and its
   argument memory leaked. Because `ip_dispatch` gives IGMP and PIM-SM the same `start_time`, and
   IGMP also sits in its own start state until then, this is normally unreachable — but it becomes
   reachable if an application joins at exactly `start_time` and the IGMP process runs first in the
   event order.
3. The auto-RP and bootstrap RP lists are **merged at start time, not at init time**, because they
   are file-static globals shared by every PIM-SM process in the image: every router must have
   published its candidacies before anyone merges. This is a simulation-wide shortcut that replaces
   the real Auto-RP and Bootstrap protocols; see section 17.

### 15.4 `sv_init()`

In order [V `ip_pim_sm_sv_init`, read in full]:

```
create the (empty) multicast route table
create the PIM-SM simulation log handles (section 20.5)
own_ph, own_process_id, parent_ph = IP's process handle
ip_ptc_mem_ptr = the parent-to-child shared memory (section 8.1)
all_pim_rte_mcast_addr = address("224.0.0.13")
data_rate_timer_flag = false
read "PIM Parameters" -> child 0 -> "SPT Threshold Configuration":
    if it has 0 rows:   source_threshold = 0.0 ; interval = 1
    else: for each row (!!): source_threshold = row."PIM-SM Source Threshold"
                             interval         = row."PIM-SM Interval"
                             if source_threshold != -1: source_threshold *= 1000   # kbps -> bps
read "Source DR Configuration" -> child 0 -> "Register Suppression Timeout"  -> register_supp_interval
read "Local RP Configuration"  -> child 0 -> "Register-Stop Suppression Timeout" -> reg_stop_supp_interval
start_time = *(double*) argument memory
discover the node's one "ip" process in the process registry (fatal if not exactly one)
    get pointer "ip route table"  -> unicast route table
    get pointer "module data"     -> IP interface table / module data
rp_info_table_lptr = the network-wide data-definition entry
                     ("IP Multicast Information", "RP Information Table")
register self in the process registry, protocol = "pim", publish "multicast route table"
intf_init()                     # section 16.0 - also sets pim_sm_status per interface
read_timer_attrs()              # section 15.6
dr_array_init()                 # section 16.0
create the neighbour list ; publish "multicast dr list"
register 8 local statistics; if not yet done in this image, register the same 8 as global
pkt_destroyed_in_start_logged = false
static_rp_list = read the static RP configuration
create the merged RP list
merge rp_info_table (the IP-configuration-object list) into it, then merge static_rp_list
read the auto-RP configuration ; read the bootstrap configuration
create the RP hash table ; publish "Group to RP Table" and "RP Hash Table"
rp_table_export_time_lptr = group_table_export_time_lptr = null
zero the 20-entry routing-convergence handle array
```

**The SPT-threshold loop is a bug not to reproduce**: it iterates over every row of
`SPT Threshold Configuration` and overwrites the same two scalars, so **only the last row takes
effect and the per-row `Group Filter ACL` is never applied**. [V the `for (index = 0; index <
num_thresholds; index++)` body assigns to the state variables `source_threshold` and `interval`
unconditionally] Our implementation should keep one threshold per router (matching the observable
behaviour with 0 or 1 rows) and document that ACL-scoped thresholds are not modelled.

The RP hash table is created with 20 buckets; it is a **memo cache**, not protocol state — see
17.4.

### 15.5 `PIM-SM Sim Efficiency`

One simulation attribute, read once per image into a file-static (so all PIM-SM processes agree).
[V `ip_pim_sm_determine_efficiency_status`, the `static int ip_pim_sm_efficiency_mode = -1` guard
and the `op_ima_sim_attr_get (OPC_IMA_TOGGLE, "PIM-SM Sim Efficiency", …)` call]

When it is enabled, the function **rewrites the configuration** rather than branching at every
site: for every interface `hello_holdtime = 0xffff`, and `join_prune_holdtime = 0xffff`,
`rpf_update_period = 0xffff`, `data_timeout = 0xffff`. It then writes a log entry saying the full
protocol dynamics will not be exercised.

The consequences follow mechanically from the `!= 0xffff` guards:

| Site | Effect when efficiency is ON |
|---|---|
| `send_hello_msg` | one Hello per interface at start time, then **no periodic Hello** |
| Hello holdtime on the wire | `0xffff`, so receivers never time the sender out and never schedule a DR timeout |
| `do_init` | **no periodic Join/Prune timer** (it is guarded on the holdtime) |
| Join/Prune holdtime on the wire | `0xffff`, so the receiver's oif entries get an infinite holdtime and never expire |
| `do_init` | **no RPF update timer** |
| `reset_data_timer` | returns immediately, so **(S,G) entries never expire from inactivity** |
| `node_recover` | restarts neither the Join/Prune nor the RPF timer |

Note what is **not** disabled: `join_prune_period` itself, the data-rate timer (gated on
`data_rate_timer_flag`, not on efficiency) and the register / register-stop suppression timers. So
**SPT switchover still happens with efficiency enabled.** [V
`ip_pim_sm_determine_efficiency_status` sets only the four fields listed; `interval` is untouched]

The attribute's default is **`Enabled`**. It *is* declared in `ip_pim_sm.pr.m`, in the attribute
group `Simulation Efficiency`, with the default label `Enabled` and a symbolic table mapping
`Enabled` → 1 and `Disabled` → 0. Its help text, in substance: enabling it collapses every
recurring message down to a single emission when the protocol starts, while disabling it lets the
timer attributes drive those messages for the whole run. [V `ip_pim_sm.pr.m` at offset 0x262: the
attribute name, the group name `Simulation Efficiency`, the default record (value 0 with the
20-byte label `Enabled`, the same labelled-default encoding `Hello Holdtime` uses) and the two
symbolic entries `Enabled` → 1, `Disabled` → 0]

So **the stock PIM-SM model sends one Hello per interface and no periodic Join/Prune at all**, and
`(S,G)` entries never expire from inactivity. Every acceptance test in section 27 that exercises
periodic behaviour must therefore set the attribute to `Disabled` explicitly, which is what that
section's preamble does.

### 15.6 `read_timer_attrs()`

```
t = "PIM Parameters" -> child 0 -> "Timers" -> child 0
join_prune_period_ms   = t."Join/Prune Interval"     (int32, milliseconds)
join_prune_holdtime_ms = t."Join/Prune Holdtime"     (int32, milliseconds, or -1 / -2)
data_timeout_ms        = t."Data Timeout"            (int32, milliseconds, or -1)

join_prune_period = join_prune_period_ms / 1000.0

data_timeout = (data_timeout_ms == -1) ? 0xffff : data_timeout_ms / 1000.0

join_prune_holdtime = (join_prune_holdtime_ms == -1) ? 0xffff
                    : (join_prune_holdtime_ms == -2) ? 3.5 * join_prune_period
                    : join_prune_holdtime_ms / 1000.0

r = own module -> "ip multicast information" -> child 0 -> "RPF Timers" -> child 0
                    -> "RPF Interval Configuration"
if r has 0 rows:  rpf_update_period = 0xffff
else:             rpf_update_period = (int) r[0]."Interval" / 1000       # integer division
```

[V `ip_pim_sm_read_timer_attrs`, read in full]

The two sentinels are `IPC_PIM_INFINITE_HOLDTIME_ATTR_VALUE = -1` ("Infinite") and
`IPC_PIM_DEFAULT_HOLDTIME_ATTR_VALUE = -2` ("3.5 x Interval"). [V `include/ip_pim_sm_support.h`]

`rpf_update_period` is computed with **integer** division (the local is an `int`), so an RPF
interval of 10500 ms becomes 10 s, and anything under 1000 ms becomes 0 — which would schedule a
zero-delay self interrupt in an unbounded loop. [V the local declaration `int rpf_update_period;`
and the expression `rpf_update_period / 1000`]

### 15.7 Event decoding (`transition_code_get`)

This is the one function an implementation must get exactly right, because it also writes the
received-traffic statistics.

```
if the process was invoked DIRECTLY (a self interrupt):
    ip_dgram_pkptr = null
    c = interrupt code
    c == 1  (DATA_RATE_TIMER)       -> Data_Rate_Timer_Expd
    c == 3  (RPF_UPDATE)            -> RPF_Update
    c == 4  (SEND_JOIN_PRUNE_MSG)   -> Send_Join_Prune_Msg
    1000 <= c < 2000                -> Dr_Timeout           , interface = c - 1000
    c >= 2000                       -> Send_Hello_Msg       , interface = c - 2000
    # note: c == 2 (START) falls through and leaves trans_code uninitialised; see below
else (invoked INDIRECTLY):
    if the interrupt code is one of the four failure/recovery codes:
        trans_code = Failure_Recovery
        observer_client_info_ptr = argument memory
    else:
        arg_mem = argument memory
        if arg_mem != null:                       # the IGMP router process called us
            type 0 -> Rte_Plus ; type 1 -> Rte_Minus
            ip_grp_addr = arg_mem.grp_addr ; ip_intf_num = arg_mem.intf_num
            free the argument memory
        else:                                     # IP called us
            ip_dgram_fdptr  = read-only pointer to the datagram's "fields"
            ip_dgram_pkptr  = the datagram
            pkt_recvd_intf  = shared_mem.mcast.major_port
            pkt_size        = the datagram's BULK size (bits)
            if fields.protocol == PIM:
                pimsm_pkptr = the nested "data" packet
                pim_type    = pimsm_pkptr."type"
                if pim_type != Register:  write the four PIM-SM-control-received statistics
                else:                     write the four Register-received statistics
                Hello -> Hello_Msg_Recvd ; Join/Prune -> Join_Prune_Msg_Recvd
                Register -> Register_Msg_Recvd ; Register-Stop -> Register_Stop_Msg_Recvd
                anything else -> Invalid
            else:
                trans_code = Data_Pkt_Recvd
                if pkt_recvd_intf == INVALID: return immediately (no statistic)
                if the interface is PIM-SM enabled:
                    write the per-interface multicast-received statistics
return trans_code
```

[V `ip_pim_sm_transition_code_get`, read in full]

Points to copy exactly:

- The **interrupt-code encoding is arithmetic, not a tag**: `1000 + interface` is a DR timeout and
  `2000 + interface` is a hello send. A node with more than 1000 IP interfaces would alias.
  [V `IPC_PIM_SM_DR_TIMEOUT_OFFSET 1000`, `IPC_PIM_SM_SEND_HELLO_MSG_OFFSET 2000`]
- The received **bits** statistic uses the datagram's *bulk* size, i.e. the payload bits only, not
  the total size. [V `op_pk_bulk_size_get (ip_dgram_pkptr)`]
- A Register message is counted in its own pair of statistics and **not** in the general PIM-SM
  control statistics.
- `trans_code` is an uninitialised local on the direct-invocation path. The `START` code (2) is
  only delivered in the `START` state, which does not call this function, so the uninitialised
  value is in practice unreachable — but initialising it to `Invalid` is the right implementation,
  and the model's own invalid check would then fire.

---------------------------------------------------------------------------------------------------

## 16. PIM-SM: hello, neighbour liveness and DR election

### 16.0 Which interfaces run PIM-SM

`intf_init()` builds the per-interface array and decides `pim_sm_status` for every IP interface:

```
if there are 0 IP interfaces: return (intf_array stays null)
allocate intf_array[num_interfaces]           # zeroed
pim_router_status   = module."PIM Parameters" -> child 0 -> "Status"            (boolean)
pim_name_table      = hash(interface name -> that interface's PIM Parameters row objid)
mcast_router_status = module."ip multicast information" -> child 0 -> "Multicast Routing"
mcast_name_table    = hash(interface name -> that interface's IP Multicasting row objid)

for each interface i:
    if mcast_router_status and pim_router_status:
        if this is a HOST node (gateway_status == false):
            status = IP Host Parameters."Multicast Mode"            # both tables bypassed
        else:
            if the interface is not in mcast_name_table:        status = false
            elif that row's "Status" is false:                   status = false
            elif the interface is not in pim_name_table:         status = false
            else:  read the row's "Mode", "Hello Interval", "Hello Holdtime"
                   hello_period   = Hello Interval / 1000
                   hello_holdtime = (==-1) ? 0xffff : (==-2) ? 3.5*period : value/1000
                   status = (Mode == Sparse or Mode == Sparse-Dense)
    else:
        status = false
    intf_array[i].pim_sm_status = status
    ip_rte_intf_mcast_enabled_set (interface i, status)          # !! writes back into IP
    allocate and register the 4 per-interface multicast statistics;
        rename each one with " on <interface name>" appended
if background utilisation is on: schedule the end-of-simulation statistic flush
```

[V `ip_pim_sm_intf_init`, `ip_pim_sm_routing_iface_enabled`, `ip_pim_sm_mcast_iface_enabled`, all
read in full]

Four things matter here:

1. **PIM-SM sets the IP interface's multicast-enabled bit**, overwriting whatever `ip_dispatch`
   put there. An interface that is multicast-enabled in `IP Multicasting` but whose PIM mode is
   `Dense` or `Disabled` ends up with the IP multicast flag **cleared**, so the IP forwarding core
   refuses to send multicast out of it (section 5.1). [V the
   `ip_rte_intf_mcast_enabled_set (intf_info_ptr, (Boolean) pim_status)` call]
2. The hello period and holdtime are written **only on the path that reaches the `Mode` lookup**,
   i.e. only for a gateway node whose interface appears in both tables. Everywhere else they keep
   whatever `op_prg_mem_alloc` left in `intf_array`. When either table lacks the interface the
   status is also false, so nothing reads them — but **on a host node the status can be true while
   the period was never written**, and that combination is reachable: `ip_node_is_mcast_router`
   tests only the `Multicast Routing` attribute and not `gateway_status`, so a non-gateway node
   with `Multicast Routing` Enabled does get an `ip_pim_sm` child, and both
   `ip_pim_sm_mcast_iface_enabled` and `ip_pim_sm_routing_iface_enabled` short-circuit on
   `gateway_status == OPC_FALSE` and return `IP Host Parameters → Multicast Mode` before reading any
   row. With `Multicast Mode` Enabled on such a node, `send_hello_msg` sends a Hello on every
   interface and then reschedules itself at `now + hello_period`; if that memory happened to be
   zero the result is a zero-delay self-interrupt loop, and `hello_holdtime` of 0 does not equal
   `0xffff` so the reschedule is not skipped. **Our implementation initialises both fields from the
   router-level defaults (30 s and 105 s) and refuses a hello period of 0**, and treats the
   host-node case as "PIM-SM is not configured here" rather than as an enabled interface; see
   deviation 26.4o. [V `ip_pim_sm_intf_init` (`op_prg_mem_alloc` with no explicit zeroing and no
   assignment on the host path), `ip_pim_sm_routing_iface_enabled` and
   `ip_pim_sm_mcast_iface_enabled` (the `gateway_status == OPC_FALSE` early returns),
   `ip_pim_sm_send_hello_msg` (the unconditional reschedule guarded only on the holdtime), and
   `include/ip_rte_support.h` `ip_node_is_mcast_router`]
3. `Sparse-Dense` is treated exactly like `Sparse`; `Dense` is treated as disabled.
4. On a host node PIM-SM status follows the single `IP Host Parameters -> Multicast Mode` flag for
   every interface.

`dr_array_init()` then allocates the DR array and, for every interface with
`pim_sm_status == true`, creates a DR entry with `dr_ip_addr` = that interface's own address and
`i_am_dr_flag = true`. Interfaces without PIM-SM get a null slot. **Every lookup of the DR array
checks for null and ends the simulation if it is null** (log entry "no DR information found" plus
`ip_pim_sm_error`), so an implementation must keep the array and the status flag in step.
[V `ip_pim_sm_dr_array_init`; the five `dr_entry_ptr == OPC_NIL` sites]

### 16.1 Sending Hello

```
send_hello_msg(arg):
    if arg == ALL_INTERFACES (-1):     first = 0 ; last = num_interfaces - 1
    elif arg == COMPUTE_INTERFACE (-2):
        i = interrupt code - 2000 ;    first = last = i
    else:                              # a specific physical interface (link recovery)
        first = arg ; last = arg + num_subinterfaces(arg)
    for i in first..last:
        if intf_array[i].pim_sm_status and interface i is not a loopback:
            body = { option_type = 1, option_len = 2, option_value = intf_array[i].hello_holdtime }
            pk = new ip_pim_sm ; pk.type = 0 (Hello) ; pk.message = { Hello, body }
            size = 32 + 16 + 16 + 32 = 96 bits
            send_pkt (pk, size, ttl = 1, dest = 224.0.0.13, out_intf = i, tos = 0,
                      register_message = false)
            if intf_array[i].hello_holdtime != 0xffff:
                schedule self at now + hello_period, code 2000 + i
```

[V `ip_pim_sm_send_hello_msg`, read in full]

The option is the RFC 2362 Holdtime option: type 1, length 2 bytes. It is the **only** option ever
sent — no generation ID, no DR priority, no LAN prune delay. The `option_value` is a `double`
carrying seconds, and the receiver reads it into an `int`. [V the three assignments and
`nbr_holdtime = hello_msg_ds_ptr->option_value;` in `hello_msg()`]

The 96-bit size is `header(32) + 16 + 16 + 32`. The three addends are not commented in the source;
they correspond to a 16-bit option type, a 16-bit option length and a 32-bit option value, which
is 2 bytes more than RFC 2362's 16-bit holdtime value. Our implementation should use 96 bits to
match. [U — the intent of the three addends is my reading; the arithmetic is verified.]

Loopback interfaces are skipped even when PIM-SM is enabled on them. [V the
`ip_rte_intf_is_loopback (…) == OPC_FALSE` guard]

### 16.2 Receiving Hello

```
hello_msg():
    if not intf_array[pkt_recvd_intf].pim_sm_status:
        log "hello on unsupported PIM interface"; discard the PIM packet and the datagram; return
    nbr = source address of the datagram
    dr  = dr_array[pkt_recvd_intf]        # fatal if null
    holdtime = (int) message.option_value
    e = neighbour list entry with address nbr      # searched by address ONLY, not (address, intf)
    if e exists:
        e.last_update_time = now
        e.hold_time        = holdtime
        if e.dr_flag:
            cancel dr.timeout_evhandle (if pending)
            if holdtime != 0xffff:
                dr.timeout_evhandle = schedule self at e.last_update_time + e.hold_time,
                                               code 1000 + pkt_recvd_intf
        # NOTE: no DR election is run on a refresh
    else:
        e = new neighbour entry { nbr, intf_num = pkt_recvd_intf, last_update_time = now,
                                  hold_time = holdtime }
        append e to the neighbour list
        perform_dr_election (pkt_recvd_intf, dr_timed_out = false)
    destroy the PIM packet and the datagram
```

[V `ip_pim_sm_hello_msg`, read in full]

Three behaviours to copy:

- The neighbour lookup is **by address only**. A neighbour that moves to another interface keeps
  its original `intf_num` for ever, because the refresh path never updates it. [V
  `ip_pim_sm_nbr_entry_get (nbr_lptr, nbr_ip_addr)` compares only the address]
- A **refresh** never re-runs the election; only a **new** neighbour does. So after a DR times out
  and the role moves, the old DR cannot take the role back merely by resuming Hellos; it has to be
  re-learned as a new neighbour, which only happens after it is swept out of the list.
- The DR's timeout is rescheduled on every Hello from the DR, at the absolute time
  `last_update_time + hold_time`.

### 16.3 DR election

```
perform_dr_election (intf, dr_timed_out):
    dr = dr_array[intf]                      # fatal if null
    if dr_timed_out:
        dr_address = my own address on interface intf
        dr_nbr     = null
        changed    = true                    # a timeout ALWAYS changes the DR
    else:
        dr_address = dr.dr_ip_addr
        dr_nbr     = dr.nbr_entry_ptr
        changed    = false
    now_eps = now + 1e-9                     # 1 ns of tolerance, deliberate
    pos = 0
    for each of the (snapshot) number of neighbours:
        e = neighbour at position pos
        if e.hold_time != 0xffff and e.last_update_time + e.hold_time <= now_eps:
            remove e from the list; free it; continue          # lazy expiry; no event was pending
        pos += 1
        if e.intf_num != intf:  continue
        if e.nbr_ip_addr > dr_address:                          # numeric IPv4 comparison
            dr_address = e.nbr_ip_addr
            dr_nbr     = e
            changed    = true
            if not dr.i_am_dr_flag:  dr.nbr_entry_ptr.dr_flag = false
    if changed:
        dr.nbr_entry_ptr = dr_nbr
        dr.dr_ip_addr    = dr_address
        if dr_nbr == null:
            dr.i_am_dr_flag = true
        else:
            dr.i_am_dr_flag = false
            dr_nbr.dr_flag  = true
            if dr_nbr.hold_time != 0xffff:
                dr.timeout_evhandle = schedule self at dr_nbr.last_update_time + dr_nbr.hold_time,
                                               code 1000 + intf
```

[V `ip_pim_sm_perform_dr_election`, read in full]

- **The tie-break is "highest IP address wins", full stop** -- where "highest" is
  `ip_address_compare_fast`, the signed reading of the address difference that the IGMP querier
  election uses as well (11.2), and not a numeric comparison of the two addresses. The RP
  tie-breaks (17.4) and the candidate-BSR election (17.3) are *not* this relation: they go through
  the library functions `ip_address_ptr_compare` and `ip_address_compare`. The GUI offers a per-interface PIM
  `Priority` attribute for DR election and it carries the "does not affect simulation behavior"
  marker; the code never reads it. [V `ip_dispatch.pr.m` strings for `Priority` under PIM
  Parameters -> Interface Information; V the only `"Priority"` reads in `ip_pim_sm.pr.c` are the
  bootstrap candidate-RP and candidate-BSR priorities]
- The 1 ns slack in the expiry comparison is deliberate: the source comment explains it as
  tolerance so that the timeout arithmetic need not be exact. Our int64-picosecond clock does not
  need it, but reproducing OPNET's numbers does: a neighbour whose expiry is exactly `now` **is**
  expired here.
- This neighbour sweep is where **all** non-DR neighbour expiry happens. There is no other sweep.
- The old DR's `dr_flag` is cleared using `dr.nbr_entry_ptr`, which still holds the value from
  before the loop. With three or more neighbours on one interface, if the best changes twice in one
  sweep, this clears the flag on the wrong record. [V the
  `dr_entry_ptr->nbr_entry_ptr->dr_flag = OPC_FALSE;` line sits inside the loop while
  `dr_entry_ptr->nbr_entry_ptr` is only written after it] Our implementation should clear the flag
  on the record actually being displaced; see deviation 26.4d.

### 16.4 DR timeout

```
dr_timeout():
    intf = interrupt code - 1000
    perform_dr_election (intf, dr_timed_out = true)
```

[V `ip_pim_sm_dr_timeout`] A DR timeout first makes this router the DR again and then lets the
surviving neighbours (after the expiry sweep) take the role back if any of them has a higher
address. The timed-out neighbour itself is removed by the sweep, because its expiry time is now.

### 16.5 What the DR flag controls

`i_am_dr_flag` is tested in exactly four places [V the four `i_am_dr_flag` comparison sites]:

| Site | Effect when this router is **not** the DR |
|---|---|
| `rte_plus` (a local member joined) | the join notification is ignored entirely |
| `rte_minus` (the last local member left) | the leave notification is ignored entirely |
| `data_pkt`, source directly attached | the datagram is discarded, reason `"Router is not the DR"` |
| `register_stop_msg` | the Register-Stop is ignored |

Not gated on the DR flag: sending Hellos, processing Join/Prune, forwarding data for a
non-attached source, and sending Register messages (which is only reached through the DR-gated
`data_pkt` path anyway).

---------------------------------------------------------------------------------------------------

## 17. PIM-SM: RP discovery and the group-to-RP mapping

### 17.1 There is no RP discovery protocol

No Bootstrap message and no Candidate-RP-Advertisement message is ever created, sent or parsed.
The message types exist in the enumeration (section 6.3) and nowhere else. Auto-RP's
RP-announce/RP-discovery messages do not exist even as enumeration values. [V grep of
`ip_pim_sm.pr.c` and `ip_pim_sm_support.ex.c` for `Bootstrap_Msg` and `C_RP_Adv_Msg`: the only
occurrences are the two `enum` lines in `include/ip_pim_sm_support.h`]

Instead, every router **reads every other router's RP configuration out of the shared simulation
image**, through two file-static global lists:

```
List*   auto_rp_lptr        = null      /* every auto-RP candidate RP in the whole network   */
List*   bootstrap_rp_lptr   = null      /* every bootstrap candidate RP in the whole network */
Boolean auto_rp_agent_found = false     /* some router is an auto-RP mapping agent           */
Boolean bootstrap_support   = false     /* some router is a candidate BSR                    */
```

[V `ip_pim_sm.pr.c`, the four non-static globals at file scope; note the typo `boostrap_support`
in the real source]

Every PIM-SM process appends its own candidacies to those two lists during its own `sv_init`, and
then, when its start-time interrupt fires, merges the whole list into its own RP list (section
15.3). Because `sv_init` runs for all processes before any start-time interrupt fires, each router
ends up with the union of everybody's candidate-RP configuration.

This is **not** a protocol, so there is no BSR election timing, no RP-set refresh, no RP timeout,
and no way for RP information to change during a run. An implementation can reproduce it exactly
by doing a network-wide configuration pass before the first event.

### 17.2 The four sources of a group-to-RP entry

An entry is an `IpT_Pim_Sm_Rp_Info` record [V `include/ip_pim_sm_support.h`]:

| Field | Meaning |
|---|---|
| `grp_addr` | the group prefix address, or `invalid` when an ACL is used instead |
| `mask` | the prefix **length** (0..32), not a mask |
| `acl_list_ptr` | the group filter ACL, or null |
| `rp_addr` | the RP's address |
| `rp_source_proto` | `Static`, `Auto_RP`, `Bootstrap`, `Conf_Object` or `Invalid` |
| `overwrite` | static entries only: this static entry beats a dynamic one |
| `priority` | bootstrap entries only |

| Source | Where it is read | `rp_source_proto` |
|---|---|---|
| the network-wide IP configuration object | the data-definition entry `("IP Multicast Information", "RP Information Table")` | whatever the producer set |
| `PIM Parameters → Static RP Configuration` on this router | `ip_pim_static_rp_read()` | `Static` |
| `PIM Parameters → Auto-RP Configuration → Candidate RP Configuration` on **every** router | `ip_pim_sm_auto_rp_read()` | `Auto_RP` |
| `PIM Parameters → Bootstrap Configuration → Candidate RP Configuration` on **every** router | `ip_pim_sm_bootstrap_rp_read()` | `Bootstrap` |

[V the four call sites in `ip_pim_sm_sv_init` and the three reader functions, read in full]

**Nothing in the extracted standard model library ever writes the "RP Information Table"
data-definition entry.** A grep of the whole of `~/opnet_std/std/` finds the name only at the
single read site in `ip_pim_sm.pr.c`, so in a stock scenario that list is null and the
`Conf_Object` source never appears. [V `grep -rl 'RP Information Table' ~/opnet_std/std/` returns
exactly one file] [U — the extraction may be missing the node model that fills it; treat the
`Conf_Object` source as "accept entries if present, source ranks like Static".]

### 17.3 Reading the configuration

**Static RP** (`ip_pim_static_rp_read`):

```
rows = "PIM Parameters" -> child 0 -> "Static RP Configuration"
if rows == 0: return null
for each row:
    addr_str = row."Address"
    if addr_str is not a syntactically valid IPv4 address:
        log "invalid static RP address"; continue
    rp_addr  = address(addr_str)
    override = row."Override"                                     # boolean
    gf = row."Group Filter Configuration" -> child 0
    acl_name = gf."Group Filter ACL"
    if acl_name == "Not Configured":
        groups = gf."Groups"
        if groups has 0 rows:
            emit one entry { grp = "224.0.0.0/4", acl = null, rp_addr, overwrite = override,
                             source = Static, priority = 0 }
        else:
            for each group row: emit one entry with grp = row."Destination Address/Mask"
    else:
        acl = lookup acl_name in the node's standard ACL table
        if acl == null: log "invalid static group ACL"; continue
        emit one entry { grp = invalid, acl, rp_addr, overwrite = override, source = Static }
```

[V `ip_pim_static_rp_read`, read in full]

**Candidate RP** (`ip_pim_sm_candidate_rp_read`, shared by auto-RP and bootstrap):

```
for each row of the candidate-RP compound:
    if not row."Status":  continue
    s = row."Address/Interface"
    if s is a valid IPv4 address:  rp_address = address(s)
    else:
        if s names one of my own interfaces:  rp_address = that interface's IPv4 address
        else: log "invalid candidate RP address"; continue
    if bootstrap:  priority = row."Priority"       else priority = 0
    (then the same Group Filter Configuration handling as above, with
     overwrite = false and source = Auto_RP or Bootstrap)
```

[V `ip_pim_sm_candidate_rp_read`, read in full] Note the `Hello Interval` and `Hold Time`
attributes inside a candidate-RP row are never read and carry the "does not affect simulation
behavior" marker. [V `ip_dispatch.pr.m` strings]

**Auto-RP** (`ip_pim_sm_auto_rp_read`):

```
a = "PIM Parameters" -> child 0 -> "Auto-RP Configuration" -> child 0
if a."Map Configuration" -> child 0 -> "Status":   auto_rp_agent_found = true   # GLOBAL
if this node's Vendor attribute is exactly "Cisco Systems":
    auto_rp_support = true                                 # Cisco routers always listen
else:
    auto_rp_support = a."Discover"
cand = a."Candidate RP Configuration"
if cand has rows and the global auto_rp_lptr is null:  create it
candidate_rp_read (cand, auto_rp_lptr, rows, is_bootstrap = false)
```

[V `ip_pim_sm_auto_rp_read`, read in full, including the `strcmp (vendor_name, "Cisco Systems")`
special case]

**Bootstrap** (`ip_pim_sm_bootstrap_rp_read`):

```
b = "PIM Parameters" -> child 0 -> "Bootstrap Configuration" -> child 0
cand = b."Candidate RP Configuration"
if cand has rows and the global bootstrap_rp_lptr is null:  create it
candidate_rp_read (cand, bootstrap_rp_lptr, rows, is_bootstrap = true)
bsr = b."Candidate BSR Configuration" -> child 0
priority  = bsr."Priority"
hash_mask = bsr."Hash Mask Length"        # read into a LOCAL and then DISCARDED
addr_str  = bsr."Local Interface"
if priority == 0 and addr_str == "Not Configured":  return      # not a BSR candidate
bootstrap_support = true                                        # GLOBAL
if addr_str is "Auto Assign" or "Not Configured" or not a valid address:
    my_bsr_addr = the highest interface address on this node
else:
    my_bsr_addr = address(addr_str)
preferred_bsr_find (priority, my_bsr_addr)
```

[V `ip_pim_sm_bootstrap_rp_read`, read in full]

`preferred_bsr_find` keeps two **file-static** values across all processes
(`best_priority`, `highest_cand_bsr_address`) and returns true when the caller is at least as good
as the best seen so far:

```
if (my_priority > best_priority) or
   (my_priority == best_priority and compare(highest_cand_bsr_address, my_ip_address) != 1):
       best_priority = my_priority
       highest_cand_bsr_address = my_ip_address
       return true
return false
```

[V `ip_pim_sm_preferred_bsr_find`] Its return value is **discarded** at the only call site, and
the state variable `i_am_selected_bsr` is never assigned anywhere in the model. [V grep: the only
occurrences of `i_am_selected_bsr` are its declaration, its `#define`, its `#undef` and the
debugger-symbol table] So **the BSR election has no effect at all**; its only observable effect is
setting the global `bootstrap_support`, which gates whether the bootstrap candidate list gets
merged.

Likewise `bsr_hash_mask_length` is **never assigned** — the value read from `Hash Mask Length` goes
into a local that is dropped — yet it is passed as the `hash_mask` argument to every
group-to-RP lookup. OPNET zeroes process state variables at allocation, so the effective value is
**0**. [V grep: `bsr_hash_mask_length` appears only as a declaration and as an argument at 14 call
sites, never on the left of an assignment] [U — that OPNET zeroes state variables is my
assumption; what is verified is that nothing in the model assigns it.]

### 17.4 Selecting the RP for a group

`rp_addr_get (hash_table, rp_list, G, hash_mask)`:

```
key = the dotted-quad string of G
if hash_table has key:  return the cached RP address        # memo, see below
best_group = best_mask = best_rp = invalid
best_source = Invalid ; best_priority = 0 ; overwrite = false
for each entry e in rp_list, in list order:
    changed = false
    if e.grp_addr is a real address:
        mask = mask_from_prefix_length (e.mask)
        if (e.grp_addr & mask) != (G & mask):  goto next entry
    else:
        if the ACL e.acl_list_ptr does not permit G:  goto next entry
        (the ACL yields an address and a mask, used in place of e.grp_addr/mask below)
    if best_source == Invalid:
        best_group, best_mask, best_rp = this entry ; changed = true ; overwrite = e.overwrite
    elif best_source == Static and e.source == Static:
        changed = two_static_compare(...)
    elif best_source == Static and e.source in {Auto_RP, Bootstrap}:
        changed = static_dynamic_compare(...)
    elif best_source == Auto_RP and e.source == Auto_RP:
        two_auto_compare(...)                      # !! return value ignored
    elif best_source == Auto_RP and e.source == Bootstrap:
        auto_bootstrap_compare()                   # ACL branch only; always false: auto-RP wins
    elif best_source == Bootstrap and e.source == Bootstrap:
        changed = two_bootstrap_compare(...)
    if changed:  best_source = e.source ; overwrite = e.overwrite
                 (ACL branch only: best_priority = e.priority)
insert key -> best_rp into the hash table
return best_rp                                      # may be invalid
```

[V `ip_pim_sm_support.ex.c` `ip_pim_sm_rp_addr_get`, read in full]

Two structural details the pseudocode above flattens. First, the function really has **two** copies
of the comparison chain — one for an entry that names a group prefix and one for an entry that names
an ACL — and they are not identical: the prefix branch has no `Auto_RP` vs `Bootstrap` arm at all,
while the ACL branch does. Since that arm is a hard `return false`, the two behave the same, but an
implementation that refactors them into one chain is making a (safe) change. Second, the
`best_priority = e.priority` assignment exists only in the ACL branch, so a *prefix*-named bootstrap
entry never updates the running best priority — which, combined with the two defects below, means
the bootstrap priority tie-break only ever works for ACL-named entries.

A reading trap for anyone checking these functions against the source: `ip_address_ptr_compare (a, b)`
returns **0 when equal, 1 when `*a < *b` and −1 when `*a > *b`** — the opposite sign convention from
`strcmp`. That is why `compare (best_mask, current_mask) == 1` means "the current entry's prefix is
longer" and `compare (best_rp, current_rp) == 1` means "the current RP's address is higher". The
rules in the table below are what the code computes; the expressions only look inverted.
[V `ip/ip_addr_v4.ex.c` `ip_address_ptr_compare`]

The four comparison rules [V the four functions in `ip_pim_sm_support.ex.c`]:

| Pair | Rule |
|---|---|
| static vs static | longer prefix wins; on a tie, **higher RP address** wins; a still-invalid best is always replaced |
| static vs dynamic (auto-RP or bootstrap) | the dynamic entry wins **unless** the static entry's `Override` flag is set; when the dynamic entry wins, the overwrite flag is reset to false |
| auto-RP vs auto-RP | higher RP address wins |
| auto-RP vs bootstrap | auto-RP always wins (the function is a hard `return false`) |
| bootstrap vs bootstrap | longer prefix; then **higher** priority; then the PIM hash function; (see below) |

Three defects in this code that an implementation should **not** copy:

1. `two_auto_compare`'s return value is ignored at both call sites, so when one auto-RP entry
   displaces another the `best_source` and `overwrite` bookkeeping is not updated. The best RP
   address itself *is* updated (the function writes through the out pointers), so the selected RP
   is still correct; only the subsequent source-based comparisons misbehave.
   [V the two `ip_pim_sm_two_auto_rps_compare (…);` statements with no assignment]
2. `two_bootstrap_compare` is **called with its last two arguments swapped**: the prototype is
   `(…, int* best_priority_ptr, int hash_mask, IpT_Address grp_addr)` and both call sites pass
   `(…, &best_priority, grp_addr, hash_mask)`. So the group address is used as the hash mask and
   vice versa. [V `include/ip_pim_sm_support.h` declaration, the definition in
   `ip_pim_sm_support.ex.c`, and both call sites in `ip_pim_sm_rp_addr_get`]
3. Inside `two_bootstrap_compare` the two hash values are computed from **the same** RP address
   (`*best_rp_addr_ptr` in both expressions, where the second should use `current_rp_addr`), so
   `current_hash_value == best_hash_value` always and the hash tie-break never fires.
   [V the two assignments to `best_hash_value` and `current_hash_value` are textually identical]

The hash function itself, as written, is:

```
h(G, M, R) = ((1103515245 * ((1103515245 * (G & M) + 12345) XOR R) + 12345)) mod 2^31
```

The result is stored in a `double` and reduced with `x - floor(x / 2^31) * 2^31`, but the
expression itself is evaluated in **`unsigned int`**: the group address, the hash mask and the RP
address are all `IpT_Address`, which is `unsigned int`, and `^` forces integral operands, so every
product and every addition wraps mod 2^32 and only the final value is reduced mod 2^31. [V the two
expressions in `ip_pim_sm_two_bootstrap_compare`, `double best_hash_value, current_hash_value` in
the same function, and `typedef unsigned int IpT_Address` in `ip_addr_v4.h`] This is the
RFC 2362 / draft-ietf-pim-sm-v2-new hash; 64-bit integers reproduce it exactly, because the widest
product is below 2^62.

The modulus applied to the **inner** product is immaterial, which is worth stating because it
looks as though it cannot be: the inner value reaches the result only through
`A * mixed + C (mod 2^31)`, and reducing the inner by any multiple of 2^31 moves `mixed` by a
multiple of 2^31, which `A *` turns into a multiple of 2^31 that the final reduction removes.
Reducing the inner product mod 2^31, mod 2^32 or not at all therefore gives the same hash.

Our implementation should implement the *intended* rules (longest prefix, then priority, then
hash, then highest address) and must document the deviation; see 26.5.

### 17.5 The memo cache changes observable behaviour

The per-group answer is cached in a string-keyed hash table **on first use and never invalidated**.
Because the RP list is immutable after start time, the cache cannot go stale — but the cache is
also populated when the answer is `invalid`, i.e. "no RP for this group". [V `ip_pim_sm_rp_addr_get`
inserts `best_rp_addr` unconditionally, before returning, including when it is `IPC_ADDR_INVALID`]
A group with no RP therefore produces exactly **one** full list scan and one "RP unknown" log entry
per router per group, and every later lookup for that group is a cache hit that still returns
`invalid`.

An implementation can simply compute the mapping eagerly for each group it sees; it must keep the
"one log entry per (router, group)" property, because section 20.5 counts those entries.

### 17.6 What a missing RP does

Every caller of `rp_addr_get` checks for `invalid`. The reactions differ and must be copied
individually:

| Caller | Reaction to "no RP" |
|---|---|
| `rte_plus` (local join) | log "RP unknown", **return** — the join is dropped |
| `rte_minus` (local leave) | log "RP unknown", **return** |
| `data_pkt`, source attached | log "RP unknown", discard the datagram with reason `"No Rendezvous Point for Multicast Destination"` |
| `data_pkt`, source not attached, SPT-bit path | log, discard with the same reason |
| `join_prune_msg` | log "RP unknown" and **carry on with an invalid RP address** (so the (\*,G) lookup fails and a (S,G) entry is created with no parent) |
| `mcast_pkt_forward` | log, discard the datagram |
| `determine_join_prune_parameters` | log, return "do not send" |
| `data_timeout`, `clear_spt_bit`, `rpf_update`, `compare_with_wc…` | silently skip the (\*,G)-related bookkeeping |

[V the `rp_ip_addr == IPC_ADDR_INVALID` test at all 14 call sites]

---------------------------------------------------------------------------------------------------

## 18. PIM-SM: join/prune processing, (\*,G) and (S,G) state

### 18.1 A local member joined — `rte_plus()`

Called when the IGMP router side reports "+" for (group G, interface I). `I` may be the marker
`-5` (`IPC_IGMP_LOCAL_GROUP_IFACE`), meaning "a statically configured membership, not learned from
a report".

```
rte_plus():
    G = ip_grp_addr ; I = ip_intf_num
    if I != -5 and not intf_array[I].pim_sm_status:
        log "IGMP notification refused: PIM-SM is not enabled here"; return
    if I != -5:
        dr = dr_array[I]                            # fatal if null
    if I == -5 or dr.i_am_dr_flag:
        RP = rp_addr_get(G)
        if RP invalid: log "RP unknown"; return
        st = exact(G, RP, wc = true)
        send_jp = false
        if st == null:
            st = new ST entry { src_addr = RP, grp_addr = G, wc = 1, rpt = 1, spt = 0 }
            add st at the TAIL of the route table
            send_jp = true
        if st.in_intf_addr != intf_addr:                       # see the bug note
            oif_table_add (st, I, intf_addr, hold_time = 0xffff, local_member_joined = true)
        all_spt_entries_oif_add (st, I, intf_addr, 0xffff, local_member_joined = true,
                                 prune_src_list = null)
    if send_jp:
        send_join_prune_msg (st, set_iif_info = true)
```

[V `ip_pim_sm_rte_plus`, read in full]

**`intf_addr` is read uninitialised.** The local `IpT_Address intf_addr;` is only assigned inside
the `dr == null` error branch, which ends the simulation; on the normal path it is used both in the
`!=` test and as the `out_intf_addr` of the new oif entry. [V the declaration
`IpT_Address rp_ip_addr, intf_addr;` and the single assignment
`intf_addr = intf_ptr->addr_range_ptr->address;` inside the fatal-error block] Practical effect:
the oif entry's `out_intf_addr` is garbage for locally joined interfaces, and the "don't add the
iif to the oif list" guard may spuriously fire or not fire. Nothing reads `out_intf_addr` of a
`local_entry` oif, so the first part is benign; the second part is a real non-determinism. **Our
implementation uses the interface's own primary IPv4 address here**, which is clearly what was
intended; see deviation 26.4a.

Note the join is accepted and the (\*,G) entry created **without** checking whether this router is
the RP. If it is the RP, `determine_join_prune_parameters` later refuses to send the Join (section
18.5), which is the correct behaviour, and the entry's `in_intf` is left `OPC_INT_UNDEF` — which is
precisely the "I am the RP, accept from anywhere" marker that lookup (b) keys on.

### 18.2 The last local member left — `rte_minus()`

```
rte_minus():
    G = ip_grp_addr ; I = ip_intf_num
    if I != -5 and not intf_array[I].pim_sm_status:  return          # no second log entry
    dr = dr_array[I]                                                 # fatal if null
    if not dr.i_am_dr_flag:  return
    RP = rp_addr_get(G)
    if RP invalid: log "RP unknown"; return
    st = exact(G, RP, wc = true)
    if st == null:  return
    oif_table_remove (st.oif_list, I, local_member_left = true)
    all_spt_entries_oif_remove (G, I, local_member_left = true)
    if st.oif_list is now empty:
        send_join_prune_msg (st, set_iif_info = false)               # a (*,G) Prune towards the RP
        remove the ST entry (G, RP, wc = true) from the route table
    else:
        for every packet-count entry of st:  spt_entry_exists = false
```

[V `ip_pim_sm_rte_minus`, read in full]

Two notes. First, the `-5` guard tests `intf_array[I]` with `I = -5` only after the short circuit,
but `dr_array[I]` is then indexed with `-5` **without a guard** — a static membership can never be
withdrawn through this path in practice (section 9.5 says the IGMP side never sends a "−" for a
static group), so the out-of-bounds index is unreachable. Our implementation should reject `I == -5`
explicitly.

Second, when the oif list is *not* empty the per-source `spt_entry_exists` flags are all cleared,
so the SPT-switchover machinery will re-evaluate from scratch. The byte counters themselves are
**not** cleared.

### 18.3 Adding and removing an oif on all (S,G) entries of a group

`all_spt_entries_oif_add (st, I, addr, holdtime, local, prune_src_list)` walks the route table
**from the head** and stops at the first (\*,G) entry (so it sees exactly the (S,G) entries):

```
for i = 0 .. table_size-1:
    e = table[i]
    if e.wc_flag:  break
    if e.grp_addr != st.grp_addr:  continue
    # three conditions must all hold:
    if source_in_prune_list (e.src_addr, prune_src_list):      continue
    if directly_attached(e.src_addr) == I:                     continue
    if e.in_intf_addr == addr:                                 continue
    send_jp = (e.oif_list is empty)
    oif_table_add (e, I, addr, holdtime, local)
    if e.rpt_flag:
        if compare_with_wc_entry_and_remove_similar_rpt (&e):  # e was removed, e now = the (*,G)
            table_size-- ; i--
    if send_jp:
        if e.rpt_flag:  send_join_prune_msg (st,  set_iif_info = false)
        else:           send_join_prune_msg (e,   set_iif_info = false)
```

[V `ip_pim_sm_all_spt_rte_entries_out_intf_add`, read in full] The three conditions are exactly the
RFC's "do not add the interface the source is on, do not add the iif, and honour the prune list in
the same message".

`all_spt_entries_oif_remove (G, I, local)` is the mirror image:

```
for i = 0 .. table_size-1:
    e = table[i]
    if e.wc_flag:  break
    if e.grp_addr != G:  continue
    oif_table_remove (e.oif_list, I, local)
    if e.rpt_flag and compare_with_wc_entry_and_remove_similar_rpt (&e):
        table_size-- ; i-- ; continue
    if e.oif_list is empty:
        send_join_prune_msg (e, set_iif_info = false)            # a Prune
        if not e.rpt_flag:
            remove e from the table and free it
            table_size = new size
            if table_size == 0: break else i--
```

[V `ip_pim_sm_all_spt_rte_entries_out_intf_remove`, read in full] Note an SG-RPT entry is **never**
deleted here: it is the carrier of the "(S,G)RPT prune" state and must survive an empty oif list.

`compare_with_wc_entry_and_remove_similar_rpt (&e)` deletes an SG-RPT entry whose oif list is
identical (as a **set** of interface indices) to the (\*,G) entry's, and then rewrites the caller's
pointer to the (\*,G) entry:

```
RP = rp_addr_get (e.grp_addr) ; if invalid: return false
st = exact (e.grp_addr, RP, wc = true) ; if null: return false
if |e.oif_list| != |st.oif_list|: return false
for each oif o of st:
    if no oif of e has the same out_intf: return false
remove e from the table (and free it)
*pointer = st
return true
```

[V `ip_pim_sm_compare_with_wc_entry_and_remove_similar_rpt`, read in full] The inner loop indexes
the (S,G) list with `i` instead of `j` (`op_prg_list_access (…, i)` inside the `j` loop), so it
actually compares `st.oif[i]` against `e.oif[i]` repeatedly rather than searching. With equal-size
lists this makes the test "the two lists agree position by position" rather than "as sets". [V the
`spt_out_intf_table_entry_ptr = … op_prg_list_access (spt_rpt_rte_entry_ptr->out_intf_table_lptr,
i);` line inside `for (j = …)`] Our implementation compares as sets; see 26.4c.

### 18.4 Receiving a Join/Prune — `join_prune_msg()`

```
join_prune_msg():
    if not intf_array[pkt_recvd_intf].pim_sm_status:
        destroy both packets; return                      # silently, no log entry
    m = the Join/Prune body
    if m.upstream_neighbor_addr is not one of my own addresses:
        destroy both packets; return                      # not for me; no state change
    U = source address of the datagram                    # the downstream router
    for each group set g in m.join_prune_lptr:
        for each source record s in g.join_src_lptr:          # the JOIN list, in order
            e = exact (g.grp_addr, s.src_addr, s.wc_bit)
            send_jp = false
            if s.wc_bit and s.rpt_bit:                        # a (*,G) Join
                if e == null:
                    e = new ST entry { src_addr = s.src_addr, grp_addr = g.grp_addr,
                                       wc = 1, rpt = 1, spt = 0 }
                    add e at the TAIL ; send_jp = true
                if e.in_intf_addr != U:
                    oif_table_add (e, pkt_recvd_intf, U, m.hold_time, local = false)
                all_spt_entries_oif_add (e, pkt_recvd_intf, U, m.hold_time, false,
                                         g.prune_src_lptr)
            elif not s.wc_bit and not s.rpt_bit:              # an (S,G) Join
                if e == null:
                    RP = rp_addr_get (g.grp_addr)             # log if invalid, keep going
                    st = exact (g.grp_addr, RP, wc = true)
                    e = new SG entry { src_addr = s.src_addr, grp_addr = g.grp_addr,
                                       wc = 0, rpt = 0, spt = 0 }
                    if st != null:  copy st's oif list into e's oif list
                    add e at the HEAD ; send_jp = true
                else:
                    if e.rpt_flag:  clear e.rpt_flag ; send_jp = true
                if U != e.in_intf_addr:
                    oif_table_add (e, pkt_recvd_intf, U, m.hold_time, local = false)
            # a record with wc=1,rpt=0 or wc=0,rpt=1 in the JOIN list is ignored entirely
            if send_jp:  send_join_prune_msg (e, set_iif_info = true)
        for each source record s in g.prune_src_lptr:         # the PRUNE list, in order
            e = exact (g.grp_addr, s.src_addr, s.wc_bit)
            if not s.wc_bit and s.rpt_bit and e == null:      # an (S,G)RPT Prune with no state
                RP = rp_addr_get (g.grp_addr)                 # log if invalid, keep going
                st = exact (g.grp_addr, RP, wc = true)
                if st != null:
                    e = new SG-RPT entry { src_addr = s.src_addr, grp_addr = g.grp_addr,
                                           wc = 0, rpt = 1, spt = 0 }
                    e.in_intf      = st.in_intf
                    e.in_intf_addr = st.in_intf_addr
                    copy st's oif list into e's oif list
                    add e at the HEAD
            if e == null:  continue
            if e.oif_list is empty:                            # only possible for an SG-RPT entry
                if not s.wc_bit and s.rpt_bit:  reset_data_timer (e)
                continue
            oif_table_remove (e.oif_list, pkt_recvd_intf, local_member_left = false)
            if s.wc_bit and s.rpt_bit:
                all_spt_entries_oif_remove (g.grp_addr, pkt_recvd_intf, local = false)
            if e.oif_list is now empty:
                send_join_prune_msg (e, set_iif_info = false)   # a Prune upstream
                if (not s.wc_bit and s.rpt_bit) and (not e.wc_flag and not e.rpt_flag):
                    set e.rpt_flag ; clear e.spt_flag           # the entry becomes SG-RPT
                if not (not e.wc_flag and e.rpt_flag):          # i.e. unless it is now SG-RPT
                    remove e from the route table ; continue
            if not s.wc_bit and s.rpt_bit:
                reset_data_timer (e)
    destroy both packets
```

[V `ip_pim_sm_join_prune_msg`, read in full]

Things an implementation must get right here:

- The message is processed **only** if `upstream_neighbor_addr` is one of this router's own
  addresses. There is no "am I the RPF neighbour for the source" check and no assert mechanism to
  resolve two routers both claiming it.
- The Join list is processed completely before the Prune list of the same group set, and the prune
  list of the group set is passed into `all_spt_entries_oif_add` while processing the **Join**
  list, so a (\*,G) Join carrying (S,G)RPT prunes does not install oifs for the pruned sources.
- A new (S,G) entry **inherits the (\*,G) entry's oif list** (a shallow element copy —
  `op_prg_list_elems_copy`, which copies the element *pointers*). The two lists therefore **share
  the oif records**, so an expiry timer that fires for an oif of the (\*,G) entry mutates the (S,G)
  entry's view too, and `rte_entry_dealloc` of one entry frees records the other still points at.
  This is a genuine aliasing defect. **Our implementation deep-copies the oif records.** See 26.4.
- The two "half-set" bit combinations (`wc=1,rpt=0` and `wc=0,rpt=1`) are silently ignored in the
  Join list. In the Prune list, `wc=0,rpt=1` is the (S,G)RPT prune and `wc=1,rpt=1` is the (\*,G)
  prune; `wc=0,rpt=0` is an (S,G) prune and is handled by the generic tail of the loop.
- An empty-oif entry in the Prune list only has its data timer reset; no Prune is propagated.

### 18.5 Deciding what Join/Prune to send — `determine_join_prune_parameters()`

Every Join/Prune the router emits — triggered or periodic — goes through this one classifier. It
returns "should I send?" plus the five fields of the message.

```
determine_join_prune_parameters (e, set_iif_info) -> (send?, wc, rpt, next_hop_addr,
                                                      next_hop_intf, join?, also_rpt_prune?)
    type = determine_entry_type (e)            # ST / SG-RPT / SG-SPT / SG, plus oif_size
    RP   = rp_addr_get (e.grp_addr) ; if invalid: log; return send? = false
    i_am_rp = (RP is one of my own addresses)
    switch type:
      ST:                                                   # (*,G)
        if i_am_rp:  return send? = false
        wc = 1 ; rpt = 1
        join? = (oif_size > 0)
        rpf_intf_calc (e, set_iif_info, dest = e.src_addr)  # e.src_addr IS the RP
        return send? = true
      SG-RPT:                                               # (S,G) with RPT set
        if i_am_rp:  return send? = false
        wc = 0 ; rpt = 1
        if oif_size > 0:  return send? = false              # nothing to say
        join? = false                                        # it is an (S,G)RPT Prune
        rpf_intf_calc (e, set_iif_info, dest = RP)
        return send? = true
      SG-SPT:                                               # (S,G) with SPT set
        if the source is directly attached (gives attached_intf):
            st = exact (e.grp_addr, RP, wc = true)
            if st == null or i_am_rp:
                if set_iif_info:  e.in_intf = attached_intf ; e.in_intf_addr = e.src_addr
                return send? = false
            # a (*,G) exists and I am not the RP: send an (S,G)RPT Prune towards the RP
            wc = 0 ; rpt = 1 ; join? = false
            rpf_intf_calc (e, set_iif_info, dest = RP)
            return send? = true
        wc = 0 ; rpt = 0
        join? = (oif_size > 0)
        rpf_intf_calc (e, set_iif_info, dest = e.src_addr)
        if join? and not i_am_rp:
            rpf_intf_calc (e, set_iif_info, dest = RP) -> (rp_next_hop, …)
            if rp_next_hop != next_hop_addr:  also_rpt_prune = true
        return send? = true
      SG:                                                   # (S,G), neither bit
        if the source is directly attached:
            if set_iif_info:  e.in_intf = attached_intf ; e.in_intf_addr = e.src_addr
            return send? = false
        wc = 0 ; rpt = 0
        join? = (oif_size > 0)
        rpf_intf_calc (e, set_iif_info, dest = e.src_addr)
        return send? = true
```

[V `ip_pim_sm_determine_join_prune_parameters`, read in full]

So: **a Join is sent when the oif list is non-empty and a Prune when it is empty.** That single
rule, plus the four entry types, is the whole of PIM-SM's upstream signalling in this model.

`also_rpt_prune` is the "send an (S,G)RPT prune towards the RP as well" flag, set only when the
router is sending an (S,G) Join on an SPT entry and the next hop towards the RP differs from the
next hop towards the source. It is honoured **only by the periodic sender** (18.6); the triggered
sender ignores it. [V `ip_pim_sm_send_join_prune_msg` reads `rpt_prune` into a local and never
tests it]

On the paths that return `send? = false` the out parameters `wc`, `rpt` and `join?` are written
from uninitialised locals. The caller must not read them; both callers check `send?` first.
[V the unconditional five assignments at the end of the function]

`rpf_intf_calc (e, set_iif_info, dest)`:

```
if e.src_addr != dest or set_iif_info:
    if unicast_next_hop (dest) fails:
        log "no unicast route"; next_hop_addr = invalid ; next_hop_intf = OPC_INT_UNDEF
    if next_hop_intf is defined and not intf_array[next_hop_intf].pim_sm_status:
        next_hop_addr = invalid ; next_hop_intf = OPC_INT_UNDEF
    if set_iif_info:
        e.in_intf_addr = next_hop_addr ; e.in_intf = next_hop_intf
else:
    next_hop_addr = e.in_intf_addr ; next_hop_intf = e.in_intf
```

[V `ip_pim_sm_rpf_intf_calc`, read in full] So `set_iif_info = true` means "do an RPF lookup now
and write the result into the entry", used on every triggered send; `false` means "reuse the stored
iif unless the destination differs from the entry's source", used on every periodic send and on
every prune.

`unicast_next_hop (A)`:

```
if A is on one of my own subnets:  return (next_hop = A, intf = that interface), SUCCESS
do a recursive lookup of A in the unicast route table
if the resulting interface index is NULL0, LSP, LDP-binding or MPLS:  return FAILURE
if the lookup succeeded:  return (next_hop from the lookup, interface from the port info), SUCCESS
return FAILURE
```

[V `ip_pim_sm_ucast_next_hop_info_get`] **The unicast table is the only RPF source.** There is no
separate multicast RPF table, no multicast static routes and no route-map scoping; the GUI
attributes for those exist and are never read. [V section 1 of this document; V grep of
`ip_pim_sm.pr.c` for the multicast-static-route attribute names: none]

### 18.6 Sending a Join/Prune

**Triggered** (`send_join_prune_msg (e, set_iif_info)`):

```
(send?, wc, rpt, nh_addr, nh_intf, join?, _) = determine_join_prune_parameters (e, set_iif_info)
if not send?:                return
if nh_addr is invalid:       return
m = new Join/Prune message { upstream_neighbor_addr = nh_addr,
                             upstream_neighbor_intf = nh_intf,
                             hold_time = timer_info.join_prune_holdtime }
g = new group set { grp_addr = e.grp_addr }
s = new source record { src_addr = e.src_addr, wc_bit = wc, rpt_bit = rpt }
put s in g's join list if join? else in g's prune list (incrementing the matching count)
append g to m
create_and_send (m, nh_intf)
```

[V `ip_pim_sm_send_join_prune_msg`] One group, one source record, per message.

**Periodic** (`send_periodic_join_prune_msg()`, interrupt code 4):

```
pending = []                       # one Join/Prune message per distinct upstream neighbour
for each entry e in the route table, head to tail:
    (send?, wc, rpt, nh_addr, nh_intf, join?, rpt_prune) =
        determine_join_prune_parameters (e, set_iif_info = false)
    if not send?:  continue
    iterations = rpt_prune ? 2 : 1
    for k in 0 .. iterations-1:
        if k == 1:                                     # the extra (S,G)RPT Prune towards the RP
            wc = 0 ; rpt = 1 ; join? = false
            RP = rp_addr_get (e.grp_addr) ; if invalid: log; break
            rpf_intf_calc (e, false, dest = RP) -> (nh_addr, nh_intf)
        if nh_addr is invalid:  continue
        m = the message in `pending` whose upstream_neighbor_addr == nh_addr, else a new one
            (new one: upstream_neighbor_intf = nh_intf, hold_time = join_prune_holdtime)
        g = the group set of m with grp_addr == e.grp_addr, else a new one appended to m
        s = new source record { e.src_addr, wc, rpt }
        put s in g's join or prune list according to join?
for each m in pending (removed from the head in order):
    create_and_send (m, m.upstream_neighbor_intf)
free the pending list
schedule self at now + join_prune_period, code 4
```

[V `ip_pim_sm_send_periodic_join_prune_msg`, read in full]

So the periodic message **is** aggregated: one message per upstream neighbour, one group set per
group, one source record per route entry (two for an SPT entry that also needs an RPT prune). The
ordering is the route table's order, which is (S,G) first then (\*,G) — and that ordering is
visible on the wire, so our implementation must preserve it to match packet dumps.

`create_and_send (m, intf)` builds the packet:

```
pk = new ip_pim_sm ; pk.type = 3 (Join/Prune) ; pk.message = { Join_Prune, m }
size = 32                     # the PIM header
     + 32                     # encoded upstream neighbour address
     + 32                     # reserved(8) + num groups(8) + holdtime(16)
for each group set g:
    size += 64                # encoded multicast group address
          + 32                # number of joined sources(16) + number of pruned sources(16)
    size += 64 * (|g.join| + |g.prune|)        # encoded source address, each
send_pkt (pk, size, ttl = 1, dest = 224.0.0.13, out_intf = intf, tos = 0, register = false)
```

[V `ip_pim_sm_create_and_send_join_prune_msg`, the size expression read literally with its
comments]

### 18.7 oif expiry, (S,G) data timeout and refresh

**oif expiry.** When a downstream oif is added or refreshed with a finite holdtime, a procedure
interrupt is scheduled at `last_update_time + hold_time` with the interface index as its code and
the **route entry** as its state pointer. Any pending one is cancelled first.

```
oif_entry_expire (entry, interface):
    oif_table_remove (entry.oif_list, interface, local_member_left = false)
    trigger a routing-convergence event
    if entry.oif_list is now empty:
        remove the entry from the route table (which frees it and cancels its timers)
```

[V `ip_pim_sm_oif_entry_expire`] Note it sends **no** Prune upstream — unlike every other path that
empties an oif list. An implementation that adds a Prune here will diverge.

**Refresh** is implicit: `oif_table_add` with `local_member_joined = false` cancels the pending
expiry, sets `last_update_time = now` and reschedules. So the periodic Join/Prune of section 18.6
is what keeps downstream oifs alive, and a holdtime of `3.5 × period` gives three missed messages
of slack.

**(S,G) data timeout.**

```
reset_data_timer (e):
    if timer_info.data_timeout == 0xffff:  return
    cancel e.data_timeout_evhandle if pending
    e.data_timeout_evhandle = schedule a procedure interrupt at now + data_timeout,
                                       code OPC_INT_UNDEF, callback data_timeout, state = e
```

[V `ip_pim_sm_reset_data_timer`] It is called from exactly two places: `mcast_pkt_forward` for any
entry with `wc_flag == false` (i.e. every (S,G) forward resets it), and the Prune-list handling of
an (S,G)RPT prune. [V the two call sites]

```
data_timeout (e):
    RP = rp_addr_get (e.grp_addr)
    if RP valid:
        st = exact (e.grp_addr, RP, wc = true)
        if st and st.pkt_count_lptr:
            remove and free the packet-count record whose src_addr == e.src_addr
    remove the entry (e.grp_addr, e.src_addr, e.wc_flag) from the route table
```

[V `ip_pim_sm_data_timeout`] So a silent source's (S,G) state disappears after `Data Timeout`
seconds of no forwarded data, together with its byte counter, and **no Prune is sent**.

**The (\*,G) entry never expires.** There is no (\*,G) timer: a shared-tree entry lives until its
oif list empties (via leave, prune or oif expiry), or the node/link fails.

---------------------------------------------------------------------------------------------------

## 19. PIM-SM: data forwarding, register, SPT switchover, assert

### 19.1 A multicast data packet arrives — `data_pkt()`

This is the longest executive in the model. Structure first, then the two halves.

```
data_pkt():
    S = fields.src_addr ; G = fields.dest_addr ; iif = pkt_recvd_intf
    if iif != INVALID and not intf_array[iif].pim_sm_status:
        log "cannot forward multicast packet to interface"
        discard (reason "PIM-SM not supported on incoming interface"); return
    if iif == INVALID  or  (directly_attached(S) == iif):
        … the "I am the first-hop router" half  (19.2)
    else:
        … the "transit router" half  (19.3)
```

`iif == INVALID` means the datagram came from this node's own higher layer (or from the background
traffic generator), not off a wire. [V `ip_pim_sm_data_pkt`, read in full; `IPC_INTF_INDEX_INVALID`
is what `ip_rte_support` puts in `major_port` for a locally generated multicast datagram, see
section 5.1]

### 19.2 First-hop router half

```
RP = rp_addr_get (G)
if RP invalid:  log; discard (reason "No Rendezvous Point for Multicast Destination"); return

if iif == INVALID:                                       # locally sourced
    if fields.src_addr is not a valid address:           # a background tracer packet
        if unicast_next_hop (RP) fails:
            log "no unicast route"; discard (reason "No Route to Rendezvous Point"); return
        fields.src_addr = the IPv4 address of the interface towards the RP
    st = exact (G, RP, wc = true)
    if st and st.oif_list contains the interface -5:
        log "a source may not listen to its own group"
        discard (reason "Self-terminating demand"); return
else:
    dr = dr_array[directly_attached_intf]                # fatal if null

i_am_rp = (RP is one of my own addresses)

if iif == INVALID or dr.i_am_dr_flag:
    e = exact (G, S, wc = false)
    if e != null and not e.wc_flag:
        if not e.rpt_flag and e.in_intf == iif:          # an SG or SG-SPT entry, RPF ok
            forward (e, i_am_rp ? the original : a copy, S)
            if not e.spt_flag:
                st = exact (G, RP, wc = true)
                if st != null and st.in_intf_addr != e.in_intf_addr:
                    set e.spt_flag
                    t = a TEMPORARY (S,G) entry { S, G }, rpt_flag set,
                        in_intf/in_intf_addr copied from st
                    send_join_prune_msg (t, set_iif_info = false)      # an (S,G)RPT Prune
                    free t
        elif e.rpt_flag:                                  # an SG-RPT entry
            if i_am_rp:  forward (e, the original, S)
            # otherwise the packet is NOT forwarded here
        if e.send_register_msgs:
            if not i_am_rp:  send_register_msg (RP)
        else:
            if not i_am_rp:  destroy the datagram
    else:                                                 # no (S,G) entry, or a (*,G) was returned
        st = exact (G, RP, wc = true)
        e  = new (S,G) entry { S, G, wc = 0, rpt = 0, spt = 0 }
        e.in_intf_addr = S                                # !! the SOURCE address, not a next hop
        e.in_intf      = iif
        if st != null:
            copy st's oif list into e's oif list          # shallow: shares the oif records
            oif_table_remove (e.oif_list, iif, local_member_left = true)
            add e at the HEAD
        else:
            set e.spt_flag
            add e at the HEAD
        if i_am_rp:
            if st != null:
                if S is not one of my own addresses:  forward (st, the original, S)
            else:
                log "no multicast route"; discard (reason "No host joined the multicast group")
        else:
            if e.send_register_msgs:  send_register_msg (RP)
else:
    discard (reason "Router is not the DR")
```

[V `ip_pim_sm_data_pkt`, first half, read in full]

Points that will bite an implementer:

- When the first-hop router creates the (S,G) entry it sets `in_intf_addr = S`, the source's own
  address, not an RPF next hop. That is consistent with `determine_join_prune_parameters`'s
  "directly attached" arm, which does the same thing.
- The newly created (S,G) entry **inherits the (\*,G) oif list minus the incoming interface**, and
  it is created with the SPT bit **clear**, deliberately, so that the *next* data packet triggers
  the (S,G)RPT Prune towards the RP. With no (\*,G) entry the SPT bit is set immediately.
- The register decision is `e.send_register_msgs`, i.e. "no Register-Stop has muted me". When the
  flag is clear and this router is not the RP, the datagram is simply destroyed — the first-hop
  router drops data it cannot register and has no tree for.
- The temporary entry used to carry the (S,G)RPT Prune is allocated, used and freed inside the
  executive, and is **never added to the route table**. `rte_entry_spt_create`'s
  `temp_entry_flag` argument exists only to suppress the ODB trace for it.

### 19.3 Transit router half

```
e = forward_lookup (G, S, iif)            # lookup (b) of section 14.8, with the RPF check
if e == null:
    discard (reason "No multicast route"); return
forward (e, the original datagram, S)
if not e.wc_flag and not e.spt_flag and not e.rpt_flag:         # a plain SG entry
    RP = rp_addr_get (G)
    if RP invalid: log; discard (reason "No Rendezvous Point…"); return
    st = exact (G, RP, wc = true)
    if st != null and st.in_intf_addr != e.in_intf_addr:
        set e.spt_flag
        t = a temporary (S,G) entry with the RPT bit set and st's iif
        send_join_prune_msg (t, set_iif_info = false)            # an (S,G)RPT Prune
        free t
```

[V `ip_pim_sm_data_pkt`, second half, read in full]

Note the discard after a failed `rp_addr_get` happens **after** the datagram was already forwarded
and destroyed by `forward`, so this is a double free in the real model; it is only reachable when
the RP mapping disappears between two lookups, which cannot happen because the mapping is
immutable. Our implementation returns early instead.

### 19.4 Forwarding — `mcast_pkt_forward (e, pk, S)`

```
RP = rp_addr_get (e.grp_addr)
if RP invalid:  log; discard (reason "No Rendezvous Point…"); return
st = exact (e.grp_addr, RP, wc = true)
count_status = Update_Reqd
if st == null:                                     count_status = Not_Reqd
if not e.rpt_flag and not e.wc_flag:               count_status = Not_Reqd   # a pure (S,G): no count
if not e.wc_flag:  reset_data_timer (e)
for each oif o of e.oif_list:
    if count_status == Update_Reqd:
        if o.local_entry or (RP is one of my own addresses):
            if source_threshold == -1 or interval == -1:          # "First Packet"
                spt_setup (e, S)
                count_status = Update_Done
            else:
                if st.pkt_count_lptr is null:  create it
                c = the packet-count record of st for S (created if absent)
                c.byte_count += total size of pk in BITS
                count_status = Update_Done
                if not data_rate_timer_flag:
                    data_rate_timer_flag = true
                    schedule self at now + interval, code 1 (DATA_RATE_TIMER)
    if o.out_intf != -5:
        copy = a copy of pk
        if o.local_entry:  annotate the copy for the background-traffic recorder
        schedule a procedure interrupt at now, code = o.out_intf,
                 callback ip_pim_sm_ip_process_invoke, state = copy
    else:
        (background-tracer bookkeeping only: the packet has reached its destination)
destroy pk
```

[V `ip_pim_sm_mcast_pkt_forward`, read in full]

Five facts:

1. **The byte counter lives on the (\*,G) entry**, keyed by source, and is only updated when the
   router has local members on the oif being considered **or** is the RP. A pure (S,G) forward
   never counts. That is why SPT switchover is a leaf-router (or RP) decision.
2. The counter is incremented **once per forwarded datagram**, not once per oif: `count_status`
   flips to `Update_Done` the first time it fires.
3. The field is named `byte_count` but holds **bits** (`op_pk_total_size_get` returns bits). The
   threshold is converted from kbps to bps, so the comparison is bits-per-second against
   bits-per-second and is dimensionally consistent. [V `pkt_count_entry_ptr->byte_count =
   pkt_count_entry_ptr->byte_count + pkt_size;` where `pkt_size = op_pk_total_size_get (pkptr)`]
4. Every copy is handed to IP through a **procedure interrupt scheduled at the current time**, one
   per outgoing interface, in oif-list order. The order of those interrupts is the order they were
   scheduled, so our implementation must emit copies in oif-list order to match event sequencing.
5. An oif with `out_intf == -5` is a statically configured local membership: nothing is sent, the
   packet is treated as delivered.

### 19.5 Register and Register-Stop

**Sending a Register** (`send_register_msg (RP)`), called only from the first-hop DR path:

```
if unicast_next_hop (RP) fails:  log "no unicast route"; return
if not intf_array[next_hop_intf].pim_sm_status:  return          # silently
body = { border_bit = false, null_bit = false }                  # the create() defaults
pk   = new ip_pim_sm ; pk.type = 1 (Register) ; pk.message = { Register, body }
size = 32 + 1 + 1 + 30 + (total size of the data datagram)
pk."data pkt" = the ORIGINAL data datagram                        # not a copy
send_pkt (pk, size, ttl = 32, dest = RP, out_intf = -1, tos = the data packet's ToS,
          register_message = true)
```

[V `ip_pim_sm_send_register_msg`, read in full; the `ip_pim_sm_register_msg_create` defaults]

- `out_intf = -1` means "unicast it, let IP route it" — `ip_process_invoke` skips the
  per-interface sent statistic for `-1`. [V the `if (interface_to_send != -1)` guard]
- The TTL is `IP_DEFAULT_TTL = 32`, not 1 — a Register is a unicast to the RP.
- `register_message = true` steers the four *Register* sent statistics instead of the four
  *control* sent statistics.
- The size addends `1 + 1 + 30` are the B bit, the N bit and 30 reserved bits: 32 bits of Register
  header on top of the 32-bit PIM header.
- There is no Null-Register: `null_bit` is always false and nothing ever reads it.

**Receiving a Register** (`register_msg()`), at the RP:

```
if not intf_array[pkt_recvd_intf].pim_sm_status:
    discard the PIM packet and the datagram; return
d  = the decapsulated data datagram ("data pkt")
S  = d.fields.src_addr ; G = d.fields.dest_addr
DR = the source address of the outer datagram
e  = forward_lookup (G, S, pkt_recvd_intf)
if e != null:
    if e is an SG-SPT entry (wc=0, rpt=0, spt=1):
        if e.send_reg_stop_msgs:
            send_register_stop_msg (S, G, dest = DR)
            e.send_reg_stop_msgs = false
            if reg_stop_supp_interval != INFINITY:
                e.send_reg_stop_evhandle = schedule a procedure interrupt at
                        now + reg_stop_supp_interval, callback reg_stop_suppression_timer, state = e
        destroy d                                     # a duplicate: it also arrives natively
    else:
        if e.send_reg_stop_msgs and |e.oif_list| == 0:
            send_register_stop_msg (S, G, dest = DR)
            e.send_reg_stop_msgs = false
            (background-tracer bookkeeping)
            if reg_stop_supp_interval != INFINITY:  schedule the suppression timer as above
        else:
            forward (e, d, S)
else:
    log "no multicast route"
    send_register_stop_msg (S, G, dest = DR)          # NOT rate limited: there is no entry
    discard d (reason "No host joined multicast group")
destroy the outer datagram and the PIM packet
```

[V `ip_pim_sm_register_msg`, read in full]

```
reg_stop_suppression_timer (e):  e.send_reg_stop_msgs = true
```

[V `ip_pim_sm_reg_stop_suppression_timer`]

**Receiving a Register-Stop** (`register_stop_msg()`), at the first-hop DR:

```
if not intf_array[pkt_recvd_intf].pim_sm_status:
    discard both; return
m = the Register-Stop body { grp_addr, src_addr }
if m.src_addr is not directly attached:  destroy both; return         # trace only, no log
e = exact (m.grp_addr, m.src_addr, wc = false)
if e != null and not e.wc_flag:
    if e.in_intf != INVALID:
        dr = dr_array[attached_intf]                                  # fatal if null
        if not dr.i_am_dr_flag:  destroy both; return
    e.send_register_msgs = false
    if register_supp_interval != INFINITY:
        t = uniform(0.5, 1.5) * register_supp_interval
        e.send_reg_evhandle = schedule a procedure interrupt at now + t,
                 callback register_suppression_timer, state = e
destroy both packets
```

[V `ip_pim_sm_register_stop_msg`, read in full]

```
register_suppression_timer (e):  e.send_register_msgs = true
```

[V `ip_pim_sm_register_suppression_timer`]

The randomisation uses a **file-static** `uniform(0.5, 1.5)` distribution loaded on first use
(`op_dist_load ("uniform", 0.5, 1.5)`), i.e. one stream shared by every PIM-SM process in the
image. For bit-identical determinism our implementation must give each (router, S, G) its own
stream from the RNG module's named-stream facility; see 25.4.

Note the Register-Stop only mutes the Register path. The first-hop router keeps forwarding natively
and keeps its (S,G) entry; the data it would have registered is destroyed (section 19.2) if it has
no tree of its own.

### 19.6 Assert

**Not modelled.** `IpC_Pim_Sm_Assert_Msg = 5` exists in the message-type enumeration and nowhere
else: no Assert body structure, no sender, no receiver, no metric comparison, no
`assert_timer`. [V grep of `ip_pim_sm.pr.c`, `ip_pim_sm_support.ex.c`, `ip_pim_sm.pk.m` and
`include/ip_pim_sm_support.h` for "Assert": the only hit is the enumerator]

The consequence for a topology with two PIM-SM routers on one shared LAN both having a route to a
source is that **both will forward** the same datagram onto the LAN, duplicating it; nothing
prunes the loser. An implementation that adds Assert will produce fewer packets than OPNET. Our
decision: implement OPNET's behaviour (no Assert) and gate a conformant Assert behind a model
option; see 26.6.

Likewise there is no `prune_pending_timer`, no LAN prune delay, no join suppression and no
`Graft`/`Graft-Ack`.

### 19.7 Switching to the shortest-path tree

`spt_setup (st, S)` — "build (S,G) state for this source off the (\*,G) entry":

```
e = exact (st.grp_addr, S, wc = false)
send_join = false
if e != null:
    if e.rpt_flag:                                   # it is an SG-RPT entry
        if e.oif_list is not empty:
            clear e.rpt_flag
            rpf_intf_calc (e, set_iif_info = true, dest = e.src_addr)   # re-point the iif at S
            send_join = true
else:
    e = new (S,G) entry { S, st.grp_addr, wc = 0, rpt = 0, spt = 0 }
    copy st's oif list into e's oif list             # shallow again
    add e at the HEAD
    if S is not one of my own addresses:  send_join = true
if send_join:
    send_join_prune_msg (e, set_iif_info = true)     # an (S,G) Join towards S
    log the SPT-setup result entry
```

[V `ip_pim_sm_spt_setup`, read in full] Note the new entry is created with **SPT clear**: the
switch is completed later, when data starts arriving on the new iif and `data_pkt` sets the bit and
sends the (S,G)RPT Prune towards the RP (sections 19.2, 19.3).

**Who calls it, and when:**

| Caller | Condition |
|---|---|
| `mcast_pkt_forward` | `source_threshold == -1` **or** `interval == -1` — the "First Packet" setting |
| `data_rate_timer_expired` | the measured rate for (S,G) exceeded the threshold |

### 19.8 The data-rate timer and the threshold rule

```
data_rate_timer_expired():
    n = route table size
    for i = n-1 down to 0:                       # from the TAIL, i.e. the (*,G) entries
        e = table[i]
        if not e.wc_flag:  break                 # reached the (S,G) block: done
        if e.pkt_count_lptr == null:  continue
        for each packet-count record c of e:
            if c.byte_count / interval > source_threshold:
                if not c.spt_entry_exists:
                    spt_setup (e, c.src_addr)
                    c.spt_entry_exists = true
                    if the table grew:  i++       # spt_setup inserted at the HEAD
            c.byte_count = 0
    schedule self at now + interval, code 1
```

[V `ip_pim_sm_data_rate_timer_expired`, read in full]

The timer is **started lazily** by the first counted forward (section 19.4) and then runs for ever
at `interval` seconds — it is never cancelled except by node failure.

**The default configuration is the subtle part.** `SPT Threshold Configuration` has **zero rows**
by default, and with zero rows `sv_init` sets `source_threshold = 0.0` and `interval = 1`. So by
default:

- `source_threshold == -1` is false and `interval == -1` is false, so `mcast_pkt_forward` takes the
  **counting** path, not the "First Packet" path;
- the data-rate timer runs every **1 second**;
- the test is `bits_in_the_last_second / 1 > 0`, i.e. **any** data at all;
- so a leaf router (or the RP) switches to the SPT at the **first data-rate tick after the first
  counted packet**, i.e. within 1 second of the first packet, rather than on the packet itself.

If instead a row is added and left at its defaults, both `PIM-SM Source Threshold` and
`PIM-SM Interval` default to the symbolic `First Packet`, which the attribute's symbolic map
encodes as the double `-1.0`; then `mcast_pkt_forward` calls `spt_setup` **immediately on the first
counted packet** and the data-rate timer is never started. [V the default-value and symbolic-value
records of both attributes in `ip_dispatch.pr.m`: `PIM-SM Interval` at 0xa62b1 and
`PIM-SM Source Threshold` at 0xa652f each hold the double `0.0` followed by the 12-byte label
`First Packet`, and the symbolic entries at 0xa640d and 0xa65d2 map `First Packet` to the
big-endian double `bff0000000000000` = `-1.0`; the interval's other symbolic choices are
`1, 60, 600, 1200, 1800, 2400, 3600, Infinity` and the threshold's are `First Packet, Infinity`]

That a labelled default resolves through the label rather than through the stored number is the
same mechanism that makes `Hello Holdtime` (stored 0, label `3.5 * Hello Interval`, symbolic `-2`),
`Join/Prune Holdtime` and `PIM-SM Sim Efficiency` (stored 0, label `Enabled`, symbolic 1) behave as
their labels say; a *literal* default instead carries `0xffffffff` in place of the label length (as
`Querier Timeout` does, section 9.4). So a configured row's effective default is `-1.0` and the
first-packet path is taken. [U — resolved from the binary encoding only; not re-read in the GUI.]

`Do Not Switch to SPT` is offered as a symbolic value of the whole `SPT Threshold Configuration`
compound. With `Infinity` for the threshold the comparison can never be true, which is how "never
switch" is expressed. [V the `Infinity` symbolic value of `PIM-SM Source Threshold`]

### 19.9 Sending any PIM packet — `send_pkt()` and `ip_process_invoke()`

```
send_pkt (pk, bits, ttl, dest, out_intf, tos, register_message):
    d = a new ip_dgram_v4
    d."data" = pk
    bulk size of d = bits
    f = a new fields structure:
        dest_addr = dest ; connection_class = 0 ; protocol = PIM ; ttl = ttl
        orig_len = bits / 8 ; frag_len = orig_len ; original_size = 160 + bits
        frag = 0 ; tos = tos ; compression = none
    d."fields" = f
    schedule a procedure interrupt at now, code = out_intf,
             callback ip_pim_sm_ip_process_invoke, state = d
    if register_message:  write the 4 Register-sent statistics
    else:                 write the 4 PIM-SM-control-sent statistics

ip_process_invoke (d, out_intf):
    shared.child_pkptr            = d
    shared.child_process_id       = my process id
    shared.mcast.major_port       = out_intf
    shared.mcast.minor_port       = 0
    if out_intf != -1:  write the per-interface multicast-sent statistics for out_intf
    invoke the parent (IP) process
```

[V `ip_pim_sm_send_pkt` and `ip_pim_sm_ip_process_invoke`, read in full]

`original_size = 160 + bits` encodes a 20-byte IPv4 header. No source address is set; IP fills it
in. The statistics are written **when the send is scheduled**, not when IP actually transmits.

---------------------------------------------------------------------------------------------------

## 20. PIM-SM: failure/recovery, RPF update, statistics, logs, export tables

### 20.1 Failure and recovery

`ip_pim_sm` registers as a client of the `ip_observer` process for all four failure/recovery
interrupt types at init. [V `ip_observer_client_register (…, IPC_INTRPT_TYPE_FAILREC_ALL, …)` in
`do_init`] The observer then invokes the PIM-SM process with the failure/recovery interrupt code
and an argument memory holding the failed object's id.

```
fail_recover():
    if observer_client_info_ptr == null:  return
    obj  = observer_client_info_ptr.fail_rec_objid
    code = the interrupt code
    if obj is a duplex link:
        find the physical IP interface whose connected link object is obj
        if found and PIM-SM is enabled on it or on one of its subinterfaces:
            intf_index = that interface ; link_status_change = true
    elif obj == my own node id:
        node_status_change = true
    else:
        # obj may be a NEIGHBOURING NODE: a neighbour's failure is treated as a link failure
        if obj and my node are directly connected by a duplex link:
            find the physical interface carrying that link
            if PIM-SM is enabled on it or a subinterface: intf_index = it ; link_status_change = true
    if node_status_change:  code == NODE_FAIL ? node_fail() : node_recover()
    elif link_status_change: code == LINK_FAIL ? link_fail(intf_index) : link_recover(intf_index)
    observer_client_info_ptr = null
```

[V `ip_pim_sm_fail_recover`, read in full; `ip_pim_sm_enabled_on_intf` checks the physical
interface and every subinterface]

```
node_fail():
    remove and free EVERY route entry (triggering a convergence event per entry)
    remove and free EVERY neighbour entry
    for each interface with pim_sm_status:
        dr.dr_ip_addr = my own address on that interface ; dr.i_am_dr_flag = true
        dr.nbr_entry_ptr = null
        cancel dr.timeout_evhandle and intf_array[i].hello_evhandle
    cancel join_prune_evhandle, rpf_update_evhandle, data_rate_timer_evhandle

node_recover():
    send_hello_msg (ALL_INTERFACES)
    if join_prune_holdtime != 0xffff:
        schedule self at now + join_prune_period, code 4
    if rpf_update_period != 0xffff:
        schedule self at now + 50.0, code 3            # the CONSTANT again, not one period

link_fail (I):
    n = number of subinterfaces of I
    for each route entry e (walking with a compacting cursor):
        for j = I .. I+n:
            if e.in_intf == j:  e.in_intf = OPC_INT_UNDEF ; e.in_intf_addr = invalid
                                trigger a convergence event
            oif_table_remove (e.oif_list, j, local_member_left = true)
            oif_table_remove (e.oif_list, j, local_member_left = false)
        if entry_should_be_removed_due_to_failure (e):
            remove and free e ; trigger a convergence event
    for each neighbour whose intf_num is in [I, I+n]:  remove and free it
    for i = I .. I+n with pim_sm_status:
        reset the DR entry to "I am the DR" ; cancel its timeout and the hello event

link_recover (I):
    send_hello_msg (I)          # which covers I and all its subinterfaces

entry_should_be_removed_due_to_failure (e):
    ST     -> oif list empty
    SG-RPT -> never
    SG-SPT -> the source is NOT directly attached AND the oif list is empty
    SG     -> same as SG-SPT
```

[V `ip_pim_sm_node_fail`, `ip_pim_sm_node_recover`, `ip_pim_sm_link_fail`,
`ip_pim_sm_link_recover`, `ip_pim_sm_entry_should_be_removed_due_to_failure`, all read in full]

Two behaviours worth noting. `node_fail` does **not** cancel the per-route data-timeout or
register-suppression events explicitly — `rte_entry_dealloc` does that as part of freeing each
entry. [V `ip_pim_sm_rte_entry_dealloc` cancels `data_timeout_evhandle`,
`send_reg_stop_evhandle` and `send_reg_evhandle`] And `link_fail` removes the oif for **both**
reasons (local and downstream) in two separate calls, which is the only place that does so; that
is what guarantees the oif actually disappears rather than merely losing one of its two flags.

`link_fail` does not cancel the per-oif expiry events of the oifs it removes directly, but
`oif_table_remove` → `out_intf_table_entry_dealloc` does. [V
`ip_pim_sm_out_intf_table_entry_dealloc` cancels `timeout_evhandle`]

### 20.2 Periodic RPF update

```
rpf_update():
    for each entry e in the route table, head to tail:
        RP = rp_addr_get (e.grp_addr) ; if invalid: continue
        if e is SG-RPT (rpt set, wc clear):  target = RP
        else:                                target = e.src_addr
        if target is one of my own addresses:  continue       # keep iif = UNDEF
        old = e.in_intf_addr
        rpf_intf_calc (e, set_iif_info = true, dest = target)   # rewrites e.in_intf{,_addr}
        if old != e.in_intf_addr:
            send_join_prune_msg (e, set_iif_info = false)       # a Join to the NEW upstream
            trigger a convergence event
        oif_table_remove (e.oif_list, e.in_intf, local_member_left = false)
    schedule self at now + rpf_update_period, code 3
```

[V `ip_pim_sm_rpf_update`, read in full]

Three notes. The "I am the target" skip is what keeps the RP's own (\*,G) entries, and a first-hop
router's (S,G) entries for its own address, at `in_intf = OPC_INT_UNDEF` — the marker lookup (b)
uses to mean "accept from any interface". **No Prune is sent to the old upstream**, only a Join to
the new one. And the new iif is unconditionally removed from the oif list afterwards (downstream
flag only), which is the "never forward out of the incoming interface" invariant.

By default `RPF Interval Configuration` has zero rows, so `rpf_update_period = 0xffff` and this
executive never runs. [V section 15.6; V the binary default of `RPF Interval Configuration` is
"Not Configured" with 0 rows; the per-row `Interval` default is **10000 ms**]

### 20.3 Routing-convergence statistics

Every change to the multicast route table triggers an OMS routing-convergence event for the
group:

| Trigger site | Event |
|---|---|
| a route entry added | `mcast_rte_entry_add` |
| a route entry removed | `mcast_rte_entry_remove`, `node_fail`, `link_fail` |
| an oif added (new, not refreshed) | `oif_table_add`, only on the "interface not already present" path |
| an oif expired | `oif_entry_expire` |
| the SPT bit set | `entry_set_spt_bit`, only for a non-temporary entry |
| the iif changed | `rpf_update`, `link_fail` |

[V the `oms_routing_convergence_event_trigger (OmsC_Protocol_PIMSM, …)` call sites: eight of them]

The handle is looked up per **group address** through `ip_pim_sm_get_routing_convg_stat_handle`:

```
key = the dotted-quad string of the group
if the (IMAGE-GLOBAL) group-to-index hash table does not exist: create it (20 buckets)
else: index_ptr = lookup(key)
if index_ptr == null:
    index = Ip_Pim_Next_Routing_Convg_Stat_Index++        # IMAGE-GLOBAL counter
    store index under key
else:
    index = *index_ptr
if routing_convg_handle_array[index] == null:
    register a convergence statistic with description "Group <addr>", dimension index = index
return routing_convg_handle_array[index]
```

[V `ip_pim_sm_support.ex.c` `ip_pim_sm_get_routing_convg_stat_handle`, read in full]

The statistic names are fixed [V the two `OmsT_Stat_Names_Set` initialisers at the top of
`ip_pim_sm_support.ex.c`]:

| Scope | Names |
|---|---|
| per router | `PIM-SM.Router Convergence Duration`, `PIM-SM.Router Convergence Activity` |
| network-wide (parent) | `PIM-SM.Network Convergence Duration (sec)`, `PIM-SM.Network Convergence Activity` |

**The group→index map is global to the simulation image but the handle array is per process and
has exactly 20 slots.** A scenario with more than 20 distinct multicast groups indexes past the end
of `routing_convg_handle_array[20]` and corrupts adjacent state. [V the state-variable declaration
`OmsT_Convergence_Handle routing_convg_handle_array [20];`, the `for (i = 0; i < 20; i++)`
initialisation, and the unchecked `convg_handle_array [stat_index]` accesses] Our implementation
must size this container dynamically; see 26.4g. The practical limit to reproduce OPNET faithfully
is **at most 20 groups per scenario**.

### 20.4 Statistics PIM-SM writes

Eight scalar statistics, registered both local and global, all with `OPC_STAT_INDEX_NONE`:

| Name | Scope | Unit | Written when |
|---|---|---|---|
| `PIM-SM.PIM-SM Control Traffic Sent (bits/sec)` | local + global | bits | every Hello, Join/Prune and Register-Stop sent: the message's bit size, then 0 |
| `PIM-SM.PIM-SM Control Traffic Sent (packets/sec)` | local + global | packets | the same events: 1, then 0 |
| `PIM-SM.PIM-SM Control Traffic Received (bits/sec)` | local + global | bits | every Hello, Join/Prune and Register-Stop received: the datagram's **bulk** size, then 0 |
| `PIM-SM.PIM-SM Control Traffic Received (packets/sec)` | local + global | packets | the same events: 1, then 0 |
| `PIM-SM.PIM-SM Register Messages Sent (bits/sec)` | local + global | bits | every Register sent: its bit size (header + payload), then 0 |
| `PIM-SM.PIM-SM Register Messages Sent (packets/sec)` | local + global | packets | 1, then 0 |
| `PIM-SM.PIM-SM Register Messages Received (bits/sec)` | local + global | bits | every Register received: the datagram's bulk size, then 0 |
| `PIM-SM.PIM-SM Register Messages Received (packets/sec)` | local + global | packets | 1, then 0 |

[V the 16 `op_stat_reg` calls in `ip_pim_sm_sv_init`, names read exactly; V the write sites in
`ip_pim_sm_send_pkt` (sent) and `ip_pim_sm_transition_code_get` (received)]

The globals are registered once per simulation image behind a `static Boolean Global_Stats_Init`
flag, so every node's writes accumulate into one global series. [V the guard]

Four per-interface dimensioned statistics, registered by `intf_init` for **every** IP interface
(including ones where PIM-SM is disabled):

| Name as registered | Renamed to | Written when |
|---|---|---|
| `IP Interface.Multicast Traffic Received (packets/sec)` | `Multicast Traffic Received (packets/sec) on <intf>` | a multicast **data** datagram arrives on a PIM-SM-enabled interface: 1, then 0 |
| `IP Interface.Multicast Traffic Received (bits/sec)` | `… (bits/sec) on <intf>` | the same event: the datagram's **total** size, then 0 |
| `IP Interface.Multicast Traffic Sent (packets/sec)` | `… (packets/sec) on <intf>` | any datagram PIM-SM hands to IP with a real interface index (not `-1`): 1, then 0 |
| `IP Interface.Multicast Traffic Sent (bits/sec)` | `… (bits/sec) on <intf>` | the same event: total size, then 0 |

[V `ip_pim_sm_intf_init` (the four `Oms_Dim_Stat_Reg` + four `Oms_Dim_Stat_Rename` calls),
`ip_pim_sm_stat_intf_rcvd_write`, `ip_pim_sm_stat_intf_sent_write`]

Note the asymmetry: the **sent** per-interface statistic counts every PIM control message too
(Hellos and Join/Prunes go out with a real interface index), while the **received** one counts only
data datagrams, because the control path returns before reaching the data branch of the decoder.
Register messages are sent with `out_intf = -1` and so are counted in neither.

A background-utilisation hook (`oms_bgutil_stats_update`) adds analytically modelled background
load into the same four handles, and an end-of-simulation callback flushes it. [V the `do_bgutil`
branches in both write functions and the `OPC_INTRPT_SCHED_CALL_ENDSIM` schedule in `intf_init`]
Our `results` module has no background-traffic concept, so we reproduce only the explicit-packet
part.

Dropped multicast datagrams are counted through IP's own handles, not PIM-SM's:
`ip_pim_sm_pkt_discard` calls `ip_rte_pk_bits_stats_update` against
`IP.Multicast Traffic Dropped (packets/sec)` / `(bits/sec)`, but **only if the packet's format is
`ip_dgram_v4`** — so discarding a bare PIM packet (as several error paths do) counts nothing.
[V `ip_pim_sm_pkt_discard`, including the `strcmp (pk_format_str, "ip_dgram_v4")` guard]

`ip_pim_sm_pkt_discard` also appends `"Incomplete (<reason>)"` plus the node name to the packet's
record-route annotation when a reason string is given. The reason strings actually used are:
`"Interface does not support PIM-SM"`, `"PIM-SM not supported on incoming interface"`,
`"No Rendezvous Point for Multicast Destination"`, `"No Route to Rendezvous Point"`,
`"Self-terminating demand"`, `"Router is not the DR"`, `"No multicast route"`,
`"No host joined the multicast group"`, `"No host joined multicast group"`. [V the nine
`ip_pim_sm_pkt_discard (…, "…")` call sites — note the last two differ by one word, which is a
typo in the model and should be normalised in ours]

Those nine strings are quoted verbatim because they are **output vocabulary**: they appear in the
packet's record-route annotation and therefore in any trace a validation run compares against, so
they fall in the same category as the statistic names and the export-table column names. They are
the only OPNET string literals this document reproduces; every description of behaviour around them
is written from scratch.

### 20.5 Log messages

Six log handles, created once per image behind a file-static flag [V
`ip_notif_log_support.ex.c` `ip_pim_sm_sim_log_handles_init`]:

| Category | Subject | Entry name | Max entries |
|---|---|---|---|
| Configuration | `PIM-SM` | `Model_Configuration_Error` | 25 |
| Configuration | `PIM-SM` | `Model_Configuration_Warning` | 25 |
| Lowlevel | `PIM-SM` | `Model_Internals_Error` | 25 |
| Protocol | `PIM-SM` | `Model_Internals_Warning` | 25 |
| Results | `PIM-SM` | `Results` | 25 |
| Results | `PIM-SM` | `Packet Drop` | 25 |

Entries written, described in my own words (the shipped text is not reproduced):

| Situation | Helper | Kind |
|---|---|---|
| a datagram arrived before the PIM-SM start time and was dropped | `ipnl_pim_sm_pkt_dropped_in_start_log_write` | once per process; names the start time |
| `PIM-SM Sim Efficiency` is enabled | `ipnl_pim_sm_sim_eff_log_write` | once; explains that periodic behaviour is off |
| no DR record exists for an interface | `ip_pim_sm_log_no_dr_info_found` | immediately followed by a fatal error |
| an IGMP join/leave arrived on an interface where PIM-SM is not enabled | `ipnl_igmp_req_on_unsupp_pim_iface_log_write` | names the group and the interface |
| a Hello arrived on an interface where PIM-SM is not enabled | `ipnl_hello_msg_on_unsupp_pim_iface_log_write` | names the interface |
| a multicast datagram cannot be forwarded to an interface | `ipnl_protwarn_mcast_cannot_fwd_pkt_to_intf` | names the interface |
| no RP is known for a group | `ipnl_protwarn_mcast_rp_unknown_log_add` + `…_write` | **accumulated** and written at end of simulation |
| no unicast route to an address (RP or source) | `ipnl_protwarn_mcast_no_ucast_route_log_add` + `…_write` | accumulated, written at end of simulation |
| an SPT was set up for (S,G) | `ipnl_mcast_spt_info_add` + `ipnl_mcast_spt_info_write` | accumulated, written at end of simulation |
| no multicast route for a datagram | `ipnl_protwarn_mcast_no_mcast_route_log_write` | per occurrence |
| a static/auto/bootstrap RP configuration item is syntactically invalid or names an unknown ACL | `ipnl_protwarn_mcast_pim_invalid_rp_conf_log_add` + `…_write` | accumulated; six distinct reason codes |
| candidate RPs are configured for bootstrap but no router is a candidate BSR | `ipnl_protwarn_mcast_bootstrap_not_supp` | once |
| auto-RP candidates exist but no router is a mapping agent | `ipnl_protwarn_mcast_auto_rp_no_ma` | once |
| a multicast source is also a member of its own group | `ipnl_mcast_source_listen_to_group_unsupp` | explains it is unsupported |
| PIM-SM children could not be created | `ipnl_cfgerr_pim_sm_child_process_not_created` | configuration error |

[V `include/ip_notif_log_support.h` lines 120–233 for the helper names; V the call sites in
`ip_pim_sm.pr.c`]

The `*_add` / `*_write` split matters: several warnings are accumulated into a list during the run
and a single consolidated entry is written at end of simulation through the `ENDSIM` callback
scheduled in the `START` exit (section 15.3). Our `results`/logging layer needs the same
accumulate-then-emit facility to produce comparable log files.

ODB trace tags [V the `LTRACE_PIM_SM*` macros]:

| Tag | Covers |
|---|---|
| `pim-sm` | everything |
| `pim-sm_all_but_data` | join/prune, hello and timers (not data) |
| `pim-sm_join_prune` | join/prune |
| `pim-sm_hello` | hello and DR election |
| `pim-sm_timers` | the data-rate, RPF and data timers |
| `pim-sm_data` | data forwarding, register, register-stop |
| `pim-sm_fail_recover` | failure/recovery |

Fatal errors (they end the run through `ip_pim_sm_error`, which writes a lowlevel-error log entry
and calls `op_sim_end`) [V the `ip_pim_sm_error` call sites]:

| Situation |
|---|
| an unrecognised event in `IDLE` |
| the node has zero or more than one `ip` module in the process registry |
| no DR record for an interface that needs one (five distinct sites) |
| a route entry's flag combination does not classify |

### 20.6 Export tables (OT reports)

Two tables can be written to the OPNET "OT" report file at end of simulation, gated by the module
attribute `IP Multicast Group-to-RP Table` (a boolean):

| Table | Columns |
|---|---|
| group-to-RP | `Group Address/Mask`, `Group ACL`, `RP Address`, `Overwrite`, `Source` |
| multicast group | `Group Address`, `RP Address`, `Source Address`, `Type`, `Incoming Interface`, `Outgoing Interfaces` |

[V the two `const char* …_columns_name_array []` initialisers and their index enumerations in
`ip_pim_sm.pr.c`]

The export is scheduled at `OPC_INTRPT_SCHED_CALL_ENDSIM` from the `START` exit executive, and the
OT file is opened in `do_init`. There is also a per-time-list mechanism
(`rp_table_export_time_lptr`, `group_table_export_time_lptr`) which is initialised to null and
never filled, so only the end-of-simulation export happens. [V
`ip_pim_sm_rp_table_to_ot_export_schedule`, `ip_pim_sm_group_table_to_ot_export`, and the two
`… = OPC_NIL;` initialisations with no later insert]

For our product these two tables are the natural content of a `pim show mroute` / `pim show rp`
CLI command rather than a report file; see 25.3.

---------------------------------------------------------------------------------------------------

## 21. The custom multicast routing protocol hook (`ip_custom_mrp`)

When the node's `Multicast Routing Protocol` is anything other than PIM-SM, `ip_dispatch` creates
a single `ip_custom_mrp` child instead of IGMP and PIM-SM (section 1). It is a user-extension
hook: it forwards multicast datagrams along a table that **nothing in the standard model library
ever fills**.

### 21.1 State table

[V `ip_custom_mrp.pr.c`, FSM block read in full]

| # | State | Kind | Enter executive |
|---|---|---|---|
| 0 | `init` | forced | `sv_init()`; create the log handles |
| 1 | `idle` | unforced (blocking) | (empty) |
| 2 | `send` | forced | forward the datagram (21.3) |

| From | To | Condition | Action |
|---|---|---|---|
| `init` | `idle` | default | — |
| `idle` | `send` | default (any invocation) | — (the `idle` exit executive latches the datagram) |
| `send` | `idle` | default | — |

The `idle` exit executive stores the datagram from the shared memory and the incoming
`(major_port, minor_port)` pair; everything else happens in the `send` enter executive. There is
no event decoding at all: **every** invocation is treated as "a multicast datagram arrived".

### 21.2 `sv_init()`

```
own_process_id = my process id
parent_ph      = IP's process handle
ip_ptc_mem_ptr = the parent-to-child shared memory
mcast_rte_table_ptr = Ip_Mcast_Custom_Rte_Table_Create (node objid)
register in the process registry: protocol = "custom_mrp",
    publish "multicast route table" = mcast_rte_table_ptr
```

[V `ip_custom_mrp_sv_init`] Note it publishes the registry attribute under the **same name** PIM-SM
uses (`"multicast route table"`), but the pointer type is different
(`IpT_Mcast_Custom_Rte_Table*` versus a plain `List*` of `IpT_Pim_Sm_Rte_Entry`). A consumer must
check the `protocol` attribute first. Our implementation should use two distinct registry keys.

### 21.3 Forwarding

```
send state:
    e = lookup (table, G = fields.dest_addr, in_port_info)
    if e != null:
        for each out_port_info o in e.out_port_lptr:
            info = allocate { pkptr = a copy of the datagram, out_port_info = o }
            schedule a procedure interrupt at now, code 0,
                     callback ip_custom_mrp_ip_process_invoke, state = info
    else:
        if the custom-MRP trace tag is active:
            write a protocol-warning log entry naming the packet id, tree id,
            major/minor port and group, saying the packet is dropped
    destroy the original datagram

lookup (list, G, in_port):
    first entry whose mcast_grp_address == G and whose in_port_info equals in_port
    (both major and minor port must match)

ip_process_invoke (info, _):
    shared.child_pkptr        = info.pkptr
    shared.child_process_id   = my process id
    shared.mcast.major_port   = info.out_port_info.major_port
    shared.mcast.minor_port   = info.out_port_info.minor_port
    invoke the parent (IP) process
    free info
```

[V `ip_custom_mrp.pr.c` `send` enter executive, `ip_mcast_rte_table_lookup`,
`ip_custom_mrp_ip_process_invoke`, read in full]

Note the log entry is written **only when the ODB trace tag is active** — a dropped packet is
silent in a normal run. [V the `if (LTRACE_CUSTOM_MRP)` wrapper around the
`op_prg_log_entry_write`] Also note this process, unlike PIM-SM, sets the **minor** port too, so it
is the only multicast path that can target a subinterface.

### 21.4 The table API

[V `include/ip_mcast_custom_rte_table.h` and `ip_mcast_custom_rte_table.ex.c`]

| Entry field | Meaning |
|---|---|
| `in_port_info` | `{ major_port, minor_port }` the datagram must arrive on |
| `mcast_grp_address` | the group |
| `out_port_lptr` | list of `{ major_port, minor_port }` to replicate to |

| Function | Semantics |
|---|---|
| `Ip_Mcast_Custom_Rte_Table_Create (node_objid)` | allocate the table object and an empty list |
| `…_Entry_Add (table, in_port, group, out_port_list)` | fails if an entry for (in_port, group) already exists; otherwise appends at the **tail** |
| `…_Entry_Delete (table, in_port, group)` | removes and frees the matching entry; failure if absent |
| `…_Entry_Update (table, in_port, group, out_port, action)` | `action` is `Add` or `Delete` of one out port on an existing entry |
| `…_Entry_Exists (table, in_port, group)` | boolean |
| `ip_mcast_custom_rte_table_print (table)` | ODB dump, also used by the process's diagnostic block |
| `ip_port_info_equal (a, b)` | comparator, returns 0 when equal |

The intended use is a user-written process (or an external program through the OPNET external
interface) calling the `Ip_Mcast_*` functions. **Nothing in `std/` calls any of them.** [V grep of
`~/opnet_std/std/` for `Ip_Mcast_Custom_Rte_Table_Entry_Add`: only the header declaration and the
definition] So a stock non-PIM-SM multicast router drops every multicast datagram it receives.

Our product should expose the same four mutators as a public API on the `ip` module (see 25.2) so
that a scenario can script static multicast forwarding without implementing a routing protocol;
that is a genuinely useful facility and it is cheap.

---------------------------------------------------------------------------------------------------

## 22. Attribute tables, defaults and derived values (complete)

All numeric defaults in this section were read out of the binary attribute records of
`ip/ip_dispatch.pr.m` (the model that owns the whole tree) unless noted; symbolic value names and
the "does not affect simulation behavior" markers come from the same file's string table. [V as
stated per row]

### 22.1 Node / module level

| Attribute | Type | Default | Read by | Effect |
|---|---|---|---|---|
| `IP Multicasting → Multicast Routing` | Disabled/Enabled | **Disabled** | `ip_dispatch` | the node is a multicast router |
| `IP Multicasting → Multicast Routing Protocol` | `As Specified On Interface` (0) / `CUSTOM` (1) | **`As Specified On Interface`** | `ip_dispatch` | 0 ⇒ create IGMP + PIM-SM; 1 ⇒ create `ip_custom_mrp` and force RSVP off |
| `IP Multicasting → RPF Timers → RPF Interval Configuration` | list of rows | **0 rows** | `ip_pim_sm` | 0 rows ⇒ no periodic RPF update |
| `IP Multicasting → RPF Timers → RPF Interval Configuration → <row> → Interval` | ms | **10000** | `ip_pim_sm` | the RPF period, truncated by integer division to **10 s** |
| `IP Multicasting → RPF Timers → RPF Triggered Check Configuration` | compound | not configured | — | never read |
| `IP Host Parameters → Multicast Mode` | Disabled/Enabled | **Disabled** | `ip_pim_sm` (host nodes only) | PIM-SM status of every interface of a host |
| `IP Multicast Group-to-RP Table` | `Do Not Export` (0) / `Export at End of Simulation` (1) | **`Do Not Export`** | `ip_pim_sm` | opens the OT report file and schedules the two table exports |
| `PIM Parameters → Status` | Disabled/Enabled | **Disabled** | `ip_pim_sm` | PIM is enabled on the router at all |
| `PIM Parameters → Timers → Join/Prune Interval` | ms | **60000** (60 s) | `ip_pim_sm` | the periodic Join/Prune period |
| `PIM Parameters → Timers → Join/Prune Holdtime` | ms, or `Infinite` = −1, or `3.5 * Join/Prune Interval` = −2 | **`3.5 * Join/Prune Interval`** ⇒ **210 s** | `ip_pim_sm` | the holdtime on the wire; `Infinite` also stops periodic Join/Prune |
| `PIM Parameters → Timers → Data Timeout` | ms, or `Infinite` = −1 | **210000** (210 s) | `ip_pim_sm` | (S,G) inactivity timeout |
| `PIM Parameters → Timers → Dense Mode State Refresh Status` | Disabled/Enabled | Enabled | — | marked "does not affect simulation behavior" |
| `PIM Parameters → SPT Threshold Configuration` | list of rows | **0 rows** | `ip_pim_sm` | 0 rows ⇒ `source_threshold = 0`, `interval = 1 s` |
| `… → <row> → PIM-SM Source Threshold` | kbps, or `First Packet`, or `Infinity` | **`First Packet`** | `ip_pim_sm` | multiplied by 1000 to bps unless it is `First Packet` (−1); `Infinity` ⇒ never switch (29.15) |
| `… → <row> → PIM-SM Interval` | s, symbolic `1 / 60 / 600 / 1200 / 1800 / 2400 / 3600 / Infinity / First Packet` | **`First Packet`** | `ip_pim_sm` | the data-rate measurement interval; `Infinity` or non-positive ⇒ no data-rate timer (29.15) |
| `… → <row> → Group Filter ACL` | ACL name | Not Configured | — | **never applied** (see 15.4) |
| `PIM Parameters → Source DR Configuration → Register Suppression Timeout` | s, or `Infinity` | **60** | `ip_pim_sm` | randomised ×uniform(0.5, 1.5) after a Register-Stop |
| `PIM Parameters → Source DR Configuration → Register Rate Limit` | — | `Infinity` | — | marked Cisco-specific; never read |
| `PIM Parameters → Local RP Configuration → Register-Stop Suppression Timeout` | s (no unit string), or `Infinity` | **1** | `ip_pim_sm` | rate limit on Register-Stops per (S,G) entry |
| `PIM Parameters → Local RP Configuration → Accept Register Filter Configuration` | compound | not configured | — | never read |
| `PIM Parameters → Accept RP Filter Configuration` | list | 0 rows | — | marked "does not affect simulation behavior" |
| `PIM Parameters → Dense Groups` | list | 0 rows | — | marked "does not affect simulation behavior" |
| `PIM Parameters → SSM Address Range` | compound | not configured | — | never read |
| `PIM Parameters → Import Policies` | string | Not Configured | — | marked "does not affect simulation behavior" |

### 22.2 PIM per-interface (and per-subinterface) rows

`PIM Parameters → Interface Information → <row>`, and the same set again under
`→ Subinterface Information → <row>`:

| Attribute | Type | Default | Read? | Effect |
|---|---|---|---|---|
| `Name` | interface name | — | yes (as the hash key) | selects the IP interface |
| `Mode` | `Disabled` / `Sparse` / `Dense` / `Sparse-Dense` | **`Disabled`** | **yes** | `Sparse` or `Sparse-Dense` ⇒ PIM-SM runs here |
| `Version` | int | — | no | marked "does not affect simulation behavior" |
| `Priority` | int | — | **no** | DR priority: offered, marked as not affecting simulation, never read |
| `Hello Interval` | ms | **30000** (30 s) on a physical interface; **30** on a subinterface row | **yes** | the periodic Hello period |
| `Hello Holdtime` | ms, or `Infinite` = −1, or `3.5 * Hello Interval` = −2 | **`3.5 * Hello Interval`** ⇒ **105 s** | **yes** | the holdtime on the wire; `Infinite` also stops periodic Hello |
| `Neighbor Filter ACL` | ACL name | Not Configured | no | marked "does not affect simulation behavior" |
| `RP Boundary Filter ACL` | ACL name | Not Configured | no | same |
| `Bootstrap Border` | Disabled/Enabled | Disabled | no | same |
| `Dense Mode State Refresh Interval` | — | Disabled | no | same |
| `Proxy Register Filter Configuration` | compound | not configured | no | same |
| `NBMA Mode` | Disabled/Enabled | Disabled | no | same |

The `Hello Interval` default of **30** (not 30000) in the **subinterface** row is what the binary
record holds; both rows carry the unit `milliseconds`, so a subinterface with PIM-SM enabled and
the default Hello Interval would send a Hello every **30 ms**. The two records are at
`ip_dispatch.pr.m` offsets 0x9d2ff (value 0x7530 = 30000) and 0x9e4ae (value 0x1e = 30), and the
assignment of each to a row is settled by the compound headers between them: within the
`PIM Parameters` block (0x9c31f) the order of records is `Interface Information` (0x9c96b), `Mode`
(0x9cca0), `Hello Interval` = 30000 (0x9d2ff), `Hello Holdtime` (0x9d4be),
**`Subinterface Information` (0x9dbac)**, a second `Mode` (0x9de9a), `Hello Interval` = 30
(0x9e4ae), a second `Hello Holdtime` (0x9e657). The 30 ms record therefore sits inside the
subinterface compound, after that compound's own `Name`/`Mode` records. [V the offsets of all eight
records in `ip_dispatch.pr.m`] Our implementation uses 30000 ms for both and treats the 30 as a
model defect.

Note that `Hello Interval` carries the "does not affect simulation behavior" marker and yet **is**
read and used; `Hello Holdtime`, which is also read, does not carry the marker. [V the marker
string follows `Hello Interval`'s help text and precedes the `Hello Holdtime` record in
`ip_dispatch.pr.m`, in both the interface and the subinterface rows; V
`ip_pim_sm_routing_iface_enabled` reads both attributes] The marker on `Hello Interval` is stale;
trust the code. This is the only attribute in the whole multicast tree where the marker is wrong,
so an implementation can otherwise take the marker at face value.

### 22.3 Static RP rows

`PIM Parameters → Static RP Configuration → <row>`:

| Attribute | Type | Default | Effect |
|---|---|---|---|
| `Address` | IPv4 string | Not Configured | the RP; an invalid string skips the row with a log entry |
| `Override` | Disabled/Enabled | **Disabled** | when Enabled, this static entry beats an auto-RP / bootstrap entry for the same group |
| `Group Filter Configuration → Group Filter ACL` | ACL name | `Not Configured` | when set, the ACL replaces the group list |
| `Group Filter Configuration → Groups` | list of rows | **0 rows** | 0 rows ⇒ one entry covering **`224.0.0.0/4`** |
| `… → <row> → Destination Address/Mask` | `a.b.c.d[/len]` | Not Configured; symbolic `All` = `224.0.0.0/4` | a missing `/len` means **/32** |

[V `ip_pim_static_rp_read` and `ip_pim_rp_info_create`, including the `prefix_length = 32` default
and the hard-coded `"224.0.0.0/4"` string]

### 22.4 Auto-RP rows

`PIM Parameters → Auto-RP Configuration`:

| Attribute | Default | Read? | Effect |
|---|---|---|---|
| `Discover` | **Disabled** | yes | this router accepts auto-RP learned entries; **forced to Enabled when the node's `Vendor` is exactly `Cisco Systems`** |
| `Map Configuration → Status` | **Disabled** | yes | this router is a mapping agent ⇒ sets the image-global `auto_rp_agent_found` |
| `Map Configuration → Local Interface` | Not Configured | no | — |
| `Map Configuration → Scope` | — | no | marked "does not affect simulation behavior" |
| `Map Configuration → Announce Filter Configuration` | not configured | no | marked "does not affect simulation behavior" |
| `Candidate RP Configuration → <row> → Status` | **Disabled** | yes | the row is skipped when Disabled |
| `… → Address/Interface` | Not Configured | yes | an IPv4 address, or the name of one of this router's own interfaces |
| `… → Hello Interval` | 60 s | no | marked "does not affect simulation behavior" |
| `… → Hold Time` | (unread) | no | same |
| `… → Group Filter Configuration` | as for static RP | yes | same handling |
| `… → Bidirectional` | Disabled | no | marked "does not affect simulation behavior" |
| `… → Scope` | — | no | same |

### 22.5 Bootstrap rows

`PIM Parameters → Bootstrap Configuration`:

| Attribute | Default | Read? | Effect |
|---|---|---|---|
| `Candidate RP Configuration → <row> → Status` | **Disabled** | yes | as for auto-RP |
| `… → Address/Interface` | Not Configured | yes | as for auto-RP |
| `… → Priority` | 0 | yes | the bootstrap RP priority; **higher wins** in this model |
| `… → Group Filter Configuration` | as for static RP | yes | same handling |
| `Candidate BSR Configuration → Local Interface` | Not Configured; symbolic `Auto Assign` | yes | the candidate BSR address; `Auto Assign`, `Not Configured` or an invalid string ⇒ the highest interface address |
| `Candidate BSR Configuration → Priority` | **0** | yes | priority 0 **and** `Local Interface` not configured ⇒ this router is not a BSR candidate |
| `Candidate BSR Configuration → Hash Mask Length` | **0** | read then **discarded** | intended as the group-to-RP hash mask |
| `Import Policies` / `Export Policies` | Not Configured | no | marked "does not affect simulation behavior" |

Note the help text says "router with the **lowest** priority for a particular group is selected as
an RP by the BSR", while the code's comparison prefers the **higher** priority
(`priority > *best_priority_ptr`). [V the help string in `ip_dispatch.pr.m` and
`ip_pim_sm_two_bootstrap_compare`] Trust the code when matching OPNET; implement the RFC's
"lowest wins" only behind a switch.

### 22.6 Simulation attributes

| Attribute | Type | Default | Read by |
|---|---|---|---|
| `IGMP Sim Efficiency` | Enabled/Disabled | **Enabled** | both IGMP sides (section 9.3) |
| `PIM-SM Sim Efficiency` | toggle (`Enabled` = 1 / `Disabled` = 0) | **Enabled** | `ip_pim_sm` (section 15.5) |

### 22.7 The IGMP attribute tree

Covered in full in sections 9.2, 9.4 and 9.5. Summary of the defaults a C++ implementation must
hard-code:

| Attribute | Default | Derived default |
|---|---|---|
| host `Robustness Variable` | 2 | — |
| host `Unsolicited Report Interval` | 10 s | — |
| router `Robustness Variable` | 2 | — |
| router `Query Interval` | 60 s | — |
| router `Query Response Time` | 10 s | — |
| router `Querier Timeout` | 120 s | 125 s when `Auto-Calculate` |
| router `Startup Query Interval` | `Auto-Calculate` | 15 s |
| router `Startup Query Count` | `Auto-Calculate` | 2 |
| router `Last Member Query Interval` | 1000 ms | — |
| router `Last Member Query Count` | `Auto-Calculate` | 2 |
| router `Group Membership Interval` | `Auto-Calculate` | 130 s |

---------------------------------------------------------------------------------------------------

## 23. Statistics tables (complete)

### 23.1 IGMP

Eight local statistics, four registered by the host process and four by each router-interface
process; see section 13.1 for the exact names, scopes and write events. No global IGMP statistic
exists.

### 23.2 PIM-SM scalar

| # | Name | Local | Global | Unit | Written |
|---|---|---|---|---|---|
| 1 | `PIM-SM.PIM-SM Control Traffic Sent (bits/sec)` | yes | yes | bits | per Hello / Join-Prune / Register-Stop sent |
| 2 | `PIM-SM.PIM-SM Control Traffic Sent (packets/sec)` | yes | yes | packets | the same |
| 3 | `PIM-SM.PIM-SM Control Traffic Received (bits/sec)` | yes | yes | bits | per Hello / Join-Prune / Register-Stop received |
| 4 | `PIM-SM.PIM-SM Control Traffic Received (packets/sec)` | yes | yes | packets | the same |
| 5 | `PIM-SM.PIM-SM Register Messages Sent (bits/sec)` | yes | yes | bits | per Register sent |
| 6 | `PIM-SM.PIM-SM Register Messages Sent (packets/sec)` | yes | yes | packets | the same |
| 7 | `PIM-SM.PIM-SM Register Messages Received (bits/sec)` | yes | yes | bits | per Register received |
| 8 | `PIM-SM.PIM-SM Register Messages Received (packets/sec)` | yes | yes | packets | the same |

All eight are `OPC_STAT_INDEX_NONE`; every one is written as "the value, then 0 at the same
simulated time". [V section 20.4]

### 23.3 PIM-SM dimensioned (per IP interface)

| Name as registered | Dimension | Unit |
|---|---|---|
| `IP Interface.Multicast Traffic Received (packets/sec)` | the interface's full name | packets |
| `IP Interface.Multicast Traffic Received (bits/sec)` | same | bits |
| `IP Interface.Multicast Traffic Sent (packets/sec)` | same | packets |
| `IP Interface.Multicast Traffic Sent (bits/sec)` | same | bits |

Each is then renamed to `<base name> on <interface full name>`. [V section 20.4]

### 23.4 PIM-SM convergence

| Name | Scope |
|---|---|
| `PIM-SM.Router Convergence Duration` | per router, dimensioned by group |
| `PIM-SM.Router Convergence Activity` | per router, dimensioned by group |
| `PIM-SM.Network Convergence Duration (sec)` | network-wide |
| `PIM-SM.Network Convergence Activity` | network-wide |

Dimension index is assigned per distinct group address, image-wide, in first-seen order; the
per-process handle array holds only 20. [V section 20.3]

### 23.5 IP statistics on the multicast path

| Name | Written when |
|---|---|
| `IP.Multicast Traffic Sent (packets/sec)` | a multicast datagram leaves the node |
| `IP.Multicast Traffic Received (packets/sec)` | a multicast datagram arrives |
| `IP.Multicast Traffic Dropped (packets/sec)` | a multicast datagram is dropped on the IP multicast path, **or** PIM-SM discards one whose format is `ip_dgram_v4` |
| `IP.Multicast Traffic Dropped (bits/sec)` | the same event, in bits |

[V section 5.3 and section 20.4]

---------------------------------------------------------------------------------------------------

## 24. Timers and constants (summary)

Every timer in the two protocols, with its default and the interrupt that carries it.

| Timer | Owner | Default | Mechanism | Cancelled by |
|---|---|---|---|---|
| IGMP general query | `ip_igmp_rte_intf` | 60 s (15 s for the startup queries) | self interrupt | efficiency mode; becoming a non-querier |
| IGMP other-querier-present | `ip_igmp_rte_intf` | 120 s (125 s if Auto) | self interrupt | a general query from a lower address restarts it |
| IGMP group membership | `ip_igmp_rte_grp` | 130 s | self interrupt | a report restarts it |
| IGMP last-member query | `ip_igmp_rte_grp` | 1000 ms × 2 retransmissions, group timer 2 s | self interrupt | a report for the group |
| IGMP host report delay | `ip_igmp_host` | uniform(0, max resp time/10) | self interrupt | a report from another host |
| IGMP host unsolicited repeat | `ip_igmp_host` | 10 s, `Robustness − 1` = 1 repeat | self interrupt | efficiency mode suppresses it |
| PIM start | `ip_pim_sm` | the node's multicast start time | direct self interrupt, code 2 | — |
| PIM hello | `ip_pim_sm`, per interface | 30 s | self interrupt, code 2000 + interface | infinite holdtime; node/link failure |
| PIM neighbour hold | the receiver's record | 105 s (from the wire) | **no event**: lazy sweep during a DR election | — |
| PIM DR hold | `ip_pim_sm`, per interface | 105 s (from the wire) | self interrupt, code 1000 + interface | a Hello from the DR reschedules it; failure cancels it |
| PIM periodic Join/Prune | `ip_pim_sm` | 60 s, first at start + 60 s | self interrupt, code 4 | infinite holdtime; node failure |
| PIM oif hold | per oif record | 210 s (from the wire) | procedure interrupt, code = interface, state = route entry | a Join/Prune for that oif; infinite holdtime |
| PIM (S,G) data timeout | per route entry | 210 s | procedure interrupt, state = route entry | every forward through that entry resets it; infinite value disables it |
| PIM data rate | `ip_pim_sm` | 1 s (0 rows) or `PIM-SM Interval` | self interrupt, code 1, started lazily | node failure only |
| PIM RPF update | `ip_pim_sm` | disabled (0 rows); 10 s when configured, first at start + **50 s** | self interrupt, code 3 | infinite period; node failure |
| PIM register suppression | per route entry | uniform(0.5, 1.5) × 60 s | procedure interrupt, state = route entry | — |
| PIM register-stop suppression | per route entry | 1 s | procedure interrupt, state = route entry | — |

Constants:

| Name | Value | Meaning |
|---|---|---|
| all-PIM-routers group | `224.0.0.13` | destination of Hello and Join/Prune |
| all-systems group | `224.0.0.1` | destination of an IGMP general query |
| all-routers group | `224.0.0.2` | destination of an IGMP leave |
| `IPC_PIM_INFINITE_HOLDTIME` | `0xffff` = 65535 | "never expire" sentinel |
| `IPC_PIM_SPT_SWITCH_AFTER_FIRST_PKT` | −1 | the `First Packet` threshold/interval encoding |
| `IPC_PIM_DEFAULT_HOLDTIME_ATTR_VALUE` | −2 | "3.5 × the interval" |
| `IPC_PIM_INFINITE_HOLDTIME_ATTR_VALUE` | −1 | "Infinite" |
| `IPC_PIM_ALL_INTERFACES` | −1 | `send_hello_msg` argument |
| `IPC_PIM_COMPUTE_INTERFACE` | −2 | `send_hello_msg` argument: take the interface from the interrupt code |
| `IPC_IGMP_LOCAL_GROUP_IFACE` | −5 | "statically configured membership / deliver locally" |
| `IP_DEFAULT_TTL` | 32 | TTL of a Register (and a Register-Stop) |
| PIM control TTL | 1 | TTL of Hello and Join/Prune |
| `IPC_PIM_SM_RPF_TIMER_OFFSET` | 50 | seconds after the start time for the first RPF update |
| `IPC_PIM_SM_DR_TIMEOUT_OFFSET` | 1000 | interrupt-code base for DR timeouts |
| `IPC_PIM_SM_SEND_HELLO_MSG_OFFSET` | 2000 | interrupt-code base for hello sends |
| `IPC_PIM_SM_DATA_RATE_TIMER` / `_START` / `_RPF_UPDATE` / `_SEND_JOIN_PRUNE_MSG` | 1 / 2 / 3 / 4 | interrupt codes |
| `IPC_PIM_SM_TOS` | 0 | ToS of every PIM control message |
| `IPC_PIM_SM_NOT_BSR_CAND` | 0 | the "not a BSR candidate" priority |
| convergence handle array size | 20 | and so the maximum number of groups per scenario |

[V all of the above read from `include/ip_pim_sm_support.h`, `include/ip_addr_v4.h` and the
constant block of `ip_pim_sm.pr.c`]

---------------------------------------------------------------------------------------------------

## 25. How this plugs into our modules, and the `op_*` KPs we still need

### 25.1 Where the code goes

A new module `sim/modules/mcast/` (library `netlab_mcast`, namespace `netlab::mcast`), depending
on the public headers of `core`, `kernel`, `packet`, `rng`, `results`, `netaddr`, `netmodel`,
`process` and `ip`. It holds five process models on `netlab::process`, mirroring section 2:

| Model name | Class | Spec section |
|---|---|---|
| `ip_igmp_host` | `IgmpHost` | 10 |
| `ip_igmp_rte_intf` | `IgmpRouterIface` | 11 |
| `ip_igmp_rte_grp` | `IgmpRouterGroup` | 12 |
| `ip_pim_sm` | `PimSm` | 15–20 |
| `ip_custom_mrp` | `CustomMrp` | 21 |

plus `pim_rp.hpp` (the RP list, the selection rules of 17.4 and the hash), `mroute.hpp` (the route
table, the oif list and the three lookups of 14.8) and `mcast_registry.hpp` (the node's
group-registration list of section 4.2).

They are **children of `ip_dispatch`**, not modules of their own, exactly as in OPNET. That is the
one structural thing `ip` must change.

### 25.2 What the `ip` module must gain (`sim/docs/ip.md`)

1. **Child creation.** `IpDispatch` must create the multicast children at the right point of its
   initialisation and in the right order (section 3), with the parent-to-child shared memory of
   section 8.1 and the `double start_time` argument memory. `op_pro_create` + `op_pro_invoke` are
   available; the ordering constraint is the new work.
2. **The multicast branch of the forwarding decision.** `netlab::ip::fwd` currently drops a
   multicast datagram with "Routing Blackhole" (`ip.md`, Known gaps). It must instead implement
   `ip_rte_mcast_datagram_dest_get` as specified in section 5.1, including the
   `multicast_major_port` convention, the "deliver up to PIM-SM when the port is invalid and the
   node is a gateway" rule, and the subnet-broadcast next hop of 5.2. The `arp` module already
   sends a class-D next hop to the MAC broadcast address, so nothing changes there (5.2).
3. **The registration list.** `ModuleData` gains the multicast address list of section 4.2 plus
   `Inet_Address_Multicast_Register` / `_Deregister`, and the receive path gains the
   registration test of section 4.5.
4. **The four IP multicast statistics** of 23.5 in `stats.hpp`.
5. **The ICI fields** `mcast_type`, `multicast_group_address`, `multicast_major_port`,
   `multicast_minor_port`, `multicast_application_port` on `ip_rte_req_v4` (section 7.1) and the
   `multicast_major_port` / `multicast_minor_port` / `pkt_dest_type` members of the routing record
   (7.2).
6. **A public static-multicast-route API** mirroring 21.4, so a scenario can forward multicast
   without a protocol.
7. `ip.md`'s "Known gaps" line must drop `multicast`.

`netmodel` needs nothing: multicast rides Ethernet broadcast frames (5.2), which our `ethernet`
module already delivers to every station on the segment. `netaddr` needs nothing beyond the class-D
test it already has.

### 25.3 What `process` must gain, and the missing `op_*` KPs

Checked against `sim/docs/process-kp-coverage.md`. Everything the two protocols need is already
**implemented** except the following; the counts are that file's "model uses" column.

| Needed facility | Status today | What we need |
|---|---|---|
| `op_prg_pmo_define`, `op_prg_pmo_alloc` | **unimplemented** (431 / 620 model uses) | pooled fixed-size allocation. Only an allocation strategy, never observable — we can implement them as thin wrappers over `op_prg_mem_alloc` and mark them `adapted`. **Required** only so the models read naturally. |
| a string-keyed hash table (`prg_string_hash_table_create` / `_item_get` / `_item_insert`) | **absent from the KP layer entirely** | the RP memo cache (17.5) and the convergence group→index map (20.3) both need it. Add `op_prg_string_hash_table_*` over a deterministic ordered container (never `std::unordered_map`, per the contract). **Required.** |
| `Oms_Dim_Stat_Reg`, `Oms_Dim_Stat_Rename`, `Oms_Dim_Stat_Write`, `Oms_Dim_Stat_Handle_Is_Valid`, `Oms_Dim_Stat_Core_Stathandle_Get` | `op_stat_reg` exists and is "dimensioned by index", but there is **no rename** and no dimensioned-handle type | the four per-interface statistics of 23.3 are registered by base name and then renamed with the interface name appended. Add a dimensioned-statistic handle plus a rename, or register the final name directly and document the deviation. **Required** for statistic-name fidelity. |
| `oms_routing_convergence_register`, `oms_routing_convergence_event_trigger` | absent | the four convergence statistics of 23.4. OSPF/RIP/BGP need the same facility, so it belongs in `results`, not in `mcast`. **Required.** |
| `oms_data_def_entry_access` (network-wide data definitions) | absent | the `("IP Multicast Information", "RP Information Table")` lookup of 17.2. Nothing in the standard library writes it, so a stub that always returns "absent" is behaviourally correct — but the facility is also how `application_config` and `profile_config` publish, so it will be needed anyway. **Required (stub acceptable now).** |
| `oms_tan_hname_get` (hierarchical node name) | absent | log and report text. **Required (cosmetic).** |
| `op_pk_encap_flag_set`, `op_pk_encap_flag_is_set` | **unimplemented** (30 / 153 model uses) | only the background-traffic tracer paths use them (19.4, 19.5). We do not model background traffic, so **not required**; the flag tests become constant false. |
| `op_intrpt_schedule_call` at `OPC_INTRPT_SCHED_CALL_ENDSIM` | `op_intrpt_schedule_call` is implemented; the ENDSIM sentinel is **not documented** | the accumulate-then-write log pattern (20.5) and the statistic flush (20.4) both need it. **Required; verify or add.** |
| a packet structure field carrying a user type with copy/destroy procedures (`op_pk_nfd_set (pk, name, ptr, copy, destroy, size)`) | `op_pk_nfd_set` is implemented as a "typed `packet::Value`" | every PIM message body travels this way (6.3, 6.4). Either a `packet::Value` variant that owns a `shared_ptr<void>` with a type tag, or a typed field. **Required; verify or add.** |
| ACL evaluation (`Inet_Acl_List_Get`, `Inet_Acl_Std_Apply_Address`) | absent (`ip.md` lists ACLs as a gap) | group-filter ACLs on static / candidate RP rows (17.3, 17.4). Only an alternative to the group list. **Not required for parity** with a stock scenario; we support the group-list form and log "ACL not supported". |
| a per-(router, route-entry) random stream | `op_dist_load` / `op_dist_outcome` exist with a per-process stream | the register-suppression jitter of 19.5 uses one image-wide `uniform(0.5, 1.5)` stream in OPNET, which is not reproducible across thread counts. We draw from a named stream keyed by (node id, G, S); see 26.7. **Required for determinism.** |

Everything else the two protocols touch is already implemented: `op_pro_create`, `op_pro_invoke`,
`op_pro_invoker`, `op_pro_self/_id/_parent`, `op_pro_argmem_access`, `op_pro_parmem_access`,
`op_pro_registry_*` (our names for the `oms_pr_*` registry), `op_intrpt_schedule_self`,
`op_intrpt_schedule_call`, `op_intrpt_code`, `op_ev_cancel_if_pending`, `op_prg_list_*`,
`op_prg_mem_*`, `op_prg_log_handle_create`, `op_prg_log_entry_write`, `op_prg_odb_*`,
`op_ima_obj_attr_get{,_int32,_objid}`, `op_ima_sim_attr_get`, `op_topo_child{,_count}`,
`op_topo_parent`, `op_topo_connect{,_count}`, `op_id_to_type`, `op_stat_reg`, `op_stat_write`,
`op_pk_create_fmt`, `op_pk_nfd_{set,get,access}`, `op_pk_copy`, `op_pk_destroy`,
`op_pk_total_size_get`, `op_pk_bulk_size_set`, `op_pk_format`, `op_dist_load`, `op_dist_outcome`,
`op_sim_time`, `op_sim_end`. [V each name checked against `process-kp-coverage.md`]

### 25.4 Determinism obligations

1. The route table, the oif lists, the neighbour list and the RP list are **ordered** containers
   and their order is observable (14.9, 18.6). Use `std::vector` / `std::list`, never a hash.
2. The RP memo cache and the convergence index map must iterate in a defined order; key them by
   the 32-bit group address, not by a string, and store them in an ordered map.
3. The convergence dimension index is assigned image-wide in first-seen order in OPNET. Across
   partitions that is not reproducible. Assign it **per node**, in group-address order, at first
   use, and document the deviation (26.7).
4. The one random draw (register suppression) must come from a named stream, per 25.3.
5. All of PIM-SM's intra-node sends go through `op_intrpt_schedule_call` **at the current time**,
   which serialises them behind the current executive. Keep that; a synchronous call into IP would
   reorder events.

### 25.5 CLI surface (`sim/docs/cli.md`)

The two OT export tables of 20.6 become two `cli` commands rather than a report file:
`show ip mroute` (the multicast group table: group, RP, source, type, incoming interface, outgoing
interfaces) and `show ip pim rp-mapping` (group address/mask, group ACL, RP address, overwrite,
source). A third, `show ip pim neighbor` (interface, neighbour address, expiry, DR flag), has no
OPNET equivalent but is free given the data model.

---------------------------------------------------------------------------------------------------

## 26. Deliberate simplifications and deviations

### 26.1 What OPNET 14.5 leaves out of the RFCs

Against RFC 2236 (IGMPv2), RFC 2362 (PIM-SM v2) and RFC 3376 (IGMPv3):

| RFC feature | In OPNET 14.5 |
|---|---|
| IGMPv1 and IGMPv3 message formats | absent; the `Version` selector does not affect behaviour (section 1) |
| IGMPv3 source filtering, `Source Hosts` lists | absent |
| IGMP checksum | the field exists and is never written or read |
| IGMP immediate-leave ACL, allowed-groups ACL, TTL threshold, CGMP, token-ring functional address, rate limits, route limits, static multicast routes, route-map scoping | attributes exist, behaviour absent |
| PIM-DM, PIM-SDM, DVMRP, MSDP, PIM/DVMRP interoperability | attribute trees exist, no process model exists |
| PIM **Bootstrap** and **Candidate-RP-Advertisement** messages | message types exist in the enumeration only; the RP set is read out of the shared simulation image instead (17.1) |
| Auto-RP **RP-Announce / RP-Discovery** messages | absent entirely |
| PIM **Assert** | message type exists in the enumeration only; no sender, no receiver, no metric comparison (19.6) |
| PIM Graft / Graft-Ack | absent (PIM-DM only) |
| PIM DR priority option, generation ID option, LAN prune delay option | the Hello carries exactly one option, Holdtime (16.1); DR election is "highest address wins" (16.3) |
| PIM join suppression, prune-pending timer, override interval | absent |
| PIM Null-Register | the `null_bit` field exists and is always false (19.5) |
| PIM register checksum / border bit handling | the fields exist and are never read |
| PIM bidirectional mode, SSM | attributes exist, behaviour absent |
| PIM KAT / (\*,G) expiry | a (\*,G) entry has no timer; it lives until its oif list empties (18.7) |
| IP-multicast-to-Ethernet-multicast address mapping | absent: multicast is carried in Ethernet **broadcast** frames (section 5.2) |
| IGMP snooping in bridges | impossible, given the previous row |
| the PIM group mask in a Join/Prune encoded group/source address | not modelled; the body carries bare addresses (6.4) |
| a separate multicast RIB | absent; the unicast FIB is the only RPF source (18.5) |

### 26.2 Model defects we reproduce (because they change observable results)

| # | Defect | Why we reproduce it |
|---|---|---|
| 26.2a | the SPT-switchover default: with 0 threshold rows, the switch happens at the first 1-second data-rate tick, not on the first packet (19.8) | it is the stock behaviour every reference run will show |
| 26.2b | only the **last** `SPT Threshold Configuration` row takes effect (15.4) | with 0 or 1 rows the behaviour is identical, so we simply support one threshold |
| 26.2c | no Prune is sent when an oif expires (18.7) or when the RPF interface changes (20.2) | changes the packet count on the wire |
| 26.2d | a neighbour is looked up by address only, so a neighbour that moves keeps its old interface (16.2) | changes DR election outcomes |
| 26.2e | a Hello refresh never re-runs the DR election (16.2) | changes DR election outcomes |
| 26.2f | DR priority is ignored (16.3) | changes which router is the DR |
| 26.2g | the first RPF update is at start + 50 s regardless of the period (15.2) | changes timing |
| 26.2h | a Register-Stop with no matching (S,G) entry at the RP is **not** rate limited (19.5) | changes the packet count |
| 26.2i | the IGMP router writes `Query Response Time` into `max resp time` in **seconds** while the host reads that field as **tenths of a second**, so the host report spread is one tenth of the configured value (section 11.4) | it sets the observable report spread |

### 26.3 Model defects we reproduce only as an option

| # | Defect | Our default |
|---|---|---|
| 26.3a | the bootstrap tie-break prefers the **higher** priority, against its own help text (22.5) | reproduce OPNET; a `pim rfc bsr priority` switch selects "lowest wins" |
| 26.3b | the bootstrap hash tie-break can never fire, because both hash values are computed from the same RP address (17.4) | reproduce OPNET; the switch above also fixes the hash |
| 26.3c | `two_bootstrap_compare` is called with its last two arguments swapped (17.4) | reproduce OPNET under the switch's "off" setting |
| 26.3d | no Assert processing (19.6) | reproduce OPNET; a `pim assert` switch enables an RFC 2362 Assert |
| 26.3e | the subinterface `Hello Interval` default of 30 ms (22.2) | we use 30000 ms; no switch |

### 26.4 Model defects we do **not** reproduce

| # | Defect | What we do instead |
|---|---|---|
| 26.4a | `rte_plus` reads an uninitialised `intf_addr` and stores it as the oif's address (18.1) | use the interface's own primary IPv4 address |
| 26.4b | a new (S,G) entry **shares** the (\*,G) entry's oif records (shallow element copy), so one entry's timer mutates the other and freeing one dangles the other (18.4, 19.2, 19.7) | deep-copy the oif records |
| 26.4c | `compare_with_wc_entry_and_remove_similar_rpt` indexes the inner list with the outer loop variable, turning a set comparison into a positional one (18.3) | compare as sets of interface indices |
| 26.4d | the DR election clears `dr_flag` on the wrong neighbour record when the best changes twice in one sweep (16.3) | clear it on the record being displaced |
| 26.4e | the IGMP→PIM argument memory is leaked on every notification, and its pool is defined with the wrong element size (8.3) | an owned value type |
| 26.4f | the IGMP robustness variable is resolved through an uninitialised field (9.4) | resolve `-2` the same way as every other timer |
| 26.4g | the convergence handle array is a fixed 20 entries and is indexed without a bound check (20.3) | a dynamically sized container |
| 26.4h | `data_pkt` can discard an already-forwarded (and freed) datagram when the RP mapping is missing (19.3) | return before forwarding |
| 26.4i | `rte_minus` indexes `dr_array[-5]` for a static membership (18.2) | reject `-5` explicitly |
| 26.4j | `rpf_update_period` is truncated by integer division, so a sub-second interval becomes a zero-delay loop (15.6) | truncate as the reference does -- 10500 ms is a 10 s period -- and then treat a non-positive result as "no periodic RPF update" rather than rescheduling at a zero delay for ever |
| 26.4k | two discard reasons differ by one word ("No host joined **the** multicast group" / "No host joined multicast group") (20.4) | one spelling |
| 26.4l | `transition_code_get` can return an uninitialised transition code (15.7) | initialise to `Invalid` |
| 26.4m | `ip_igmp_rte_grp` ends the whole simulation on a group-specific query or a leave received in `CHECKING MEMBERS` (section 12.1) | ignore the message and write a log entry |
| 26.4n | the IGMP-to-PIM notification for a static membership uses interface marker −5, which `rte_minus` would index an array with (18.2) | a distinct `LocalGroup` interface kind, not a negative index |
| 26.4o | on a non-gateway node with `Multicast Routing` Enabled, `intf_init` sets `pim_sm_status` from `Multicast Mode` but never writes `hello_period`, so the periodic Hello can reschedule itself with a zero delay (16.0) | initialise the period and holdtime from the router-level defaults, reject a zero period, and treat a host node as "PIM-SM not configured" |

Every item in 26.4 is a case where OPNET's behaviour is either undefined (uninitialised memory,
out-of-bounds, use-after-free) or cannot be made deterministic. Reproducing undefined behaviour is
not reproducing OPNET, so the validation runs of section 27 must avoid the scenarios that reach
26.4a and 26.4b — which in practice means: configure the group-filter group list rather than an
ACL, and keep below 20 groups.

### 26.5 Our deviations in the RP-selection code

We implement the **intended** rules: longest prefix wins; then source precedence
(static-with-Override beats dynamic, auto-RP beats bootstrap, otherwise the dynamic entry beats a
static one without Override); then, among bootstrap entries, higher priority (under the switch:
lower, per the RFC); then the PIM hash of (group & mask, RP); then the higher RP address. The hash
is computed exactly as in 17.4 (double precision, reduced mod 2^31) so that the switch's output
matches a hand calculation.

### 26.6 Assert

With Assert absent, two PIM-SM routers on one shared segment that both have a route to a source
both forward every datagram, so a receiver on that segment sees each datagram twice. Our
implementation reproduces that by default. Acceptance test 41 pins the duplicate count.

### 26.7 Determinism deviations

| OPNET | Ours |
|---|---|
| one image-wide `uniform(0.5, 1.5)` stream for every register-suppression draw | a named stream per (node, G, S) |
| convergence dimension indices assigned image-wide in first-seen order | assigned per node in group-address order |
| the `Global_Stats_Init` file-static means the first process to initialise registers the global statistics | the global statistics are registered once by the `results` module at setup |
| the auto-RP / bootstrap RP lists are file-static globals filled in process-initialisation order | a network-wide configuration pass before the first event, sorted by (node id, row index) |

---------------------------------------------------------------------------------------------------

## 27. Acceptance tests

Each test names a topology, a configuration and an **exact** expected number. Unless stated, every
attribute is at its default, `IGMP Sim Efficiency` and `PIM-SM Sim Efficiency` are **Disabled** (so
the periodic behaviour runs), the run is 300 s, and `IP Multicasting → Start Time` is set to
`constant (5)`.

**Why 5 s and not 0.** `ip_dispatch` draws the start time once per node and then clamps it up:
`if (start_time < 5.0) start_time = 5.0` (section 3). A multicast start time of 0 is therefore
unreachable in OPNET, and 5 s is the lowest value a scenario can actually produce. Every router-side
time below is relative to that 5 s: PIM-SM's first Hello and the IGMP router's first general query
are at `t = 5 s`, PIM-SM's first periodic Join/Prune at `t = 5 + 60 = 65 s`, and its first RPF
update (when configured) at `t = 5 + 50 = 55 s`. Host-side IGMP has no start time (section 3) so
host timings are absolute. [V `ip_dispatch.pr.c`, the clamp and the two `…_create_init (start_time)`
calls]

Topology **A** (IGMP): one Ethernet segment, one router R with `Multicast Routing` Enabled and PIM
mode `Sparse` on its segment interface, three hosts H1..H3 with `Multicast Mode` Enabled.

Topology **B** (PIM-SM): S — R1 — R2 — R3 — D, four point-to-point links, all four routers
`Multicast Routing` Enabled, PIM `Sparse` on every interface, R2 statically configured as the RP
for `224.0.0.0/4` on every router, a source application on S sending to `225.1.1.1`, a receiver
application on D.

Topology **C** (shared LAN): one segment carrying R1 and R2, both with a route to a source behind
R1, and a receiver host on the segment.

### Packet formats and sizes

1. An `ip_igmp` message is **64 bits** total (8 bytes): type 8, max resp time 8, checksum 16,
   group address 32.
2. An IGMP datagram's `original_size` is **224 bits** and its TTL is **1**.
3. An `ip_pim_sm` header is **32 bits**: ver 4, type 4, reserved 8, checksum 16. `ver` defaults to
   **2**.
4. A PIM Hello costs **96 bits**; the datagram carrying it has `original_size` **256 bits** and
   TTL **1**, destination `224.0.0.13`.
5. A Join/Prune carrying one group and one source record costs **96 + 96 + 64 = 256 bits**;
   its datagram's `original_size` is **416 bits**.
6. A Join/Prune carrying two groups with one join source each costs **96 + 2×96 + 2×64 = 416
   bits**.
7. A Register-Stop costs **96 bits**; TTL **32**; it is unicast (the outgoing interface is −1).
8. A Register costs **64 bits plus the total size of the encapsulated datagram**, and its ToS is
   copied from the encapsulated datagram.

### IGMP

9. Topology A, no application joins: R sends exactly **2** startup general queries, at `t = 5 s`
   and `t = 20 s` (Startup Query Count 2, Startup Query Interval 15 s), then general queries at
   `t = 80, 140, 200, 260` s — **6** queries in 300 s. (The counter is decremented once in the
   `START` exit and once per query-timer expiry, so the second expiry already uses `Query Interval`;
   section 11.6.)
10. Topology A, H1 joins `225.1.1.1` at `t = 20 s`: H1 sends **2** unsolicited reports, the first
    at `t = 20 s` and the second at **exactly `t = 30 s`** — the repeat delay is the full
    `Unsolicited Report Interval` (10 s) with no randomisation (section 10.4), and
    `Robustness 2 ⇒ 1 repeat`.
11. Same, with `IGMP Sim Efficiency` **Enabled**: H1 sends exactly **1** report, at `t = 20 s`.
12. Topology A, all three hosts join `225.1.1.1` at `t = 20 s`: on the next general query exactly
    **1** report is sent on the segment (report suppression); the other two hosts cancel their
    delay timers.
13. Topology A, H1 joins at `t = 20 s` and R's first periodic query at `t = 80 s`: H1's report
    delay is `max_resp − uniform(max_resp)`, i.e. drawn from the half-open-at-zero interval
    `(0, max_resp]`, and `max_resp` is **1.0 s**, not 10 s — the router writes `Query Response Time`
    (10) into a field the host reads as tenths of a second (sections 11.4, 26.2i). So the delay is
    drawn from `(0, 1.0]` s and over 30 seeds the sample mean is within `0.5 ± 0.1` s. Exactly one
    draw is made per group per query (section 10.5.1).
14. Topology A, H1 leaves at `t = 100 s` and is the only member: R sends **2** group-specific
    queries for `225.1.1.1`, at `t = 100 s` and `t = 101 s` (Last Member Query Interval 1000 ms,
    Count 2), and deletes the group at `t = 102.0 s` (the last-member group timer is
    `1.0 × 2 = 2.0` s). Note the deliberate tie at `t = 102`: the group timer (scheduled at
    `t = 100`) and the third retransmit (scheduled at `t = 101`) are both due then, and the count of
    2 depends on the group timer winning — same-time self interrupts must be delivered in
    scheduling order, so the earlier-scheduled group timer destroys the process before the
    retransmit can send a third query. An implementation with a different same-time tie-break will
    report 3.
15. Same with `IGMP Sim Efficiency` **Enabled**: R deletes the group **immediately** at
    `t = 100 s` and sends **0** group-specific queries.
16. Topology A with a second router R' whose segment address is **lower** than R's: both start as
    querier and send a startup query at `t = 5 s`; after they have heard each other, **R'** (the
    lower address) is the querier and **R** sends **0** further general queries, its
    other-querier-present timer (**120 s**, the literal default — not the auto-calculated 125 s;
    section 9.4) being refreshed by every one of R''s queries. R' sends the same 6 queries as in
    test 9.
17. Topology A, H1 joins and then stops answering queries at `t = 100 s`: R deletes the group at
    `t = 100 + 130 = 230` s (Group Membership Interval 130 s), ±1 query response time.
18. A router interface with 1 static `Membership Groups` row for `225.2.2.2` notifies PIM-SM
    exactly **once**, with a "+" and interface marker **−5**, and never a "−".

### PIM-SM neighbour and DR

19. Topology B: each router sends a Hello on each PIM interface at `t = 5 s` and then every
    **30 s** — the sends are at `t = 5, 35, 65, …, 275`, which is **10** per interface in a 300 s
    run (the next would be at 305), so R2 (two interfaces) sends `2 × 10 = 20` Hellos.
20. The Hello's single option is `{type 1, length 2, value 105.0}` (3.5 × 30 s).
21. Topology B, link R1–R2: each router installs exactly **1** neighbour, and the DR of that
    subnet is the router with the numerically **higher** interface address, independent of any
    `Priority` attribute setting.
22. Topology B, R2's interface towards R1 goes silent at `t = 100 s` (link failure), R2 being the
    DR on that subnet: R1's DR timeout is always scheduled at `last_update_time + hold_time`
    (section 16.2), and R2's last Hello before the failure went out at `t = 95 s` (the 30 s
    schedule from `t = 5`), so R1 fires the DR timeout at `t = 95 + 105 = 200 s`, the expiry sweep
    removes the neighbour and R1 makes itself the DR — `i_am_dr_flag` becomes true at exactly
    `t = 200 s`, **not** at 100 + 105.
23. With `PIM-SM Sim Efficiency` **Enabled**: each router sends exactly **1** Hello per PIM
    interface for the whole run, with holdtime `0xffff`, and no DR timeout is ever scheduled.

### PIM-SM tree building

24. Topology B, receiver joins `225.1.1.1` at `t = 20 s`: R3 (the DR on D's subnet) creates exactly
    **1** (\*,G) entry with `wc = 1, rpt = 1, spt = 0`, `src_addr` = R2's RP address, and sends
    exactly **1** Join/Prune towards R2 at `t = 20 s`, carrying one group set with one join source
    record `{RP, wc = 1, rpt = 1}`.
25. R2 (the RP) on receiving that Join creates **1** (\*,G) entry and sends **0** Join/Prunes (it
    is the RP).
26. Steady state before the source starts: the route tables hold exactly — R3: 1 entry (ST);
    R2: 1 entry (ST); R1: 0 entries; R4/S: 0 entries.
27. Periodic refresh: R3 sends a Join/Prune every **60 s**, the first at `t = 5 + 60 = 65 s`
    (`do_init` schedules it at `start_time + join_prune_period`; section 15.2) — so at
    `t = 65, 125, 185, 245`, i.e. **4** in `(0, 300]` s, each with holdtime **210 s**.
28. Stop R3's periodic Join/Prune at `t = 100 s`: R2's oif for that interface expires at
    `t = last_join + 210` s, the (\*,G) entry's oif list empties and the entry is removed in the
    same event; **0** Prunes are sent by R2.
29. Receiver leaves at `t = 200 s`: R3 sends exactly **1** Join/Prune with one group set whose
    **prune** list holds `{RP, wc = 1, rpt = 1}`, and removes its (\*,G) entry in the same event.

### PIM-SM source registration and SPT

30. Topology B, source starts at `t = 50 s`, one 1000-bit datagram per second, receiver already
    joined: R1 (the first-hop DR) creates **1** (S,G) entry on the first datagram; with no (\*,G)
    entry at R1, that entry has `spt = 1` and its oif list is empty.
31. R1 sends a Register for **every** datagram until it receives a Register-Stop: with the
    defaults, R2 (the RP) has an (S,G) entry only after it has set one up, so the first
    Register-Stop arrives after R2's own SPT switchover. Count the Registers R1 sends in
    `[50, 60]` s and expect **exactly the number of datagrams the source emitted in that window**
    (11 for one datagram per second at `t = 50 … 60`), minus any that fall after the Register-Stop
    arrives. R1 itself forwards nothing — its (S,G) oif list is empty (test 30) — so the count must
    not be expressed in terms of R1's forwards.
32. R2 on receiving the first Register with a (\*,G) entry whose oif list is non-empty
    **decapsulates and forwards** the payload and sends **0** Register-Stops.
33. R2's byte counter for (S,G) increments by the datagram's **total size in bits** per forwarded
    datagram, and only once per datagram regardless of how many oifs the entry has.
34. With the default 0 threshold rows, R2 switches to the SPT at the **first data-rate tick after
    the first counted packet**. The tick is scheduled one `interval` after that packet, not on a
    second boundary: a first counted datagram at `t = 50 s` gives a tick at `t = 51.0 s`, and one at
    `t = 50.3 s` gives `t = 51.3 s` (interval 1 s, threshold 0 bps, so `1000 / 1 > 0` is true at the
    first tick).
35. With one `SPT Threshold Configuration` row left at its defaults (`First Packet` for both
    fields), R2 switches **on the first counted datagram**, at `t = 50 s`, and the data-rate timer
    is **never** started.
36. With one row set to `PIM-SM Source Threshold = 10 kbps`, `PIM-SM Interval = 1 s` and a source
    rate of 1000 bits/s: the threshold is 10000 bps, `1000 / 1 = 1000 > 10000` is false, so **0**
    SPT switchovers happen in 300 s.
37. After R2's switchover it sends **1** (S,G) Join towards R1 and, on the next datagram arriving
    on the new incoming interface, sets the SPT bit and sends **1** (S,G)RPT Prune towards the RP
    — which, R2 being the RP, is suppressed, so **0** prunes leave R2.
38. R1 on receiving the (S,G) Join adds an oif and, on the next datagram, R2 has an SG-SPT entry,
    so the next Register R1 sends draws exactly **1** Register-Stop; R1 then sets
    `send_register_msgs = false` and sends **0** Registers for a duration drawn from
    `[30, 90]` s (uniform(0.5,1.5) × 60 s). Over 30 seeds the mean suppression interval is
    `60 ± 6` s.
39. R2 rate-limits Register-Stops to **1 per second per (S,G) entry** (Register-Stop Suppression
    Timeout 1 s): with Registers arriving at 10/s, R2 sends **at most 1** Register-Stop per second.
40. Source stops at `t = 200 s`: every (S,G) entry on the path is removed at
    `t = last_forward + 210` s (Data Timeout), and **0** Prunes are sent as a result.

### Shared LAN, failure and the custom hook

41. Topology C, both R1 and R2 forward the same datagram onto the segment: the receiver host
    receives each datagram **exactly twice** (no Assert; see 26.6).
42. Topology B, R2's node fails at `t = 150 s`: R2's route table drops to **0** entries in that
    event, its neighbour list to **0**, every DR entry reverts to `i_am_dr_flag = true`, and
    **0** further Hellos, Join/Prunes or RPF updates are scheduled until recovery.
43. R2 recovers at `t = 200 s`: it sends **1** Hello per PIM interface at `t = 200 s`, schedules
    the next periodic Join/Prune at `t = 260 s` and (with RPF updates configured) the next RPF
    update at `t = 250 s` (the constant 50 s offset, not one period).
44. Topology B, link R2–R3 fails at `t = 150 s`: on both routers every oif on that interface is
    removed (both the local and the downstream flag), every entry whose incoming interface was
    that interface has its iif set to invalid, every ST entry whose oif list is now empty is
    removed, and every SG-RPT entry **survives**.
45. A node with `Multicast Routing Protocol = CUSTOM` creates **1** `ip_custom_mrp` child, **0**
    IGMP children and **0** PIM-SM children; an application join request on it is refused with a
    log entry; and with an empty custom table every multicast datagram it receives is dropped,
    silently (no log entry) and counted in `IP.Multicast Traffic Dropped`.
46. The same node with one custom route `{in_port (2,0), 225.1.1.1, out_ports [(3,0), (4,0)]}`
    replicates each matching datagram to exactly **2** interfaces, in the order the out-port list
    holds them.

### Group addressing and the link layer

47. A datagram to `225.1.1.1` leaves an interface with next hop = that interface's **subnet
    broadcast address**, and the Ethernet frame's destination is the MAC **broadcast** address —
    no `01:00:5e:*` address appears anywhere in the run.
48. A host with `Multicast Mode` Enabled that has not joined `225.1.1.1` receives the frame,
    accepts the datagram at the MAC layer and **discards it at IP** without delivering it to any
    application; the discard is counted once.
49. `224.0.0.1`, `224.0.0.2` and `224.0.0.13` are registered automatically on the appropriate
    nodes (section 4.3) and no IGMP report is ever sent for them.
50. An application that joins the same group twice on the same interface with two different ports
    produces **2** registration records and **1** IGMP report; leaving one of them keeps the group
    joined.

### Determinism and scale

51. Every scenario above produces a bit-identical result digest for 1, 2, 4 and 8 threads and for
    1, 2 and 4 partitions.
52. A 20-group scenario registers exactly **20** convergence dimension indices; a 21-group scenario
    must not overrun any fixed-size array (the OPNET limit of 20 is a defect we do not reproduce;
    see 26.4g).
53. A 50-router, 200-receiver, 10-group scenario completes 1000 simulated seconds and the number of
    (\*,G) entries per router equals the number of groups for which it has a downstream or local
    member — checked against an independently computed shortest-path tree.

---------------------------------------------------------------------------------------------------

## 28. What I could NOT verify, and why

Each item says what is missing, why, and how to close it.

**28.1 The simulated size of a PIM message was unverified in the first draft of section 6.5; it
is now verified.** The four size expressions were read literally. What remains unverified is the
*intent* of the Hello message's `16 + 16 + 32` addends (I read them as an option type, an option
length and an option value), and of the Register's `1 + 1 + 30` (the B bit, the N bit and 30
reserved bits). The arithmetic itself is certain.

**28.2 The attribute-default encoding.** Four items that earlier drafts of this document listed as
separate unverified entries have been closed by decoding the attribute records rather than reading
them off by offset, and are recorded here so the reasoning is not lost:

- the router-side IGMP `Querier Timeout` default is the **literal 120 s**: its record carries
  `0xffffffff` in place of a symbolic-label length, unlike the three `Auto-Calculate` timers, so
  the effective default is **not** the auto-calculated 125 s (section 9.4);
- `PIM-SM Sim Efficiency` **is** declared in `ip_pim_sm.pr.m`, under the attribute group
  `Simulation Efficiency`, with the default label `Enabled` and the symbolic pair
  `Enabled` → 1 / `Disabled` → 0 (section 15.5);
- the 30 ms `Hello Interval` record is the **subinterface** one, because the
  `Subinterface Information` compound header and that compound's own `Mode` record sit between it
  and the 30000 ms record (section 22.2);
- `PIM-SM Interval` / `PIM-SM Source Threshold` default to the label `First Packet`, which the
  symbolic table maps to the double `-1.0`, so a configured SPT-threshold row switches on the first
  packet (section 19.8).

What remains unverified is only the general decoding rule all four rest on: that an attribute
record holds the default value, then either a label byte-length or `0xffffffff` for "no label",
with the symbolic table following. **To close:** open the four attributes in the GUI, or set each
one explicitly in a scenario and compare the behaviour against the default.

**28.3 The producer of the `("IP Multicast Information", "RP Information Table")` data-definition
entry.** Nothing in the extracted `std/` writes it (section 17.2). Either the extraction is
incomplete, or the entry exists only for user extensions. **To close:** grep the full installation
tree (not just `std/`) in the VM, and check the "IP Multicast Config" / "IP Attribute Config"
utility node models.

**28.4 That OPNET zeroes process state variables at allocation.** Section 17.3 concludes that
`bsr_hash_mask_length` is effectively 0 and `i_am_selected_bsr` effectively false because nothing
assigns them. The allocator is `Vos_Alloc_Object` on a `Vos_Define_Object_Prstate` type, which I
did not inspect. **To close:** read the Vos allocator, or set a breakpoint in the debugger.

**28.5 The `IGMP Router.*` statistic registered once per interface process.** Section 13.1 flags
that a router with N IGMP interfaces registers the same local statistic name N times, and I did not
determine what OPNET's collector does with that (sum, last writer wins, or N separate series).
**To close:** build a two-interface IGMP router scenario in the VM, collect
`IGMP Router.IGMP Traffic Sent (packets/sec)` and compare against the hand-counted queries.

**28.6 Whether the bridge / switch models have any multicast handling of their own.** Section 5.2
concludes that IGMP snooping is impossible because there is no group MAC address, but I did not read
`ethernet/*bridge*.pr.m`. **To close:** read the bridge process models' learning and flooding
paths.

**28.7 The source-address selection for a child-originated multicast datagram.** Section 6.2 notes
that neither the IGMP helper nor `ip_pim_sm_send_pkt` sets `fields.src_addr`, and that "the
outgoing interface's primary address" is an inference from the unicast path. **To close:** read
`ip_rte_support.ex.c`'s source-address assignment for a datagram arriving from a child process.

**28.8 Everything about live behaviour.** No number in this document comes from a run of the real
simulator. The reference VM was reachable during this work, but building a PIM-SM scenario,
running it and exporting the vectors is a separate task (it is step 1 of `sim/HANDOFF.md`'s next
steps, and the `validate` module still has no `opnet.ref`). Every count in section 27 is derived
from the code, not observed. **To close:** build topology B in the VM, run it with 20–30 seeds and
capture the eight PIM-SM statistics plus the per-interface multicast statistics.

**28.9 The OT report file layout.** Section 20.6 lists the two tables' column names but not the
file format the `Oma_Ot_Table_*` calls produce, so our CLI commands reproduce the content and not
the file. **To close:** run a scenario with `IP Multicast Group-to-RP Table` set to
`Export at End of Simulation` and inspect the resulting report.

**28.10 ACL semantics for group filters.** `Inet_Acl_Std_Apply_Address` returns a permit flag plus
an address and a mask, which `rp_addr_get` then uses as the matched prefix (17.4). I did not read
`ip_acl_support.ex.c`, so what address and mask a standard ACL yields for a permitted group — the
matching ACE's own address/wildcard, presumably — is unverified. **To close:** read
`ip_acl_support.ex.c`'s `Inet_Acl_Std_Apply_Address`.

**28.11 The exact behaviour of `op_prg_list_elems_copy`.** Section 18.4 states it copies element
*pointers* (a shallow copy), which is what makes the oif aliasing defect 26.4b real. The KP's
semantics are documented in our own coverage table as "implemented", but I inferred the shallow
behaviour from the fact that the model never frees the copies separately and from the KP's name.
**To close:** read the Kernel Procedure reference (the `03_xx` PDFs) entry for
`op_prg_list_elems_copy`.

**28.12 Whether a subinterface can actually run PIM-SM.** `intf_init` iterates the IP interface
table, which includes logical interfaces, and `send_hello_msg(arg)` has a branch whose loop bound
is the named interface index plus that interface's subinterface count, i.e. it is written to cover a
physical interface together with every logical interface under it — but the per-subinterface PIM
rows are looked up by name in
the **same** hash table as the physical ones, built from `PIM Parameters → Interface Information`,
which does not contain the subinterface rows. **To close:** read
`ip_rte_proto_intf_attr_objid_table_build` to see whether it descends into
`Subinterface Information`.

---------------------------------------------------------------------------------------------------

## 29. Corrections and clarifications from building the C++ implementation

Written while implementing `sim/modules/multicast`. Every item was checked against the same
read-only installation (`/home/user/opnet_std/std/ip/`); the tag **[V]** means I read the named
file and the note says what I saw.

### 29.1 Section 5.1's lower-layer branch, in full (it was elided as "…")

The lower-layer half of `ip_rte_mcast_datagram_dest_get` is where a class-D datagram from the
wire is accepted or dropped, and section 5.1 cut it short. The complete rule is
[V `ip_rte_support.ex.c`, the `else` branch of that function, read in full]:

```
i = intf_recvd_index                                  (a recoverable error when -1)
if dest == the IPv6 all-nodes link-local group:  deliver up, output index 0
if dest == the MANET IMEP group:                 deliver up
if interface[i] is not multicast-enabled:
      count IP.Multicast Traffic Dropped (packets/sec) and (bits/sec);  FAIL
if protocol == RSVP and RSVP is enabled on the node:  deliver up
if MANET is enabled and protocol in {DSR, GRP, AODV}: deliver up
if the node is a multicast router
   or the node is HAIPE
   or accept(dest, i, IP_MCAST_NO_PORT):               deliver up
otherwise:                                             FAIL  ("not filtered by the DLL")
```

Two consequences matter.

**The membership filter runs before the protocol dispatch of section 4.5.** "Deliver up" is what
invokes `ip_rte_datagram_higher_layer_forward`, and that function is where the IGMP / PIM / data
split lives. So a node that is neither a multicast router nor a registered member of the group on
the receiving interface never reaches that split at all.

**Section 4.5's "fatal configuration error" is therefore unreachable in a correctly built
scenario.** As section 4.5 stands, a host that shares a segment with a PIM-SM router would end the
simulation on the first Hello: IP multicast rides Ethernet *broadcast* (section 5.2), so the host
does receive the frame, its destination is class D and its protocol is PIM, which is exactly the
branch that ends with `ipnl_cfgerr_pim_sm_child_process_not_created` and `ip_dispatch_error`
[V `ip_dispatch.pr.c`, the `else` arm of the PIM branch]. No stock scenario could survive that.
What saves it is the filter above: the host is not a member of `224.0.0.13`, so the datagram is
dropped in the forwarding core. Our implementation applies the filter first and keeps the fatal
error as the unreachable guard it is.

**The branch order inside section 4.5's case 2 is also worth stating exactly** [V the same
`else` arm]: a PIM control packet goes to PIM-SM; otherwise a group this router is itself a
registered member of goes **up to the higher layer** (this is how HSRP-style control traffic
reaches its process on a router); otherwise the datagram goes to the multicast routing child.

### 29.2 A multicast datagram's TTL is never decremented on this path

`ip_rte_datagram_route` decrements the TTL only for a packet **from the lower layer** and only
when it is **not** being delivered to the higher layer; a packet from a child process is never
decremented at all [V `ip_rte_support.ex.c`, the `PACKET FROM LOWER LAYER - TTL CHECK` block and
the `IpC_Pk_Instrm_Child` test above it].

Every multicast datagram from the wire is delivered to the higher layer (section 29.1), and every
copy PIM-SM forwards comes back as a child packet. So a multicast datagram's TTL is never
decremented anywhere on the multicast path, and nothing bounds how many times one datagram may
cross the same segment.

That matters for acceptance test 41's topology C. "One segment carrying R1 and R2, both with a
route to a source behind R1, and a receiver host on the segment" gives the router that is the DR
on the segment an incoming interface *and* an outgoing interface on that same segment (its RPF
towards the RP points across it, and IGMP puts its oif on it), and the RP's own (\*,G) entry has
`in_intf = OPC_INT_UNDEF`, which accepts a datagram from any interface. Each copy therefore comes
back and is forwarded again, for ever. Acceptance test 41 as worded ("the receiver receives each
datagram **exactly twice**") is not reachable in that topology.

It is not reachable in any topology built purely from PIM-SM's own actions either: two routers can
only both hold an oif on one segment if one of them learned it from IGMP (which only the DR does)
and the other from a Join received on that segment (which requires the sender's RPF to point
across it, i.e. the same loop). So our test for 41 builds the second forwarder's downstream oif
through the route-table API -- exactly the record a Join would have installed -- in a topology
whose two forwarders have disjoint incoming interfaces, and then pins the duplicate delivery and
the RPF-check discard of each other's copy. The property under test, "no Assert, so both
forward", is unchanged.

### 29.3 With `IGMP Sim Efficiency` enabled a leave still emits one group-specific query

Section 12.2 and acceptance test 15 say that a leave with simulation efficiency on "removes the
group immediately -- no last-member query at all" and that R sends **0** group-specific queries.
The exit executive does destroy the child in that event, but the FSM then still evaluates the
`MEMBERS PRESENT` transition conditions, `LEAVE_RECVD` is true, and the `LEAVE_RECVD` state's
enter executive runs: it restarts the group timer with `timer*`, starts the retransmit timer and
**sends one group-specific query** [V `ip_igmp_rte_grp.pr.c`: the `state1_exit_exec` block calls
`ip_igmp_rte_grp_destroy_self` and is followed by the unconditional `FSM_INIT_COND (REPORT_RECVD)`
/ `FSM_TEST_COND (LEAVE_RECVD)` / `FSM_TRANSIT_SWITCH` sequence]. `op_pro_destroy` on self takes
effect when the invocation returns, so nothing stops that transition.

So the corrected expectation is **exactly one** group-specific query, at the moment of the leave,
and the two timers that transition starts are delivered to a process that no longer exists and are
dropped. Our acceptance test 15 pins that.

### 29.4 The invoke-mode naming, which every executive depends on

Sections 10.2, 11.2, 12.2, 15.3 and 15.7 describe the two ways a process is entered as "invoked
directly by the kernel" and "invoked indirectly (by the parent IP process)". Those words match the
reference constants exactly, and an earlier revision of this correction had them inverted:
`op_pro_invoker` reports `OPC_PROINV_DIRECT` when the Simulation Kernel delivered the interrupt and
`OPC_PROINV_INDIRECT` when another process called `op_pro_invoke`. [V five independent places in
the installation: `ip_igmp_host.pr.c`'s `if (invmode == OPC_PROINV_DIRECT)` carries the comment
"invoked by the kernel (direct invocation)" and its `else if (invmode == OPC_PROINV_INDIRECT)`
carries "invoked by the parent (IP) process (indirect invocation)"; `ip_igmp_rte_intf.pr.c` defines
its start-self-interrupt macro as `(invmode == OPC_PROINV_DIRECT)`; `ip_igmp_rte_grp.pr.c` and
`ip_pim_sm.pr.c` read the same way; and `ip_dispatch.pr.c`, which a child reaches **through**
`op_pro_invoke`, defines its child-invocation macro as `(invoke_mode == OPC_PROINV_INDIRECT)`]

The trap is that `netlab::process`'s enumerator names are the reverse of the reference constant
names: it delivers a kernel interrupt as `InvokeMode::Indirect` and an `op_pro_invoke` as
`InvokeMode::Direct`.

| the spec's words | the reference constant | `netlab::process` |
|---|---|---|
| "invoked directly by the kernel" (a self interrupt, the start interrupt) | `OPC_PROINV_DIRECT` | `InvokeMode::Indirect` |
| "invoked indirectly, by the parent" (IP hands over a packet, IGMP notifies PIM) | `OPC_PROINV_INDIRECT` | `InvokeMode::Direct` |

`woken_by_kernel()` and `invoked_by_parent()` in `netlab/multicast/igmp.hpp` are written against
`netlab::process`'s own enumerators, which is why this module behaves correctly either way; the
spec's table is what was wrong. The KP-layer aliases in
`sim/modules/process/include/netlab/process/kp.hpp`, `OPC_PROINV_DIRECT = InvokeMode::Direct` and
`OPC_PROINV_INDIRECT = InvokeMode::Indirect`, therefore give the OPNET-named constants the opposite
meaning to OPNET's, so a model written in the OPNET idiom is silently backwards. That is a defect
of the `process` module, not of this one, and is raised there rather than worked around here (see
the open items of `sim/docs/multicast.md`); once the aliases are swapped, `woken_by_kernel()`
becomes `invoke_mode() == OPC_PROINV_DIRECT`.

### 29.5 Where the code lives, and the root process

Section 25.1 names the module `sim/modules/mcast`. It is `sim/modules/multicast`, library
`netlab_multicast`, namespace `netlab::multicast`.

Section 25.1 also puts the five process models under `ip_dispatch`. They are children of their own
root process `ip_mcast_dispatch` instead, which does exactly the work `ip_dispatch` does on the
multicast path and nothing else (the start-time draw and its clamp, the child creation order, the
well-known group registrations, the application join/leave path, the three-way split of an
arriving datagram, the multicast branch of the forwarding decision, the registration list and the
four IP multicast statistics). Reproducing the real structure would mean rewriting
`sim/modules/ip`'s root process, which this module may not do; adopting it later is a matter of
calling the same functions from there. The module's interface streams are indexed by the
interface-table index and the stream one past the last interface is the higher layer.

### 29.6 `ip_rte_req_v4` really does carry `mcast_type`

Section 7.1 lists `mcast_type` (default `OPC_INT_UNDEF`) and our `ip` module's format definition
omitted it, so an application join could not be expressed. The real ICI declares, in this order:
`multicast_major_port`, `multicast_group_address`, `type` (default 0), `RSVP Packet Route Info`,
`RSVP Traffic Control Request`, `multicast_minor_port`, `mcast_type` (default `OPC_INT_UNDEF`),
`multicast_application_port` (default −1), `out_intf_index` (default −50), `src_mac_addr`
(default −1) [V `ip/ip_rte_req_v4.ic.m` strings, which encode each attribute as
`name@type@default@`]. The attribute is added to `sim/modules/ip` in its real position; the two
RSVP structures stay out of scope.

### 29.7 Our rule for the N registrations of one `IGMP Router.*` statistic name (closes 28.5)

Section 13.1 flags that a router with N IGMP interfaces registers the same local statistic name N
times and that what the reference collector does with that was not determined. Our rule:
`op_stat_reg` is idempotent in (name, dimension index, scope), so the N registrations return **one
handle and one series per module**, and every interface process and every per-group child writes
into it. A two-interface router's `IGMP Router.IGMP Traffic Sent (packets/sec)` therefore counts
the queries of both interfaces, which is the only reading under which the samples add up to the
hand-counted traffic.

### 29.8 Routing convergence

Section 20.3's facility is the OMS convergence service, which `sim/modules/results` does not have
(section 25.3 lists it as required and shared with OSPF/RIP/BGP). Until it exists:

- the dimension index of a group is assigned **per node, in first-seen order**, and never
  renumbered -- deterministic, because a node's own event order is;
- `PIM-SM.Router Convergence Activity` gets one "1 then 0" sample per table change, at the time of
  the change, for all eight trigger sites of section 20.3;
- `PIM-SM.Router Convergence Duration` is written once at end of simulation, as the span from the
  group's first table change to its last;
- the two network-wide series are left to the `results` module.

### 29.9 The group-to-RP hash

The first reading of this section said the reference evaluates the RFC 2362 formula in `double`,
with the intermediate products exact, and that a faithful implementation therefore needs `double`
or 128-bit arithmetic. That is wrong: the destination is a `double`, the expression is
`unsigned int` throughout, and only the final value is reduced. Section 17.4 now states that, and
our 64-bit computation reproduces it exactly.

It is also wrong -- as two independent reviewers of this module read it -- that the order of the
reductions is observable. The inner product's own modulus cannot change the result, for the reason
17.4 gives, and `tests/test_rp.cpp` checks it over 20,000 sampled inputs, half of them with bit 31
of the unreduced inner product set, which is the only place the readings could differ. The hash is
in any case reached only under the `rfc_bsr_priority` switch, because the reference's own
tie-break computes both hash values from the same RP address (defect 26.3b).

### 29.10 Two acceptance tests need the join away from a query

Acceptance test 10 expects the two unsolicited reports at `t = 20` and "exactly `t = 30`", and
test 13 expects exactly one report after the `t = 80` query. Both hold only when no query shares
the group's single delay timer in between. With the default startup schedule the router's second
startup query is at `t = 20` -- the same instant as the join -- and section 10.5.1's rule then
reschedules the pending repeat to `20 + uniform(0, 1]` instead of leaving it at 30, so the second
report is not at 30 and the number of reports depends on the event order inside that instant. Our
tests join at `t = 40`, which is clear of the queries at 5, 20 and 80 and pins both numbers
exactly.

### 29.11 A failed node neither sends nor receives

Section 20.1 describes what `node_fail` does to PIM-SM's own state and says nothing about the
node's packet paths, because in the reference simulator the kernel disables every module of a
failed node. Without modelling that, a neighbour's Hello or a downstream router's periodic
Join/Prune rebuilds the state of a node that is supposed to be down, and acceptance test 42's
"**0** further Hellos, Join/Prunes or RPF updates are scheduled until recovery" is not observable.
Our root process therefore drops everything arriving at, and everything leaving, a failed node
until it recovers.

Dropping the datagram at the root is not enough on its own, because the IGMP models' own self
interrupts keep firing: an interface process still built its general query, still incremented its
counter and still wrote both `IGMP Router.IGMP Traffic Sent` series before handing the datagram to
a root process that discarded it, so every aggregate of a scenario with a node failure was out by
those samples. Measured before the fix, on a router and a host with a failure at t = 100 s: three
general queries and six statistic samples by t = 99 s, and six queries and twelve samples by
t = 300 s although the node was down for the whole interval. The three IGMP models therefore ask
whether the node is down before they build a message, write a statistic or notify PIM-SM of a
membership change, which is our stand-in for the kernel disabling the module. Two consequences are
worth stating, because the reference model has no failure code of its own to compare against:

* A periodic timer **re-arms** rather than being cancelled, so the process is querying again on
  its normal cadence once the node recovers, and a per-group membership timer that comes due while
  the node is down restarts its full `Group Membership Interval` rather than expiring the
  membership and notifying PIM-SM of a leave it could not have sent. PIM-SM's own node failure
  (section 20.1) does cancel and then restart its timers, so the two differ in which simulated
  instants the first message after recovery lands on.
* A one-shot host delay timer is **dropped**: it is the answer to a query that arrived before the
  failure, the query is long gone, and a failed node sends nothing. The unsolicited repeat count
  goes with it.

An application join or leave arriving at a failed node is refused for the same reason.

### 29.12 A control message's body belongs to its sender, not to its receivers

Section 6.4 describes the per-type body as a structure field holding a pointer, and the reference
model frees that structure in the receiver, once, because in OPNET a packet copy made for a second
receiver carries its own copy of the structure field's *pointer value* and the model never actually
reaches two receivers of one control message on one segment in its own regression scenarios.

Our `message` field holds a handle into `PimBodyStore`, and `op_pk_copy` copies the handle, so
every copy of one control datagram names one store entry. A receiver must therefore **never**
destroy it: IP multicast rides Ethernet BROADCAST (section 5.2), so a segment with three PIM
routers delivers three copies of each Hello and of each Join/Prune, and whichever station the
scheduler serves first would otherwise empty the message for the rest. Measured before the fix: a
3-router LAN where one router advertises `Hello Holdtime` 70 s recorded 70 s at the first receiver
and the hard-coded 105 s at the others, and a (*,G) Join addressed to a router sharing its segment
with one bystander built no state at all.

The body is therefore owned by the sending module for a bounded window: each module keeps a ring
of its `kMaxLiveBodiesPerModule` = 1024 most recent handles and evicts the oldest, which is also
what reclaims the bodies no receiver ever reads -- a Hello arriving at a host, which the membership
filter of section 5.1 destroys, or a Register dropped before its destination -- instead of
retaining one per control message for the whole run. A reader holds a `shared_ptr`, so an eviction
can never pull a body out from under it. The only early release left is `pim_body_set` replacing
the body of a packet the sender is still building.

Two guards went with it, because both turned a missing body into a plausible-looking message and so
hid the defect: the `holdtime = 105.0` initialiser in the Hello receiver (the reference model reads
the option straight out of the body with no fallback) and the silent drop when the Join/Prune
receiver found no body. Both now write a `PIM-SM Internal Error` log entry.

### 29.13 An oif refresh keeps the holdtime and the address of creation

Section 14.3 presents `oif_table_add` as "create or refresh", which reads as though a refresh
updates the record. It does not: the reference model writes `out_intf_addr` and `hold_time` only on
the creation branch, and its refresh branch sets `downstream_entry` and `last_update_time`, then
reschedules the expiry at the entry's **stored** `last_update_time + hold_time` while testing the
newly *passed* holdtime for infinity. [V `ip_pim_sm.pr.c`: the two assignments inside
`if (intf_found == OPC_FALSE)`, and the refresh branch's `ip_pim_sm_expire_time_get`, which is the
macro `last_update_time + hold_time` over the entry]

This is reachable because the two creation sites pass very different holdtimes: the IGMP
local-member path passes the infinite holdtime and the Join/Prune receiver passes the message's
(210 s by default). On a segment carrying both a receiver and a downstream PIM router, the
receiver's report creates the oif as infinite and the router's Join then refreshes it, which leaves
the record infinite -- so it stays installed for the run -- instead of giving it a 210 s deadline
measured from the refresh. `out_intf_addr` is assigned on creation whatever the caller is.

### 29.14 A deep-copied oif needs an expiry event of its own

Deviation 26.4b replaces the reference model's shared oif records with a deep copy. The timer half
of that deviation was missing: a copied record keeps its own `last_update_time` and its finite
`hold_time` but owned no pending event, and no caller armed one, so an oif inherited from the
(*,G) entry by a new (S,G) entry never expired and kept that entry -- and the replication onto a
branch nobody had joined -- alive for the rest of the run. `oif_list_copy` now takes the table and
arms every copied downstream record at its inherited deadline, which means the entry must already
be in the table when the copy is made (the event is keyed by `RteId`); all four callers were
reordered accordingly.

### 29.15 `PIM-SM Interval` is validated, like the RPF update period

Section 15.4's `sv_init` takes `interval` straight from the last `SPT Threshold Configuration`
row, and section 19.4/19.8 then pass it to `op_intrpt_schedule_self` twice: once when the first
datagram is counted and once per tick. Deviation 26.4j already refuses a non-positive RPF update
period for exactly this reason, and the same reasoning applies here: with `interval = 0` and a
threshold that is not `First Packet` the data-rate timer reschedules itself at the same simulated
instant for ever, with no diagnostic (measured: the run never ends).

So: `First Packet` keeps the first-packet path; anything else that is not a positive finite number
of seconds -- which includes the `Infinity` symbolic value section 19.8 lists for the attribute --
means **no data-rate timer**. Nothing is counted, neither `op_intrpt_schedule_self` call is made,
and a `PIM-SM Config Warning` naming the attribute is written. Datagrams are still forwarded; only
the rate measurement, and with it the rate-driven SPT switchover, is off. `Infinity` for
`PIM-SM Source Threshold` needs no special case: no finite measured rate exceeds it, which is how
the attribute's own help text says "never switch" is expressed.

### 29.16 `Last Member Query Count`'s router-wide default is the literal 2

Section 9.4's table said `Auto-Calculate` while its own verification paragraph counted "three
labelled and five unlabelled records", i.e. eight of the nine timers, and the one it left out was
this attribute. The binary settles it: the record at 0x9483d holds the default triple
(type = int, value = 2, label = nil), byte for byte the shape of `Robustness Variable`,
`Query Interval`, `Query Response Time`, `Querier Timeout` and `Last Member Query Interval`, while
the three that really default to the symbol hold (type = int, value = 0, label = `Auto-Calculate`).

The implementation followed the table, so with a router-wide `Robustness Variable` of 3 and every
other IGMP timer at its default it resolved the count to 3 and ran a 3 s last-member procedure with
three group-specific queries, where the reference keeps the count at 2, `timer*` at
(1000/1000) x 2 = 2 s and puts two queries on the wire. The `Auto-Calculate` resolution is kept for
when a user selects it explicitly.
