# Behaviour specification: IP multicast (IGMP, PIM-SM, the multicast route table) as implemented in OPNET Modeler 14.5

Status: implementation-ready behaviour spec, written from a clean-room study of the real
OPNET 14.5 standard model library (`/home/user/opnet_std/std/`, read-only). Nothing here is copied
from OPNET files: only names, numbers, orderings, field layouts and observable behaviour are
recorded, described in my own words. Every claim carries a tag:

- **[V `file`]** — verified: I read it in that file of the real installation and the note says what
  I saw.
- **[U]** — unverified: reasoning, or a gap I could not close. Section 24 lists every one of them
  with the reason.

The reader is an engineer who will implement IGMP and PIM-SM in C++23 on `netlab::process` without
ever looking at OPNET. Section 22 says how it plugs into our existing modules and names the
`op_*` KPs the process module still lacks. Section 23 is the numbered acceptance-test list.

Files inspected (all under `/home/user/opnet_std/std/`):
`ip/ip_igmp_host.pr.c`, `ip/ip_igmp_host.pr.m`, `ip/ip_igmp_rte_intf.pr.c`,
`ip/ip_igmp_rte_intf.pr.m`, `ip/ip_igmp_rte_grp.pr.c`, `ip/ip_igmp_rte_grp.pr.m`,
`ip/ip_igmp_support.ex.c`, `ip/ip_igmp.pk.m`, `ip/ip_pim_sm.pr.c`, `ip/ip_pim_sm.pr.m`,
`ip/ip_pim_sm_support.ex.c`, `ip/ip_pim_sm.pk.m`, `ip/ip_mcast_support.ex.c`,
`ip/ip_mcast_custom_rte_table.ex.c`, `ip/ip_custom_mrp.pr.c`, `ip/ip_custom_mrp.pr.m`,
`ip/ip_dispatch.pr.c`, `ip/ip_dispatch.pr.m`, `ip/ip_rte_support.ex.c`, `ip/ip_arp_v4.pr.c`,
`ip/ip_rte_req_v4.ic.m`, `ip/ip_rte_ind_v4.ic.m`, `applications/gna_clsvr_mgr.pr.c`,
`include/ip_igmp_support.h`, `include/ip_pim_sm_support.h`, `include/ip_mcast_support.h`,
`include/ip_mcast_custom_rte_table.h`, `include/ip_rte_v4.h`, `include/ip_cmn_rte_table.h`,
`include/ip_addr_v4.h`, `include/ip_support.h`.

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
26. Deliberate simplifications and deviations from the RFCs
27. Acceptance tests our C++ implementation must pass
28. What I could NOT verify, and why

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
  class D; otherwise appends the record if an *equal* record is not already present. Duplicates are
  therefore impossible but the list is append-ordered and linearly searched. [V
  `ip_mcast_support.ex.c` `Inet_Address_Multicast_Register`]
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
    log "a multicast router cannot join or leave a group"; ignore     # see 26.1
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
if the packet came from the higher layer or from a child process:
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
| 4 | Bootstrap | declared only — see 17.3 |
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
the exact arithmetic is in section 19.7, and the resulting sizes are:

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
implementation must not copy either bug; see 26.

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
| `Querier Timeout` | seconds | **120** [U, see 28.2] | `Same as Router-Wide Setting` | `Robustness × Query Interval + Query Response Time / 2` |
| `Startup Query Interval` | seconds | `Auto-Calculate` | `Same as Router-Wide Setting` | `Query Interval / 4` |
| `Startup Query Count` | — | `Auto-Calculate` | `Same as Router-Wide Setting` | `Robustness Variable` |
| `Last Member Query Interval` | **milliseconds** | **1000** | `Same as Router-Wide Setting` | — |
| `Last Member Query Count` | — | `Auto-Calculate` | `Same as Router-Wide Setting` | `Robustness Variable` |
| `Group Membership Interval` | seconds | `Auto-Calculate` | `Same as Router-Wide Setting` | `Robustness × Query Interval + Query Response Time` |

[V `ip_dispatch.pr.m`: names, units, symbolic values and help texts from `strings`; the numeric
defaults 2, 60, 10, 1000 and 120 read directly out of the binary attribute records
(`0x02`, `0x3c`, `0x0a`, `0x3e8`, `0x78`); the auto-calculate formulas appear both in the help text
and, independently, as code in `ip_igmp_support.ex.c`]

With the defaults, the derived values a router actually uses are therefore:

| Derived value | Default | Formula verified in |
|---|---|---|
| Startup Query Interval | **15 s** | `ip_igmp_support.ex.c`: `(1/4) × Query Interval` |
| Startup Query Count | **2** | `ip_igmp_support.ex.c`: `= Robustness Variable` |
| Last Member Query Count | **2** | `ip_igmp_support.ex.c`: `= Robustness Variable` |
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
  robustness variable the same way as for every other timer; see deviation 26.2.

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

Six states, one of them the only blocking state. [V `ip_igmp_host.pr.c`, the FSM block read in
full]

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

The address comparison is a plain signed comparison of the two 32-bit addresses
(`ip_address_compare_fast` is `(int)(a − b)`). [V `include/ip_addr_v4.h`] Addresses above
`0x7fffffff` therefore compare as negative; with real IPv4 unicast interface addresses this does not
arise, but an implementation must either copy the signed comparison or document the difference.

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
group-specific query path (section 12.3), where it cancels out. We reproduce OPNET; see 26.3.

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
exit executive ends the simulation with "An invalid event has occurred." In particular a
**group-specific query received while in `CHECKING MEMBERS`** (i.e. a second query from the querier
while we are already querying) is fatal, and a **leave received while in `CHECKING MEMBERS`** is
fatal. [V both exit executives: they test for `Invalid` and call `ip_igmp_rte_grp_error`, and the
condition lists are as tabulated] This is a real robustness hole in the shipped model; see 26.4.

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

