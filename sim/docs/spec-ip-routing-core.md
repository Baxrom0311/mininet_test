# Behaviour specification: the IP routing core (common route table, routing CPUs, redistribution, policy) as implemented in OPNET Modeler 14.5

Status: implementation-ready behaviour spec, written from a clean-room study of the real OPNET
14.5 standard model library (`~/opnet_std/std/`, read-only). Nothing here is copied from OPNET
sources, headers, model files or documentation: what is recorded are facts — names, numeric
values, orderings, field layouts, formulas — and behaviour described in my own words. Every claim
carries a tag:

* **VERIFIED [file]** — I read it in that file of the installation and the text says what I saw.
* **UNVERIFIED** — reasoning, or a value whose definition lives outside the extracted library.

This document is the companion of [`spec-ip-icmp.md`](spec-ip-icmp.md). That spec covers the IP
data plane (forwarding pipeline, fragmentation, TTL, QoS, ICMP) and sketches the route table in
its section 13. **This spec is the control plane**: the part every routing protocol shares. Where
the two overlap, this one is the finer-grained of the two and supersedes it; section 23 lists the
places where I corrected or sharpened the earlier text.

Files inspected (all under `~/opnet_std/std/`):
`ip/ip_cmn_rte_table.ex.c` (route table, ~310 kB — the central file of this spec),
`ip/ip_rte_support.ex.c`, `ip/ip_rte_sup_v4.ex.c`, `ip/ip_rte_table_v4.ex.c`,
`ip/ip_rtab_sup_v4.ex.c`, `ip/ip_rte_map_support.ex.c`, `ip/ip_acl_support.ex.c`,
`ip/ip_ot_support.ex.c`, `ip/ip_notif_log_support.ex.c`,
`ip/ip_rte_central_cpu.pr.c`, `ip/ip_rte_central_cpu.pr.m`, `ip/ip_rte_distrib_cpu.pr.c`,
`ip/ip_rte_distrib_cpu.pr.m`, `ip/ip_rte_slot.pr.c`, `ip/ip_rte_slot.pr.m`, `ip/ip_rte_slot.ex.c`,
`ip/ip_dispatch.pr.c`, `ip/ip_dispatch.pr.m`,
`ip/ip_ext_route.ic.m`, `ip/ip_rte_req_v4.ic.m`, `ip/ip_rte_ind_v4.ic.m`,
`ip/ip_rte_table_import.ic.m`, `ip/ip_rte_slot.ic.m`,
`include/ip_cmn_rte_table.h`, `include/ip_rte_v4.h`, `include/ip_rte_support.h`,
`include/ip_rte_table_v4.h`, `include/ip_rte_map_support.h`, `include/ip_acl_support.h`,
`include/ip_rte_slot.h`, `include/ip_notif_log_support.h`, `include/dci_redistribution.h`,
`rip/rip_v3.pr.c`, `rip/rip_v3.pr.m`, `ospf/ospf_v2.pr.m`, `bgp/bgp.pr.m`, `eigrp/eigrp.pr.m`,
`igrp/igrp.pr.m`, `isis/isis.pr.m`, `inet/ethernet4_slip8_gtwy_adv.nd.m`.

Reading method: `.ex.c`, `.pr.c` and `.h` are plain text and were read directly. `.pr.m`, `.nd.m`
and `.ic.m` are binary model files; their attribute trees, symbol maps and defaults were recovered
by extracting printable runs (`python3` + a printable-run regex) and reading the resulting
sequences. In that encoding an attribute appears as: name, then the **default value**, then the
symbol-map entries (label, and for string symbols the value). Numeric symbol *values* are stored
binary and do not appear, so a numeric symbol map is recorded here by its labels only; every such
case is flagged.

Scope: the IPv4 control plane shared by all routing protocols — the common route table (FIB) with
its sources, distances, metrics, multipath, backups, defaults and resolution lists; static and
connected routes; interface up/down handling; the two routing-CPU process models and the slot
model; route redistribution (matrix, ICI, interrupt, metric translation); route maps, prefix
lists, access lists and the policy hooks; forwarding-table import/export; registry-based discovery
in both directions; the routing-core statistics, logs and attributes. Out of scope: the
per-protocol machinery of RIP/OSPF/BGP/EIGRP/IS-IS (each gets its own spec), multicast route
tables, VRF/VPN, MPLS label bindings, IPv6 specifics beyond the parts the shared code treats
uniformly, MANET.

---------------------------------------------------------------------------------------------------

## Table of contents

1. What runs where: module and process inventory of the routing core
2. Identity: routing process ids, protocol codes, normalisation
3. Registry: what IP publishes, what a protocol publishes, how each finds the other
4. Protocol start-up: wake-up interrupts and the initialisation barrier
5. The interface table as the control plane sees it
6. Common route table: data model
7. Route installation (`Entry_Add`) — full algorithm
8. Route withdrawal and backup promotion
9. Lookup, longest prefix match, multipath selection, destination cache, recursive resolution
10. Default routes, gateway of last resort, default networks
11. Static routes and the resolved/unresolved lists
12. Connected and local routes; interface and link events
13. Route redistribution: matrix, interrupt, ICI, algorithm
14. Metric translation per protocol pair and the redistribution filters
15. Route maps, prefix lists, access lists, policy routing
16. Forwarding-table export and import
17. The routing CPUs: `ip_rte_central_cpu`, `ip_rte_distrib_cpu`, `ip_rte_slot`
18. Attribute trees of the routing core, with exact names and defaults
19. Statistics of the routing core
20. Simulation-log messages of the routing core
21. Constants, timers and formulas — one table
22. Deliberate simplifications versus the RFCs and versus Cisco behaviour
23. Corrections and sharpenings relative to `spec-ip-icmp.md`
24. How this plugs into our modules; what `sim/modules/ip` must gain; missing `op_*` KPs
25. Acceptance tests an implementation must pass
26. What I could not verify, and why

---------------------------------------------------------------------------------------------------

## 1. What runs where: module and process inventory of the routing core

The routing core is not a process. It is a **library of support code that lives in the IP module's
shared memory** plus **three process models that model forwarding-CPU delay**. The control-plane
state (route table, static table, interface table, redistribution matrix, policy tables) is owned
by the root IP process `ip_dispatch` and reached by every other process — children of IP and the
routing-protocol modules of the same node — through pointers published in the process registry.
VERIFIED [ip_dispatch.pr.c; ip_cmn_rte_table.ex.c; rip_v3.pr.c].

| Entity | Kind | Lives in | Role in the routing core |
|---|---|---|---|
| `ip_dispatch` | process model | the `ip` processor module, one per node | creates the common route table and the static route table, builds the interface table, inserts connected/local/static/default routes, publishes the registry records, wakes the routing protocols, handles failure/recovery, exports/imports the table |
| route-table package | support code (`ip_cmn_rte_table.ex.c`) | IP module memory | the FIB itself: add/delete/update/lookup, backups, defaults, multipath, redistribution engine, route-table statistics |
| static-table package | support code (`ip_rte_table_v4.ex.c`, `ip_rtab_sup_v4.ex.c`) | IP module memory | parses `Static Routing Table`, keeps resolved/unresolved lists, offers an install procedure so a static route can be reinstalled |
| policy package | support code (`ip_rte_map_support.ex.c`, `ip_acl_support.ex.c`) | IP module memory | route maps, prefix lists, standard/extended ACLs, AS-path and community lists, policy routing on packets |
| `ip_rte_central_cpu` | process model | child of `ip_dispatch` when `Processing Scheme` = Central Processing | models one forwarding CPU with one memory buffer; takes over every interface stream interrupt |
| `ip_rte_distrib_cpu` | process model | child of `ip_dispatch` when `Processing Scheme` = Slot Based Processing | models the backplane CPU; creates one `ip_rte_slot` child per populated slot |
| `ip_rte_slot` | process model | child of `ip_rte_distrib_cpu`, one per slot with at least one connected interface | models one line-card CPU with an incoming and an outgoing buffer |
| routing protocols (`rip_v3`, `ospf_v2`, `bgp`, `eigrp`, `igrp`, `isis`, `rip_ng`) | process models in their **own** modules of the same node | — | clients: they discover IP, read its interface table, install and withdraw routes, and receive redistribution interrupts |

Three properties of this arrangement matter for an implementation:

1. **One table per node, shared by reference.** There is exactly one common route table per node
   for the main forwarding table (plus one per VRF, out of scope). Protocols do not own copies;
   they call the table's API and the table calls back into them. VERIFIED [ip_cmn_rte_table.ex.c,
   the table-create function is called once by the IP root; ip_dispatch.pr.c publishes the pointer
   as the registry attribute `ip route table`].
2. **The table drives the protocols, not only the other way round.** Two callbacks go from the
   table into a protocol: the **install procedure** (used to promote a backup route, section 8)
   and the **redistribution interrupt** (section 13). VERIFIED [ip_cmn_rte_table.ex.c].
3. **Everything the protocols do happens after a barrier.** Connected and static routes exist
   before the first protocol runs, because `ip_dispatch` advances through self-interrupt phases at
   time 0 and wakes the protocols only in the last one. VERIFIED [ip_dispatch.pr.c; the phase
   structure is spec-ip-icmp 6.1–6.5].

---------------------------------------------------------------------------------------------------

## 2. Identity: routing process ids, protocol codes, normalisation

### 2.1 Protocol codes

Every route in the table is owned by a *routing process*, identified by a 64-bit value: the
protocol code in the high 32 bits, the process/AS number in the low 32 bits.
VERIFIED [ip_cmn_rte_table.h, the routing-process-id type is an unsigned 64-bit integer and the
composing macro shifts the protocol left by 32 and ORs the AS number].

| Code | Protocol | Notes |
|---:|---|---|
| −1 | invalid | the "no protocol" sentinel, used for *removed protocol* arguments |
| 0 | Directly Connected | printed as `Direct` |
| 1 | OSPF | multiple processes supported (AS number = process index) |
| 2 | RIP | single process |
| 3 | IGRP | single process |
| 4 | BGP | single process |
| 5 | EIGRP | multiple processes supported (AS number) |
| 6 | IS-IS | process identifier is a string, mapped to an integer through a hash table |
| 7 | Static | |
| 8 | External EIGRP | printed `EXT_EIGRP`; normalises to EIGRP |
| 9 | IBGP | printed `IBGP`; normalises to BGP |
| 10 | Default | the "default network" pseudo-source (section 10.4) |
| 11 | RIPng | |
| 12 | TORA | MANET |
| 13 | AODV | MANET |
| 14 | OLSR | MANET |
| 15 | Mobile IP | |
| 16 | LDP | |
| 17 | Custom | the generic form of every registered custom protocol |
| 18 | Local | the hidden /32 host route of an interface address |
| 19 | HAIPE | |
| 20 | (count) | one past the last standard code |
| ≥ 100 | custom protocols | allocated in registration order from 100 upwards |

VERIFIED [ip_cmn_rte_table.h, the protocol enum, the custom base constant 100, and the name array
`{"Direct","OSPF","RIP","IGRP","BGP","EIGRP","IS-IS","Static","EXT_EIGRP","IBGP","Default",
"RIPng","TORA","AODV","OLSR","Mobile IP","LDP","Custom","Local","HAIPE"}` in
ip_cmn_rte_table.ex.c].

The single-process protocols pass 0 as the AS number (the constant means "ignore multiple
processes"). VERIFIED [ip_cmn_rte_table.h; rip_v3.pr.c composes its id with that constant].

### 2.2 Normalisation

Two codes are *specific forms* and are folded to a *generic form* before the redistribution matrix
is consulted or a backup's install hook is looked up: External EIGRP (8) → EIGRP (5), IBGP (9) →
BGP (4). Any code ≥ 100 folds to Custom (17). Every other code maps to itself. The AS number is
preserved. VERIFIED [ip_cmn_rte_table.ex.c, the normalisation function].

Consequence an implementation must reproduce: a route owned by *External EIGRP* is redistributed
according to the rules configured for *EIGRP*, and an *IBGP* route is matched against the BGP row
of the matrix but is additionally filtered by the per-pair BGP redistribution type (section 13.6).

### 2.3 Custom protocol registration

A custom protocol registers by label; the package keeps a list of (label, id) pairs and hands out
ids from 100 upwards, returning the same id for a repeated label. A custom protocol's routes have
*restricted* table semantics: they are inserted only when the prefix is free, and they never enter
a backup list (sections 7 and 8). VERIFIED [ip_cmn_rte_table.ex.c, the registration, label→id and
id→label functions; the insertion and backup guards].

### 2.4 Name printing

`Direct` is printed for Directly Connected, except that the **convergence reason** strings
substitute the word `Local` for `Direct`. For OSPF the AS number is translated back into the
configured process tag and appended; EIGRP appends its AS number. Custom protocols print their
registered label. VERIFIED [ip_cmn_rte_table.ex.c, the protocol-name printer and the four
convergence-reason sites that replace `Direct` by `Local`].

---------------------------------------------------------------------------------------------------

## 3. Registry: what IP publishes, what a protocol publishes, how each finds the other

The process registry is a node-scoped (also network-scoped) set of records, one per registered
process, each carrying named typed attributes. Discovery is a query over (attribute, type, value)
pairs that returns the matching records. VERIFIED [rip_v3.pr.c, the register and discover calls;
ip_dispatch.pr.c, the attribute-set calls].

### 3.1 Record published by `ip_dispatch`

| Attribute | Type | Value |
|---|---|---|
| `protocol` | string | `ip` |
| `subnet` | objid | the subnet the node is in |
| `address` | pointer | the interface list |
| `interface information` | pointer | the interface-information attribute handle |
| `multicast address list` | pointer | — |
| `radio interface list` | pointer | — |
| `module objid` | objid | the `ip` module |
| `module data` | pointer | the whole shared module data block |
| `instrm from ip_encap` | integer | the input stream index from `ip_encap` |
| `gateway node` | string | `gateway`, **only on a router** |
| `ip route table` | pointer | the common route table, published in phase 2 |
| `routing information` | pointer | the **static** table's `{table handle, install proc}` record |

VERIFIED [ip_dispatch.pr.c; the `ip route table` publication is immediately followed by the
multipath-threshold and load-balancing reads in the same block]. The last two are published later
than the rest: `ip route table` when the table is created in phase 2, `routing information` when
the static table has been parsed. VERIFIED [ip_dispatch.pr.c].

`gateway node` is how a client decides whether the node routes: `ip_encap` and every routing
protocol read it and treat its absence as "host". RIP additionally reads the IP process's state
variable `passive_rip` through the attribute-interface state-variable accessor and treats a
passive-RIP host as a gateway. VERIFIED [rip_v3.pr.c, the IP-discovery function: it fetches
`module data`, `module objid` and `gateway node` and then reads the named state variable from the
IP module].

### 3.2 Record published by a routing protocol

| Attribute | Type | Value |
|---|---|---|
| `protocol` | string | `rip`, `igrp`, `ospf`, `bgp`, `eigrp`, `isis`, `ripng` |
| `routing information` | pointer | a `{table handle, install proc, inet install proc}` record |
| (process-model name) | — | the record is created with the module's `process model` attribute |

VERIFIED [rip_v3.pr.c: registers with `protocol` = `rip` at its first invocation and sets
`routing information` after building its route table]. For protocols that support several
processes the attribute name carries the process number: the route table looks a backup's install
hook up under `routing information <n>` **in quotes** for OSPF and EIGRP, and under plain
`routing information` for RIP, IGRP, BGP, IS-IS, RIPng and Static. VERIFIED
[ip_cmn_rte_table.ex.c, the backup-promotion switch builds the string `"routing information %d"`
including the quote characters for OSPF and EIGRP].

That quoting detail is load-bearing: the attribute name OSPF must publish is literally
`"routing information 0"` with the quotes included in the name. UNVERIFIED whether OSPF publishes
it with quotes (I did not read the OSPF publication site); the lookup side is VERIFIED.

### 3.3 The install-procedure record

```
RouteInfo {
    table_handle        // opaque: the protocol's own route table(s)
    install_proc        // (dest_index, table_handle, cmn_table, dest_v4, mask_v4) -> status
    inet_install_proc   // (table_handle, cmn_table, dest_prefix) -> status
}
```
VERIFIED [ip_cmn_rte_table.h, the record type and the two procedure typedefs; a creator function
allocates it]. Which of the two is called is fixed per protocol: Static, RIPng, BGP, IS-IS and
OSPF are called through the *prefix* form; RIP, IGRP, EIGRP and anything else through the
*classful* form, which additionally receives a "fast address" index of the destination network.
VERIFIED [ip_cmn_rte_table.ex.c, the backup-promotion branch].

### 3.4 Table-side registration of a routing process

Besides the registry, a protocol must register itself **with the route table**: `(routeproc_id,
process handle)` pairs are kept in a vector sorted by ascending routeproc id, so that the
redistribution engine can walk "every routing process of this node" in a deterministic order and
can map an id to a process handle. VERIFIED [ip_cmn_rte_table.ex.c, the install-routing-process
function inserts into the vector at the first position whose id is greater].

**Determinism note for our implementation:** this sorted-by-id vector is the only ordering the
redistribution engine has. Reproducing the order exactly reproduces the order in which several
protocols of one node receive redistribution interrupts.

### 3.5 Discovery contract (both directions)

* A protocol finds IP: discover in *this node* the records with `protocol` = `ip`. Exactly one
  must match; zero or several is a fatal configuration error that writes a log entry and ends the
  simulation. VERIFIED [rip_v3.pr.c, both the IP discovery and the analogous UDP discovery end the
  simulation when the match count is not 1].
* IP finds a protocol: discover in this node the record with `protocol` equal to the protocol's
  name, to send the wake-up interrupt (section 4). VERIFIED [ip_dispatch.pr.c].
* The table finds a protocol's install hook: through the protocol's **registry record** (section
  3.2), not through the table's own process vector. VERIFIED [ip_cmn_rte_table.ex.c; the module
  data holds a struct of per-protocol registry handles used for exactly this].

---------------------------------------------------------------------------------------------------

## 4. Protocol start-up: wake-up interrupts and the initialisation barrier

`ip_dispatch` advances through initialisation phases by scheduling self-interrupts at the current
time, so that *all* IP modules in the network finish phase *k* before any begins phase *k+1*.
VERIFIED [ip_dispatch.pr.c; detailed as spec-ip-icmp 6.1–6.4].

Order of the facts that matter to the control plane, all at simulation time 0:

1. **Phase 2** (`wait_2` exit): the interface table is built; the common route table and the
   static route table are created; `ip route table` is published; on a router the
   `Multipath Routes Threshold` and `Load Balancing Options` attributes are read into the table;
   the routing protocols are woken. VERIFIED [ip_dispatch.pr.c].
2. **Waking**: for every protocol bit set on at least one interface, scanned from bit 5 down to
   bit 0 — IS-IS(5), EIGRP(4), BGP(3), OSPF(2), IGRP(1), RIP(0) — find the single process
   registered under that protocol's name and schedule a **remote interrupt** to its module at the
   current time with code **0** ("operate") or **1** ("stall: the forwarding table will be
   imported"). RIPng shares the RIP module. Custom protocol labels are woken the same way.
   VERIFIED [ip_dispatch.pr.c; the bit layout is in ip_rte_v4.h: RIP 1<<0, IGRP 1<<1, OSPF 1<<2,
   BGP 1<<3, EIGRP 1<<4, IS-IS 1<<5, RIPng 1<<6, Static 1<<7, DSR 1<<8, TORA 1<<9, AODV 1<<10,
   OLSR 1<<11].
3. **Next phase** (`cmn_rte_tbl` → `init_too`): connected and local routes are inserted; on a host
   the `Default Route` attribute is processed; on a router (and a MANET host) the
   `Static Routing Table` is parsed and the `routing information` registry attribute of the static
   table is published; default networks are parsed; the ICMP child is created; if the simulation
   attribute says *Import*, the forwarding table is imported from the output-table file.
   VERIFIED [ip_dispatch.pr.c].

So the wake-up interrupt is *scheduled* during phase 2 while the connected routes are inserted in
a later phase of the same instant. VERIFIED [ip_dispatch.pr.c] that the wake-up is scheduled in
phase 2 and that connected routes are inserted in the following phase. UNVERIFIED which of the two
the kernel delivers first; both are at the same simulation time, so the order is decided by the
kernel's event ordering. An implementation must pick one order and state it; section 25 test 2
pins down the order we choose (connected routes first).

Second wake-up path: after the whole route table has been seeded, the IP root calls the table's
"redistribute everything" entry point once per router, which walks both address-family trees and
issues an `UPDATE_DIRECT` redistribution for every entry present. VERIFIED
[ip_cmn_rte_table.ex.c, the whole-table redistribute function, which loops over the two trees and
redistributes each entry with the direct-update type and an invalid removed protocol; its comment
says it is invoked once per router node by the IP model].

Note a defect in that function worth reproducing or deliberately fixing: when a tree is absent the
loop leaves the **whole function** instead of skipping that iteration. Because the IPv4 tree is
index 0 and IPv6 index 1, an IPv4-only node redistributes its IPv4 entries and then exits
normally; an **IPv6-only** node (no IPv4 tree at index 0) exits before redistributing anything.
VERIFIED [ip_cmn_rte_table.ex.c: inside the two-iteration loop, the nil-tree branch leaves the
function rather than the iteration]. Recorded as deviation 22.14.

---------------------------------------------------------------------------------------------------

## 5. The interface table as the control plane sees it

The data plane's view of the interface table is `spec-ip-icmp.md` 3.1. The control plane needs only
a subset, but it needs it exactly.

### 5.1 Fields of an interface record a routing protocol reads

| Field | Type | Meaning for the control plane |
|---|---|---|
| `inet_addr_range` | address + mask | the interface's primary prefix; the source of the connected route |
| `network_address` | IPv4 address | the *classful* (major) network of the interface address; used by the classful protocols and by default networks |
| `sec_addr_tbl_ptr` | table | secondary addresses; each one also produces a connected route |
| `unnumbered_info` | record | when present the interface borrows another interface's address; connected routes are **not** generated and next-hop checks are skipped |
| `full_name` | string | the interface name as written in configuration; this is how a static route names an output interface |
| `mtu` | int | bytes |
| `routing_protocols_lptr` | list of `IpT_Rte_Protocol` | which routing protocols run on this interface |
| `user_metrics` | {reliability, load, bandwidth (kbps), delay (units of 10 µs)} | the composite-metric inputs IGRP/EIGRP read |
| `load_bits`, `load_bps`, `avail_bw`, `delay`, `reliability` | double | live interface load, used by the composite metrics and by RSVP |
| `intf_index` | short | index into the interface table — **the handle used everywhere else** |
| `subintf_addr_index` | short | row of this sub-interface inside its physical interface |
| `phys_intf_info_ptr` | record | the physical interface: link status, slot number, the sub-interface array |
| `filter_info_ptr` | record | inbound/outbound ACL filters |
| `policy_routing_name` | string | the route map used for policy routing on packets arriving here |
| `flags` | uInt8 | bit 0 MANET, bit 1 IGMP, bit 2 multicast, bit 3 RSVP, bit 4 Mobile IP, bit 5 MSFC alt, bit 6 MSFC alt host LB |

VERIFIED [ip_rte_v4.h, the interface-information structure; the flag bits are the
`IPC_INTF_FLAG_*` macros, `(0x01 << 0)` … `(0x01 << 6)`].

### 5.2 The per-interface routing-protocol enumeration

`IpT_Rte_Protocol` is a *different* enumeration from the route-table protocol codes of section 2.
It is what the `Routing Protocol(s)` attribute of an interface maps to:

| Value | Symbol |
|---:|---|
| −99 | Default (take the value configured on the IP interface above) |
| −2 | Custom |
| −1 | None |
| 0 | RIP |
| 1 | IGRP |
| 2 | OSPF |
| 3 | BGP |
| 4 | EIGRP |
| 5 | IS-IS |
| 6 | Mobile IS-IS |
| 7 | DSR |
| 8 | TORA |
| 9 | AODV |
| 10 | OLSR |
| 11 | GRP |
| 12 | RIPng |
| 13 | OSPFv3 |
| 14 | Static |

VERIFIED [ip_rte_v4.h, the enumeration; only RIP's 0 and the −99/−2/−1 members carry explicit
values, the rest follow in the order printed above].

The conversion into a route-table protocol code is a plain switch: None → invalid(−1),
IGRP → 3, OSPF → 1, IS-IS → 6, BGP → 4, EIGRP → 5, RIP → 2, RIPng → 11, **everything else → Custom
(17)**. VERIFIED [ip_cmn_rte_table.ex.c, the interface-protocol-to-dynamic-protocol converter].
Note the asymmetry an implementation must copy: Static, OSPFv3, DSR, TORA, AODV, OLSR, GRP and
Mobile IS-IS all collapse to *Custom* in that direction even though the route-table enumeration has
distinct codes for several of them.

### 5.3 The node-wide routing-protocol bitmask

While the interface table is built, the IP root ORs one bit per protocol found on any interface
into a node-wide mask in module data:

| Bit | Mask value | Protocol |
|---:|---:|---|
| 0 | 0x001 | RIP |
| 1 | 0x002 | IGRP |
| 2 | 0x004 | OSPF |
| 3 | 0x008 | BGP |
| 4 | 0x010 | EIGRP |
| 5 | 0x020 | IS-IS |
| 6 | 0x040 | RIPng |
| 7 | 0x080 | Static |
| 8 | 0x100 | DSR |
| 9 | 0x200 | TORA |
| 10 | 0x400 | AODV |
| 11 | 0x800 | OLSR |

VERIFIED [ip_rte_v4.h, the `IPC_RTE_PROTO_*` macros as `(1<<n)`; ip_dispatch.pr.c ORs them while
scanning the interfaces, mapping both OSPF and OSPFv3 onto the OSPF bit and both IS-IS and
Mobile IS-IS onto the IS-IS bit]. BGP is special: the bit is also set unconditionally from the
node-level BGP configuration, not only from an interface. VERIFIED [ip_dispatch.pr.c, a separate
unconditional OR of the BGP bit outside the interface loop].

### 5.4 Pseudo-interface indices

Several negative "interface indices" are sentinels rather than table rows. The route table accepts
them and the forwarding engine interprets them:

| Value | Meaning |
|---:|---|
| −10 | Null0 (discard interface) |
| −20 | an LSP (MPLS label-switched path) |
| −30 | an LDP binding |
| −35 | MPLS 6PE |
| −40 | MPLS (the port info then carries an MPLS record instead of a name) |
| −50 | invalid / unspecified (also "no sub-interface", also "tunnel index not used") |
| −60 | all major ports (multicast) |

VERIFIED [ip_rte_support.h, the `IPC_INTF_TBL_INDEX_*`, `IPC_INTF_INDEX_INVALID` and
`IPC_MCAST_ALL_MAJOR_PORTS` macros].

### 5.5 Interface up/down as the control plane sees it

The physical interface carries `link_status`. The events are delivered to the IP root as observer
callbacks with codes −9001 link fail, −9002 link recover, −9003 node fail, −9004 node recover,
each with the index of the local interface on the failed link. On fail, the connected and local
routes of that physical interface **and of every sub-interface on it** are deleted from the common
route table, which runs the ordinary withdrawal path of section 8 (including backup promotion and
WITHDRAW redistribution). On recover they are re-inserted through the ordinary add path.
VERIFIED [spec-ip-icmp 13.9, re-checked against ip_dispatch.pr.c for this spec]. Routing protocols
are notified by the observer independently; the route table does not notify them of link events,
only of route changes.

---------------------------------------------------------------------------------------------------

## 6. Common route table: data model

### 6.1 The table object

| Field | Type | Meaning |
|---|---|---|
| `node_objid` | objid | owning node |
| `usage_threshold` | int | max next hops the forwarding engine may use; **−1 = unlimited** |
| `routeproc_vptr` | vector of {routeproc id, process handle} | every routing process of this node, sorted by ascending routeproc id |
| `redist_matrix_vptr` | vector of {routeproc id, list of redistribution targets} | the redistribution matrix, one row per routing process; same size as `routeproc_vptr` |
| `load_type` | enum | 0 = per-packet load balancing, 1 = per-destination |
| `ptree_ptr_array[2]` | Patricia trees | index 0 = IPv4 (32-bit keys), index 1 = IPv6 (128-bit keys); nil when that family is not active on the node |
| `num_entries` | int | total entries, both families |
| `update_stathandle[6]` | statistic handles | section 19 |
| `last_update_time` | double | seconds; set to the creation time, then stamped on every change |
| `convg_handle` | handle | key into the shared routing-convergence package |
| `gateway_of_last_resort` | entry\* | the winner among resolved default candidates (section 10) |
| `best_default_route` | entry\* | the best true 0/0 route among them |
| `resolved_default_routes` | list of entry\* | IPv4 only |
| `unresolved_default_routes` | list of entry\* | IPv4 only |
| `iprmd_ptr` | module data\* | back pointer to the node's IP module data |
| `dest_src_table` | binary hash table | the per-destination load-balancing cache |
| `dest_src_table_size` | int | its size |
| `vrf_table_ptr` | VRF\* | nil for the main table |

VERIFIED [ip_cmn_rte_table.h, the table structure].

### 6.2 Creation-time values

| Field | Initial value |
|---|---|
| IPv4 tree | created with 32-bit keys **iff** IPv4 is active on the node (the node has an IPv4 loopback interface) |
| IPv6 tree | created with 128-bit keys iff IPv6 is active |
| resolved/unresolved default lists | created iff IPv4 is active, else nil |
| `gateway_of_last_resort` | nil |
| `num_entries` | 0 |
| `usage_threshold` | **1** |
| `load_type` | per-packet |
| `last_update_time` | the current simulation time (0 in practice) |
| `dest_src_table` | nil, created lazily on the first per-destination lookup |

VERIFIED [ip_cmn_rte_table.ex.c, the table-create function]. The comment at the `usage_threshold`
assignment says the value 1 is there for the passive-RIP case; a router overwrites it immediately
from `Multipath Routes Threshold`. **Consequence to reproduce:** a *host* running passive RIP never
reads that attribute, so a host uses exactly one next hop per destination however many a protocol
installed.

`ip_rte_node_ipv4_active` is literally "the node has a first IPv4 loopback interface index that is
not −50"; the IPv6 variant is the same with the IPv6 loopback index. VERIFIED
[ip_rte_support.h, the two macros].

### 6.3 A route entry

| Field | Type | Notes |
|---|---|---|
| `dest_prefix` | address range (family, address, mask) | the only key |
| `route_src_proto` | 64-bit routeproc id | protocol << 32 \| AS/process number |
| `route_insert_time` | double (s) | set when created and on every replacement |
| `flags` | uInt16 | see 6.4 |
| `route_src_obj_ptr` | void\* | the owning protocol's own route object; for a directly connected route it points at **the route entry itself** so that route maps can match it |
| `admin_distance` | int | lower wins; `OPC_INT_INFINITY` is the poison value used during withdrawal |
| `next_hop_list` | list of next hops | insertion order, append at tail |
| `backup_list` | list of backups | kept sorted by ascending admin distance; nil until first used |

VERIFIED [ip_cmn_rte_table.h, the entry structure; ip_cmn_rte_table.ex.c, the replace function sets
`route_src_obj_ptr` to the entry itself for directly connected routes].

A next hop:

| Field | Type | Notes |
|---|---|---|
| `next_hop` | address | may be *invalid*: a route over a tunnel or Null0 |
| `route_insert_time` | double (s) | the time this hop was added |
| `route_metric` | int | the owning protocol's metric, as handed in |
| `table_key_lptr` | list | keys of the per-destination cache entries that currently point at this hop; nil until needed |
| `port_info` | {`intf_tbl_index` short, `minor_port` short, union{interface name, MPLS record}} | the output port |

A backup:

| Field | Type |
|---|---|
| `route_proto` | routeproc id |
| `admin_distance` | int |
| `route_src_obj_ptr` | void\* |

VERIFIED [ip_cmn_rte_table.h].

Note that a backup entry carries **no next hop and no metric**. Promotion therefore cannot
reconstruct the route from the backup; it must call the owning protocol back (section 8.3).

### 6.4 Entry flags

| Bit | Mask | Name | Set when |
|---:|---:|---|---|
| 0 | 0x01 | Default | this route is being used to resolve the next hop of a 0/0 route |
| 1 | 0x02 | Default network | this route is the route a *default network* resolves through |
| 2 | 0x04 | Static | this route is being used to resolve the next hop of a static route |
| 3 | 0x08 | Candidate default | the route is itself a default candidate (a 0/0 route, or a default-network route) |
| 4 | 0x10 | Don't display | the route must not appear in the object-tables (OT) output |

VERIFIED [ip_cmn_rte_table.h, the bit-position enumeration and the five mask/set/test macro pairs].

### 6.5 Add options

| Value | Name | Effect |
|---:|---|---|
| 0x00 | no option | the normal path: the next hop must be on a locally connected network, and the port info is corrected if it is not (section 7.1) |
| 0x01 | add indirect next hop | skip the local-connectivity check entirely; only the interface index is sanity-checked and a −50 index fails the add. Used by the MANET protocols, which route /32 prefixes between nodes that are not in a common subnet |

VERIFIED [ip_cmn_rte_table.h, the two option macros; ip_cmn_rte_table.ex.c, the two branches at the
top of the add function].

### 6.6 The public API of the table

Our implementation needs the same operation set, whatever the names:

| Operation | Arguments | Section |
|---|---|---|
| add (with options) | table, source object, prefix, next hop, port info, metric, protocol, admin distance, options | 7 |
| delete one next hop | table, prefix, next hop, protocol | 8.1 |
| delete the whole route | table, prefix, protocol | 8.2 |
| update | table, prefix, old next hop, protocol, new next hop, new port info, new metric, source object | 8.4 |
| exists (by distance) | table, prefix, admin distance | — |
| exists (fetch entry) | table, prefix, out entry | — |
| clear a whole family | table, family | — |
| lookup | table, destination, out next hop / port info / protocol / entry, destination+source fast addresses, lookup index | 9 |
| recursive lookup | same without lookup index | 9.5 |
| add a static route | table, static table, prefix, next hop, port info, admin distance | 11 |
| add a default network | table, network address | 10.4 |
| number of entries / access by index | table, index, family | — |
| hop count / hop get / cost get / least cost | entry (+hop index) | 9.3 |
| install a routing process | table, routeproc id, process handle | 3.4 |
| install a redistribution-matrix entry | table, destination routeproc, source routeproc, metric, BGP redistribution type, address family, route-map entry | 13.2 |
| normalise a routeproc id | id | 2.2 |
| redistribute the whole table | table | 4 |
| register a custom protocol | label → id | 2.3 |

VERIFIED [ip_cmn_rte_table.h, the function declarations]. The IPv4-only forms are macros over the
address-family-generic forms, so there is exactly one implementation per operation.

---------------------------------------------------------------------------------------------------

## 7. Route installation — full algorithm

This is the single most important algorithm of the routing core. All of it is VERIFIED
[ip_cmn_rte_table.ex.c, the entry-add function with options, read end to end].

```
add(table, src_obj, prefix, next_hop, port_info, metric, proto, admin_distance, options):
    lock(table)                                  # one spinlock per table
    if not prefix_valid(prefix) or table.tree[family(prefix)] is nil:
        unlock; return FAILURE                   # also logged under the table's trace tag
    if options has no INDIRECT_NEXTHOP:
        port_info = verify_port_info(table, prefix, next_hop, port_info, proto)   # 7.1
    else:
        if interface_index(port_info) == -50: unlock; return FAILURE

    family = family(prefix)
    tree   = table.tree[family]
    proto_code = proto >> 32

    # --- 1. IPv4 default routes never enter the tree ---
    if mask_len(prefix) == 0 and family == IPv4 and table is not a VRF:
        default_route_add(table, src_obj, next_hop, port_info, metric, proto, admin_distance)
        unlock; return SUCCESS                   # section 10

    # --- 2. custom protocols: insert only into a free prefix ---
    if proto_code >= 100 or proto_code == DEFAULT(10):
        new = tree.add_keep_existing(prefix)      # returns the existing entry if any
        if existing: unlock; return FAILURE
        goto CREATE

    # --- 3. a standard protocol ---
    new = tree.add_keep_existing(prefix)          # -> (new_slot, existing_entry_or_nil)
    if existing is nil: goto CREATE

    cur = existing
    if cur.admin_distance == admin_distance and cur.route_src_proto == proto:
        # CASE 2: same owner, another path
        next_hop_append(cur, next_hop, metric, port_info)      # appends at the TAIL
        cur.route_src_obj_ptr = src_obj
        stamp_last_update(table, "Added <proto> route to destination <prefix>.")
        redist_type = UPDATE_DIRECT if proto_of(cur) == DIRECT else UPDATE
        redistribute(table, cur, redist_type, removed_proto = INVALID)
        if cur has DEFAULT_NETWORK flag: default_network_route_update(table, cur)
        unlock; return SUCCESS

    elif cur.admin_distance > admin_distance:
        # CASE 3: the new route is better
        if cur.admin_distance != INFINITY:
            enter_backup(cur, cur.route_src_proto, cur.admin_distance, cur.route_src_obj_ptr)
        if (cur.admin_distance == INFINITY and proto_code == DIRECT) or proto_code != DIRECT:
            removed_proto = cur.route_src_proto
        else:
            removed_proto = INVALID
        entry_replace(table, src_obj, prefix, next_hop, port_info, metric, proto,
                      admin_distance, cur)                      # 7.3
        stamp_last_update(table, "Added <proto> route to destination <prefix>")
        redist_type = UPDATE_DIRECT if proto_of(cur) == DIRECT else UPDATE
        redistribute(table, cur, redist_type, removed_proto)
        if cur has DEFAULT_NETWORK flag: default_network_route_update(table, cur)

    else:
        # CASE 4: the existing route is better, or equal distance from another protocol
        enter_backup(cur, proto, admin_distance, src_obj)
        if port_info carries MPLS info: free it
        if proto_of(cur) == DIRECT:
            # the new protocol's route to a connected network must still be
            # offered to the redistribution engine
            redistribute(table, cur, UPDATE_DIRECT, removed_proto = INVALID)
    unlock; return SUCCESS

CREATE:
    table.num_entries += 1
    stamp_last_update(table, "Added <proto> route to destination <prefix>")
    entry = entry_create(prefix, proto, admin_distance, src_obj)
    next_hop_append(entry, next_hop, metric, port_info)
    tree_slot.src_obj = entry
    if proto_code != LOCAL(18):
        write Route Table.Number of Route Additions = 1
        write Route Table.Total Number of Updates   = 1
        write Route Table.Size (number of entries)  = table.num_entries
    redistribute(table, entry, ADD, removed_proto = INVALID)
    unresolved_routes_check(table, family, entry)               # 10.5, 11.3
    unlock; return SUCCESS
```

Six consequences an implementation must get right, each of them observable:

1. **The order of the four cases is by (admin distance, protocol identity), never by metric.**
   A second route from the same owner at the same distance *always* becomes an extra next hop,
   whatever its metric. There is no "worse metric, ignore it" branch, and no pruning of a
   higher-metric hop when a lower-metric hop arrives. Unequal-cost multipath is therefore the
   default behaviour of the table, and it is the *protocol's* job not to offer paths it does not
   want load-balanced. VERIFIED [ip_cmn_rte_table.ex.c: the next-hop append function stores
   address, time, metric and port info and inserts at the list tail, with no comparison at all].
2. **"Same owner" means the same 64-bit routeproc id *and* the same admin distance.** Two OSPF
   processes, or internal and external EIGRP (distances 90 and 170), are different owners.
3. **An entry whose distance is infinity is being withdrawn** (section 8.3) and is never pushed to
   the backup list again, which is what stops a withdrawal from looping.
4. **A directly connected route is never entered into the backup list** (and neither is any custom
   protocol's route). VERIFIED [ip_cmn_rte_table.ex.c, the guard at the top of the backup-insert
   function returns false for protocol code ≥ 100 and for Directly Connected].
5. **The entry counter counts every entry, `Local` /32 routes included; only the three statistic
   writes are suppressed for `Local`.** VERIFIED [ip_cmn_rte_table.ex.c, the increment is outside
   the guard, the three writes inside it].
6. **A custom protocol cannot take a prefix another protocol holds, and cannot add a second next
   hop to its own prefix** — the add simply fails. VERIFIED [ip_cmn_rte_table.ex.c, the custom
   branch].

### 7.1 Port-info verification and the local-connectivity rule

```
verify_port_info(table, prefix, next_hop, port_info, proto):
    idx = interface_index(port_info)
    if idx in {-10 Null0, -20 LSP, -40 MPLS, -30 LDP bind, -35 MPLS6PE} or next_hop invalid:
        accept unchanged
    elif idx != -50:                                  # an interface was named
        intf = interface(table, port_info)
        if intf is nil or (intf is numbered and next_hop not in any address range of intf):
            log "invalid port info" (section 20)
            port_info = local_network_lookup(next_hop)   # fix it to the interface that owns next_hop
    else:                                             # no interface named
        if next_hop IS inside one of this node's local networks:
            log "port info not specified in route" (section 20)
            port_info = that interface                # filled in by the lookup itself
```

VERIFIED [ip_cmn_rte_table.ex.c, the port-info verification function]. Note that in the last branch
the *lookup function itself* writes the corrected port info, so a route whose next hop is directly
connected always ends up with a real interface index even when the protocol forgot to supply one —
the log entry is the only visible difference. An unnumbered interface is exempt from the range
check.

### 7.2 Backup-list insertion

```
enter_backup(entry, proto, admin_distance, src_obj) -> bool "is now the best backup":
    if (proto >> 32) >= 100 or (proto >> 32) == DIRECT: return false   # not eligible
    b = {proto, admin_distance, src_obj}
    if entry.backup_list is nil:
        entry.backup_list = [b]; return true
    insert_position = 0
    for each existing in entry.backup_list:            # in list order
        if existing.route_proto == proto: return false   # already registered; b is dropped
        if existing.admin_distance < admin_distance: insert_position += 1
    insert(entry.backup_list, b, insert_position)
    return (insert_position == 0)
```

VERIFIED [ip_cmn_rte_table.ex.c, the backup-insert function]. Two details that matter:

* the list is kept in ascending admin-distance order, and an equal distance sorts **after** the
  existing entries (the counter increments only on a strict `<`), so among equal distances the
  earliest registration stays in front — a stable order, which is good news for determinism;
* a protocol can hold **at most one** backup per prefix; a second offer from the same routeproc id
  is silently discarded, even if its distance is lower. There is no "update the backup" path.

### 7.3 Replacement

```
entry_replace(table, src_obj, prefix, next_hop, port_info, metric, proto, distance, entry):
    for i in 0 .. hop_count(table, entry) - 1:         # note: hop_count is CAPPED, see below
        addr = hop_get(entry, 0)                       # always the head
        next_hop_delete(table, entry, addr)
    entry.route_src_proto   = proto
    entry.route_insert_time = now
    entry.admin_distance    = distance
    entry.route_src_obj_ptr = (proto is DIRECT) ? entry : src_obj
    next_hop_append(entry, next_hop, metric, port_info)
```

VERIFIED [ip_cmn_rte_table.ex.c, the replace function]. **A real defect worth knowing about:** the
loop bound is the *capped* hop count (`min(usage_threshold, list size)`), not the list size. On a
table whose `Multipath Routes Threshold` is a finite *n*, replacing an entry that holds more than
*n* next hops leaves the surplus hops behind, and they are then owned by the new protocol with the
old protocol's metrics. With the default threshold (unlimited, −1) the bug is unreachable, and with
threshold 1 it is unreachable for a single-hop entry, which is why it survives. Recorded as
deviation 22.4; our implementation deletes the whole list.

### 7.4 Two protocols offering the same prefix — the summary table

| Situation | Table keeps | Loser goes | Redistribution |
|---|---|---|---|
| free prefix | the new route | — | ADD |
| same routeproc id, same distance | both, as two next hops | — | UPDATE (UPDATE_DIRECT if the owner is Directly Connected) |
| new distance < current | the new route; the old owner enters the backup list | backup list, position by distance | UPDATE with *removed protocol* = the old owner |
| new distance > current | the current route | backup list | nothing, **unless** the current owner is Directly Connected, in which case UPDATE_DIRECT |
| new distance == current, different routeproc id | the current route (first come, first served) | backup list, behind the equal-distance entries | as the previous row |
| current distance is infinity (a withdrawal in progress) | the new route; the old owner is **not** backed up | discarded | UPDATE with removed protocol = the old owner, except when the new route is Directly Connected and the old distance was infinity (then also the old owner) |
| custom protocol, prefix taken | the current route | nowhere | nothing; the add returns failure |

VERIFIED [ip_cmn_rte_table.ex.c]. The "equal distance, different protocol" row is the one most
easily got wrong: the comparison in the code is `cur.admin_distance > admin_distance` for the
replace branch, so equality falls into the *backup* branch.

---------------------------------------------------------------------------------------------------

## 8. Route withdrawal and backup promotion

There are two withdrawal entry points and they behave differently. Both are VERIFIED
[ip_cmn_rte_table.ex.c, the entry-delete, route-delete and list-entry-delete functions].

### 8.1 Withdrawing one next hop

```
entry_delete(table, prefix, next_hop, proto):
    if mask_len == 0 and family == IPv4 and not VRF:
        default_route_next_hop_delete(...); return               # section 10
    entry = tree.exact_lookup(prefix)
    if entry is nil: return FAILURE
    if entry.route_src_proto != proto:
        return SUCCESS                                            # silent no-op
    if hop list size > 1:
        remove the hop whose address equals next_hop, free its cache keys
        write Route Table.Number of Next Hop Updates = 1
        write Route Table.Total Number of Updates    = 1
        stamp_last_update(table)
        redistribute(table, entry, UPDATE or UPDATE_DIRECT, INVALID)
    else:
        rte_list_entry_delete(table, entry, proto)                # 8.3
```

### 8.2 Withdrawing a whole route

```
route_delete(table, prefix, proto):
    if mask_len == 0 and family == IPv4 and not VRF:
        default_route_delete(...); return
    entry = tree.exact_lookup(prefix)
    if entry is nil: return FAILURE
    if entry.route_src_proto != proto:
        delete_backup(table, proto, entry)        # the protocol only held a backup
        return SUCCESS
    rte_list_entry_delete(table, entry, proto)
```

`delete_backup` removes the one backup whose routeproc id matches, frees it, and then — because a
protocol sitting in the backup list of a *directly connected* entry does get redistributed
(section 13.3) — issues a redistribution with the removed protocol set to the deleted one.
VERIFIED [ip_cmn_rte_table.ex.c, the delete-backup function]. For a non-direct entry this
redistribution is an ordinary UPDATE and is usually a no-op at the receiving protocol.

### 8.3 The removal-and-promotion path

This is the mechanism that makes the backup list useful, and the only place where the table calls
*into* a protocol.

```
rte_list_entry_delete(table, entry, proto):
    entry.admin_distance = INFINITY                 # poison, so a re-add always wins (case 3)
    if entry.backup_list is non-empty:
        b = pop_head(entry.backup_list)             # the lowest admin distance
        record = registry record of b.route_proto   # 8.3.1
        if record is nil: recoverable simulation error; entry is dropped
        else: call b's install procedure for this prefix      # 8.3.2
        # the install procedure is expected to call add() again, which replaces the
        # poisoned entry with the backup protocol's own route (metric and distance)
    else:
        remove the entry from the tree, free it
        table.num_entries -= 1
        write Route Table.Number of Route Deletions = 1
        write Route Table.Total Number of Updates   = 1
        write Route Table.Size (number of entries)  = table.num_entries
        stamp_last_update(table)
        redistribute(table, entry, WITHDRAW, INVALID)
    if the entry carried the DEFAULT_NETWORK flag: re-evaluate the default network (10.4)
```

VERIFIED [ip_cmn_rte_table.ex.c, the list-entry-delete function]. Note the asymmetry with the add
path: the three delete statistics are written for `Local` routes too, because the delete path has
no protocol guard. VERIFIED (and already recorded in spec-ip-icmp 13.8).

#### 8.3.1 Finding the backup owner's install procedure

The table looks the owner up in the **process registry**, through the per-protocol registry handles
the IP root cached while waking the protocols (section 4), and reads the attribute that holds the
`{table handle, install proc, inet install proc}` record:

| Backup owner | Registry handle used | Attribute name read |
|---|---|---|
| RIP | `rip_procreg_handle` | `routing information` |
| IGRP | `igrp_procreg_handle` | `routing information` |
| OSPF | `ospf_procreg_handle` | `"routing information <AS>"` — with the quote characters part of the name |
| BGP | `bgp_procreg_handle` | `routing information` |
| EIGRP | `eigrp_procreg_handle` | `"routing information <AS>"` |
| IS-IS | `isis_procreg_handle` | `routing information` |
| RIPng | `ripng_procreg_handle` | `routing information` |
| Static | `ip_procreg_handle` (IP's own record) | `routing information` |

VERIFIED [ip_cmn_rte_table.ex.c, the promotion switch; ip_dispatch.pr.c, the registry-handle struct
is filled per protocol while waking them, and IP's own record handle is stored as the static-route
handle]. The quoted form for OSPF and EIGRP is VERIFIED on the *lookup* side only; UNVERIFIED on
the publication side.

#### 8.3.2 Which install procedure is called

| Owner | Form | Arguments |
|---|---|---|
| Static, RIPng, BGP, IS-IS, OSPF | prefix form | (table handle, common table, destination prefix) |
| RIP, IGRP, EIGRP, custom | classful form | (fast-address index of the destination network, table handle, common table, destination address, mask) |

VERIFIED [ip_cmn_rte_table.ex.c, the promotion branch]. For the classful form the destination must
be convertible to a "fast address" (a known classful network of the simulation), otherwise nothing
is re-installed and the route disappears silently; EIGRP and IS-IS are exempt from that test.
VERIFIED [ip_cmn_rte_table.ex.c] — UNVERIFIED in the sense that I did not read the fast-address
conversion itself, only the guard around it.

### 8.4 Updating a route in place

```
entry_update(table, prefix, old_next_hop, proto, new_next_hop, new_port_info, new_metric, src_obj):
    entry = tree.exact_lookup(prefix)
    if entry is nil or entry.route_src_proto != proto: return FAILURE
    changed = next_hop_update(entry, old_next_hop, new_next_hop, new_port_info, new_metric, table)
    if changed:
        write Route Table.Number of Next Hop Updates = 1
        write Route Table.Total Number of Updates    = 1
        stamp_last_update(table)
        redistribute(table, entry, UPDATE or UPDATE_DIRECT, INVALID)
```

VERIFIED [ip_cmn_rte_table.ex.c, the entry-update function]. There is also a helper that keeps
exactly one named next hop and deletes all the others; it raises a *recoverable* simulation error
if that leaves the list empty. VERIFIED [ip_cmn_rte_table.ex.c, the next-hop-list-update function,
error text "Error in Entry Update"].

---------------------------------------------------------------------------------------------------

## 9. Lookup, multipath selection, caching, recursion

### 9.1 Longest prefix match

```
tree_lookup(table, dest):
    tree = table.tree[family(dest)]
    hit  = tree is nil ? nil : tree.longest_prefix_match(dest)
    if hit is nil:
        return (family == IPv4) ? table.gateway_of_last_resort : nil
    return entry(hit)
```

VERIFIED [ip_cmn_rte_table.ex.c, the Patricia-tree lookup function]. Two facts to copy exactly:
there is **no** gateway of last resort for IPv6, and the 0/0 route is **not** in the tree at all for
IPv4 — the default is reached only through this miss branch, so a 0/0 route cannot be matched by a
longest-prefix search and cannot be used to resolve another route's next hop.

### 9.2 The full lookup with the destination cache

```
lookup(table, dest, out..., dest_fast_addr, src_fast_addr, lookup_index):
    if table.load_type == per-destination and both fast addresses are valid:
        create table.dest_src_table if nil
        key = hash_key(src_fast_addr, dest_fast_addr, lookup_index)
        e = cache.lookup(key)
        if e found:
            if table.last_update_time > e.creation_time:         # cache may be stale
                best = tree_lookup(table, dest)
                if best != e.route_entry_ptr:
                    remove key from the old hop's key list
                    e.route_entry_ptr = best
                    e.next_hop_ptr    = next_hop_pick(table, best)
                    add key to the new hop's key list
            else:
                best = e.route_entry_ptr
            e.creation_time = now                                 # stored as a float
            hop = e.next_hop_ptr
        else:
            best = tree_lookup(table, dest)
            if best is nil: return FAILURE
            hop = next_hop_pick(table, best)
            cache.insert(key, {best, hop, now}); add key to hop's key list
    else:
        best = tree_lookup(table, dest)
        if best is nil: return FAILURE
        hop = next_hop_pick(table, best)
    if out entry wanted:    *entry = best
    if out next hop wanted: *next_hop = (hop.next_hop valid ? hop.next_hop : dest)
                            *port_info = hop.port_info
                            *src_proto = best.route_src_proto
    return SUCCESS
```

VERIFIED [ip_cmn_rte_table.ex.c, the cached lookup function]. Three things to carry over:

* the cache key is (source fast address, destination fast address, lookup index) — the *lookup
  index* is what keeps the recursion levels of a recursive lookup apart;
* a cache hit whose creation time is at or after the table's last update is used **without**
  re-validating, so a per-destination flow keeps its next hop until the table changes;
* the cached creation time is stored as a single-precision float, so the staleness comparison loses
  precision at long simulation times. UNVERIFIED whether that is deliberate; it is observable and
  recorded as deviation 22.6.

### 9.3 Next-hop selection (equal and unequal cost multipath)

```
hop_count(table, entry):
    n = size(entry.next_hop_list)
    return (table.usage_threshold == -1) ? n : min(table.usage_threshold, n)

next_hop_pick(table, entry):
    n = hop_count(table, entry)
    if n == 1: return head(entry.next_hop_list)
    total = sum over i in 0..n-1 of 1 / metric(hop i)
    x     = uniform(0, total)                      # op_dist_uniform
    acc   = 0
    for i in 0..n-1:
        w = 1 / metric(hop i)
        if acc <= x < acc + w: return hop i
        acc += w
    return hop n-1                                 # the loop's last value, see below
```

VERIFIED [ip_cmn_rte_table.ex.c, the next-hop-pick function]. Facts:

* the probability of a hop is `(1/metric_i) / Σ(1/metric_j)` — **inversely proportional to the
  metric**. For equal metrics this is a uniform choice among the eligible hops, which is the
  equal-cost multipath case; for unequal metrics it is OPNET's unequal-cost load sharing and it
  needs no configuration at all;
* only the **first `min(threshold, n)`** hops of the list are eligible — the list is in insertion
  order, so with a finite threshold the hops that arrived first are the ones used, regardless of
  metric;
* a metric of **0** divides by zero. A route installed with metric 0 and a sibling hop is therefore
  undefined behaviour in the real model. Several protocols do install metric 0: the connected
  routes (metric 0) and static routes at parse time (metric 0). In practice a connected prefix has
  one hop so the division never happens — but a second connected address in the same prefix, or two
  static routes to one prefix with the configured next hops differing, reaches it. Recorded as
  deviation 22.1; our implementation treats metric 0 as weight 1 and documents it;
* the loop exits through `break`, so on a floating-point edge where `x` falls exactly on the
  accumulated total the last hop is returned. An implementation that uses a strict comparison chain
  must keep the same fallback.

`least_cost(entry)` is the minimum `route_metric` over the **whole, uncapped** next-hop list, and
infinity for a nil entry. `cost_get(entry, i)` is hop *i*'s metric, 0 if the index is out of range.
`hop_get(entry, i)` returns the address and fills the port info, or an invalid address.
VERIFIED [ip_cmn_rte_table.ex.c, the three accessors].

### 9.4 Determinism consequences

The one random draw in the whole routing core is `next_hop_pick`. It is drawn from the calling
process's own distribution, i.e. from the forwarding process, not from the table. Our
implementation must:

* draw it from the *calling* process's RNG stream, so the sequence does not depend on which other
  node forwarded a packet earlier;
* keep the next-hop list in insertion order and keep the insertion order of routes deterministic,
  because with a finite threshold the order decides which hops are eligible at all;
* never iterate an unordered container when building the sum of reciprocals.

### 9.5 Recursive resolution

A route whose next hop is not directly connected ("recursive route": the classic case is a BGP
route whose next hop is learned from an IGP) is resolved by repeating the lookup on the next hop
until the port info names a real interface. The recursion carries the *lookup index* so that each
level gets its own cache entry. The limits are a loop check (the same next hop seen twice) and a
maximum lookup index of 14, i.e. at most 15 resolution steps; exceeding either logs an "invalid
routing table" entry and fails the lookup. VERIFIED [spec-ip-icmp 13.3, which I re-checked against
the recursive-lookup function for this spec]. A 0/0 route cannot take part in the resolution,
because the default is only reachable through the tree-miss branch of 9.1 and the resolution
explicitly rejects a default entry (section 10.2).

---------------------------------------------------------------------------------------------------

## 10. Default routes, gateway of last resort, default networks

The IPv4 default is **not** an entry of the Patricia tree. It lives in two lists on the table and is
condensed into two pointers. All of this section is VERIFIED [ip_cmn_rte_table.ex.c, the
default-route add/delete/update/list functions, the comparison function and the gateway-of-last-
resort update function].

### 10.1 The two lists and the two pointers

| Name | Contents |
|---|---|
| `resolved_default_routes` | default candidates whose next hop is reachable |
| `unresolved_default_routes` | default candidates whose next hop is not (yet) reachable |
| `gateway_of_last_resort` | the best of the resolved candidates, 0/0 routes and default networks together — this is what a tree miss returns |
| `best_default_route` | the best of the resolved candidates that are **true 0/0 routes** (default networks excluded) |

### 10.2 Adding a default candidate

```
default_route_add(table, src_obj, next_hop, port_info, metric, proto, admin_distance):
    entry = entry_create(0.0.0.0/0, proto, admin_distance, src_obj)
    set CANDIDATE_DEFAULT flag on entry
    next_hop_append(entry, next_hop, metric, port_info)
    if next_hop is not Null0, is valid, and
       (lookup(table, next_hop) fails or the route found is itself a default):
        default_route_list_add(table, table.unresolved_default_routes, &entry)
        return nil                                        # not usable yet
    if a route was used to resolve the next hop: set its DEFAULT flag
    default_route_list_add(table, table.resolved_default_routes, &entry)
    old_bdr = table.best_default_route
    gateway_of_last_resort_update(table)                  # 10.3
    write Route Table.Total Number of Updates = 1
    stamp_last_update(table, "Updated <proto> route to destination 0.0.0.0/0")
    if old_bdr is nil:                       redistribute(table, entry, ADD, INVALID)
    elif entry == old_bdr:                   redistribute(table, entry, UPDATE, INVALID)
    elif entry == table.best_default_route:  redistribute(table, entry, UPDATE, old_bdr.route_src_proto)
    # else: the new candidate did not become the best; nothing is redistributed
    return entry
```

Note `default_route_list_add` takes the entry **by reference**: if the list already holds a
candidate from the same routeproc id, the new candidate is folded into it as an extra next hop and
the caller's pointer is replaced by the existing entry. That is how a protocol advertising two
equal-cost default gateways ends up with one 0/0 entry carrying two next hops. VERIFIED
[ip_cmn_rte_table.ex.c, the list-add and list-find functions].

Note also the two statistics that are **not** written here: a default route never writes
`Number of Route Additions` nor `Size`, because it never enters the tree and never increments
`num_entries`. VERIFIED [ip_cmn_rte_table.ex.c: the default-route add path writes only
`Total Number of Updates`].

### 10.3 Choosing the gateway of last resort

```
gateway_of_last_resort_update(table):
    old = table.gateway_of_last_resort
    table.best_default_route = nil
    table.gateway_of_last_resort = nil
    for each candidate in table.resolved_default_routes (in list order):
        if golr is nil or compare(candidate, golr) == 1: golr = candidate
        if candidate is not a default-network route:
            if bdr is nil or compare(candidate, bdr) == 1: bdr = candidate
    if golr changed:
        stamp_last_update(table)
        if the old golr was a true 0/0 route: clear its next hops' cache-key lists
```

and the comparison, which returns 1 for "prefer the first", −1 for "prefer the second", 0 for
"equivalent":

```
compare(a, b):
    1. if a.admin_distance != b.admin_distance: prefer the lower
    2. if exactly one of them is a Default-protocol (default-network) route:
          compare least_cost(a) and least_cost(b); prefer the lower
    3.    if the least costs are equal: prefer the default-network route
    4. else if both are default-network routes: prefer the numerically lower prefix
    5. else (both true 0/0 routes, equal distance): 0 — either will do
```

VERIFIED [ip_cmn_rte_table.ex.c, the default-route comparison function; the rule numbering and the
comment are mine, the behaviour is as read]. Rule 5 returning 0 means the **first** such candidate
in list order keeps the post, because the update loop only replaces on a strict 1.

### 10.4 Default networks

A "default network" is a classful network that the node has been told to treat as the default. The
pseudo-protocol code 10 ("Default") owns the resulting candidate.

```
default_network_add(table, network_address):
    major = classful (natural) network of network_address
    if an entry for the classful prefix exists in the tree:
        resolve it now: make a Default-protocol candidate whose admin distance and metric
        come from that entry, flag the resolving entry DEFAULT_NETWORK, flag the candidate
        CANDIDATE_DEFAULT and DEFAULT_NETWORK, put it on the resolved list,
        then gateway_of_last_resort_update()
    else:
        put it on the unresolved default list and re-check on every new route (10.5)
```

VERIFIED [ip_cmn_rte_table.ex.c, the default-network-add, classful-entry-exists and
default-network-route-resolve functions]. When the resolving entry's distance or metric later
changes, a dedicated update function re-derives the candidate and re-runs the gateway choice.
VERIFIED [ip_cmn_rte_table.ex.c, the default-network-route-update function, which is the one called
from the three places in the add path of section 7].

### 10.5 Re-checking unresolved routes

Every successful *creation* of a new tree entry (the `CREATE` label of section 7) calls
`unresolved_routes_check(table, family, new_entry)`, which runs two sub-checks:

* **unresolved static routes** — for each one, can its next hop now be resolved by a non-default
  route? If yes, install it (section 11.3) and remove it from the list;
* **unresolved default routes** — for each one, can its next hop now be resolved? If yes move it to
  the resolved list, flag the resolving route, and re-run the gateway choice; if the candidate is a
  default network whose classful prefix just appeared, resolve it as in 10.4.

and the mirror operation runs on every *deletion*: `resolved_routes_check` asks, for a route that
is about to disappear, whether it was resolving a static route or a default route (the entry's
STATIC / DEFAULT flags say so) and moves the dependents back to the unresolved lists.
VERIFIED [ip_cmn_rte_table.ex.c, the four check functions and the two flag tests at the head of
`resolved_routes_check`; the VRF table short-circuits out of it].

---------------------------------------------------------------------------------------------------

## 11. Static routes and the resolved/unresolved lists

### 11.1 The static table

```
StaticTable {
    resolved_static_route_lists[2]      # index 0 IPv4, 1 IPv6
    unresolved_static_route_lists[2]
}
StaticEntry { valid: bool, dest_prefix, next_hop, admin_weight: int }
```

VERIFIED [ip_cmn_rte_table.h, the two static structures]. The static table is a *second* table,
separate from the FIB; its rows are the configuration, and the FIB holds whichever of them are
currently installed.

### 11.2 Columns of the `Static Routing Table` attribute

| Column | Meaning |
|---|---|
| `Destination Address` | prefix address; invalid or multicast rows are skipped |
| `Subnet Mask` | dotted mask, or the symbol `Class Based` = the natural mask of the destination |
| `Next Hop` | an address, an interface name, or `Null0` |
| `Administrative Weight` | the admin distance of the resulting route |
| `VRF Name` | IPv4 only |
| `Prefix Length` | IPv6 only |

VERIFIED [spec-ip-icmp 13.4, re-checked here]. The attribute's own default is `None` (an empty
table). VERIFIED [ip_dispatch.pr.m, the attribute's recorded default].

### 11.3 Installing a static route

```
static_route_add(table, static_table, prefix, next_hop, port_info, admin_distance):
    if mask_len(prefix) == 0:
        add(table, nil, prefix, next_hop, port_info, metric 0, STATIC, admin_distance)
        return                                   # straight to the default handler, 10.2
    if next_hop is valid and not unnumbered:
        r = lookup(table, next_hop)
        if r fails or r is a default route:
            append {valid, prefix, next_hop, admin_distance} to
                   static_table.unresolved_static_route_lists[family]
            return
        set STATIC flag on r
    append the row to static_table.resolved_static_route_lists[family]
    add(table, nil, prefix, next_hop, port_info, metric 0, STATIC, admin_distance)
```

VERIFIED [ip_cmn_rte_table.ex.c, the static-route-add function]. Metric **0** at parse time;
**1** when the route is re-installed through the install procedure during backup promotion.
VERIFIED [ip_rte_table_v4.ex.c] (already recorded in spec-ip-icmp 13.1).

A static route whose next hop is an interface name, Null0 or an unnumbered interface skips
resolution entirely and is installed immediately. VERIFIED [ip_cmn_rte_table.ex.c, the guard
before the resolution lookup].

### 11.4 The static install procedure

The IP root publishes the static table's `{table handle = the static table, install proc}` record
as the registry attribute `routing information` on IP's **own** registry record, which is how the
promotion path of 8.3.1 reaches it. VERIFIED [ip_dispatch.pr.c, the publication; ip_cmn_rte_table.ex.c,
the Static case of the promotion switch uses IP's own record handle].

---------------------------------------------------------------------------------------------------

## 12. Connected and local routes

VERIFIED [spec-ip-icmp 13.6, re-read against ip_dispatch.pr.c for this spec].

For every interface that is **not** shut down, whose link has not failed, that has an IPv4 address
and is not unnumbered, and for the primary address and each secondary address:

```
add(table, nil,
    prefix     = the address range of that address          # /32 on a MANET interface
    next_hop   = the interface's own address
    port_info  = {that interface index, minor port 0}
    metric     = 0
    proto      = Directly Connected (code 0, AS 0)
    admin_dist = 0)                                        # IPC_DIRECTLY_CONNECTED_ADMIN_WEIGHT
if mask_len != 32:
    add(table, nil, address/32, same next hop and port, metric 0,
        proto = Local (code 18, AS 0), admin_dist = 0)
    set the DONT_DISPLAY flag on that entry on non-Juniper nodes
```

VERIFIED [ip_cmn_rte_table.h for the connected admin-weight constant 0; ip_dispatch.pr.c for the
insertion]. The `Local` /32 route is the reason a router's `Route Table.Size` is twice the number of
its /24 interfaces, and the reason the add path has a `Local` guard around its three statistic
writes (section 7, consequence 5).

Properties to reproduce:

* a connected route is **never** eligible for the backup list, in either direction: it is not
  entered as a backup, and a connected entry's own backup list holds the *other* protocols'
  offers for the same prefix. That is the whole point of the `UPDATE_DIRECT` redistribution type:
  a protocol that learns a route to a network the node is directly attached to never wins the FIB,
  but its route must still be redistributable;
* `route_src_obj_ptr` of a connected entry points at the entry itself, so route maps can match on
  it through the directly-connected match callback the table registers at creation time. VERIFIED
  [ip_cmn_rte_table.ex.c, the create function registers the directly-connected match procedure, an
  IOS-XR policy match procedure and a print procedure for protocol code 0];
* on link failure the connected and local routes of the physical interface *and all its
  sub-interfaces* are deleted, which runs the full withdrawal path — so a failing link can promote
  another protocol's backup route for the same prefix.

---------------------------------------------------------------------------------------------------

## 13. Route redistribution

### 13.1 Data model

```
RedistMatrixEntry { routeproc_id, redist_routeproc_lptr: list of RedistInfo }   # one per source process
RedistInfo {
    routeproc_id        # the TARGET process
    redist_metric       # void*: the metric to use, protocol-specific (section 14)
    bgp_redist_type     # int8: 0 = EBGP only, 1 = IBGP and EBGP, -1 = source is not BGP
    flags               # uInt8: bit 0 = IPv4 requested, bit 1 = IPv6 requested
    rte_map_entry_ptr   # void*: the route map that filters this pair, or nil
}
```

VERIFIED [ip_cmn_rte_table.h, the three structures and the two address-family flag macros
`flags |= 0x01 << family` / `flags & (0x01 << family)`].

So the matrix is indexed by (source routing process, target routing process, address family) and
carries a metric, a route map and the BGP sub-selector. The installer is
`Install_Redist_Matrix_Entry(table, target, source, metric, bgp_redist_type, family, route_map)`;
the IPv4-only macro passes family = IPv4 and route map = nil. VERIFIED [ip_cmn_rte_table.h].

Lookups the engine and the protocols use: `Redist_Metric_Get(table, to, from, family)` and
`Redist_Rte_Map_Get(table, to, from, family)`; and the predicate
`process_redistributes_direct(table, routeproc, family)` answers "does this process redistribute
directly connected routes". VERIFIED [ip_cmn_rte_table.h].

There is also a bulk configurator, `redist_from_all_configure(node, table, target, metric,
redist_from_connected)`, which installs one matrix row per *other* routing process of the node into
one target — this is what "redistribute from all protocols" in a protocol's configuration becomes.
VERIFIED [ip_cmn_rte_table.h, the declaration; UNVERIFIED in its detail, I did not read its body].

### 13.2 The redistribution types

| Value | Name | Meaning |
|---:|---|---|
| 0 | ADD | a prefix the table did not have before |
| 1 | WITHDRAW | the source protocol has no route to the prefix any more |
| 2 | UPDATE | the route changed (new next hop, new owner, new metric) |
| 4 | UPDATE_DIRECT | the route in the table is **directly connected**; the thing being offered is in its backup list |

VERIFIED [ip_cmn_rte_table.h, the four macros — note the value gap, 3 is unused].

| Value | BGP redistribution type |
|---:|---|
| 0 | EBGP only |
| 1 | IBGP and EBGP |
| −1 | the source protocol is not BGP |

VERIFIED [ip_cmn_rte_table.h].

### 13.3 The algorithm

```
redistribute(table, route, redist_type, removed_proto):
    if the global import/export flag == IMPORT: return      # no interrupts while importing
    src     = normalise(route.route_src_proto)              # 2.2
    removed = normalise(removed_proto)
    from_row = matrix_row(table, src)

    if redist_type == UPDATE_DIRECT:
        for i in 0 .. size(table.routeproc_vptr) - 1:       # EVERY routing process of the node
            target = table.routeproc_vptr[i]
            copy = entry_copy(route)                        # protocols normalised inside the copy
            n = prune_backups(table, copy, target.routeproc_id, from_row)
            # case 1: at least one backup protocol redistributes into target -> send an update
            redistributes_direct = false
            if from_row != nil and n == 0:
                # case 2: does the DIRECT source itself redistribute into target
                #         for this address family?
                redistributes_direct = exists r in from_row with
                                       r.routeproc_id == target.routeproc_id and
                                       family_is_set(r, family(copy.dest_prefix))
            redistribute_withdrawal = false
            if n == 0 and not redistributes_direct and removed_proto != INVALID:
                # case 3: a protocol that used to be redistributed into target is gone
                removed_row = matrix_row(table, removed)
                redistribute_withdrawal = exists r in removed_row with
                                       r.routeproc_id == target.routeproc_id and
                                       family_is_set(r, family(copy.dest_prefix))
            if n == 0 and not redistributes_direct and not redistribute_withdrawal:
                free copy; continue
            if redistribute_withdrawal:
                copy.route_src_proto = removed
                inject(WITHDRAW, target.routeproc_handle, copy, table)
            else:
                inject(redist_type, target.routeproc_handle, copy, table)
        return

    # --- all other types ---
    if removed_proto == INVALID:
        if from_row == nil: return                          # nobody redistributes this protocol
        targets = from_row.redist_routeproc_lptr
        non_withdraw_count = size(targets)
    else:
        removed_row = matrix_row(table, removed)
        non_withdraw_count = (from_row == nil) ? 0 : size(from_row.redist_routeproc_lptr)
        targets = combine(from_row, removed_row)            # 13.4
    for i in 0 .. size(targets) - 1:
        r = targets[i]
        if not family_is_set(r, family(route.dest_prefix)): continue
        handle = process_handle(r.routeproc_id, table)
        if handle is not valid: continue                    # the process may not exist yet at time 0
        copy = entry_copy(route)
        src_code = route.route_src_proto >> 32
        if i >= non_withdraw_count:
            redist_type = WITHDRAW
            copy.route_src_proto = removed
            src_code = removed_proto >> 32
        if not (src_code == IBGP(9) and r.bgp_redist_type == EBGP_ONLY(0)):
            inject(redist_type, handle, copy, table)
    if removed_proto != INVALID: free targets
```

VERIFIED [ip_cmn_rte_table.ex.c, the entry-redistribute function, read end to end]. The commentary
in the file describes the three UPDATE_DIRECT cases in the same terms I used above.

Points an implementation must not simplify away:

* **for `UPDATE_DIRECT` the engine iterates over every routing process of the node** (the sorted
  `routeproc_vptr`), not over a matrix row — because every backup protocol may redistribute into a
  different set of targets, and the *set of protocols offering this connected prefix* has to be
  computed per target;
* **the copy is per target**, and the copy's protocol codes (source and every backup) are
  normalised. The target protocol therefore sees `EIGRP`, not `External EIGRP`, and `BGP`, not
  `IBGP`, in the copy — except in the one place where the copy's source protocol is deliberately
  overwritten with the *removed* protocol to signal a withdrawal;
* **the withdrawal trick**: in the non-direct path the combined target list is ordered so that the
  first `non_withdraw_count` entries get the real type and the rest get WITHDRAW. There is no
  separate withdrawal loop;
* **the IBGP filter is applied last**, after the trace output and after the copy was made: an IBGP
  route is not injected into a target configured for EBGP only. Note the asymmetry — the filter
  tests the *route's* protocol code (before normalisation of the `src_code` variable, which is
  taken from `route.route_src_proto`, not from the copy), so it works on IBGP routes but has no
  effect on the UPDATE_DIRECT path;
* **a missing target process is skipped silently**, which is what makes it safe to redistribute at
  time 0 before every protocol process exists.

### 13.4 Combining two matrix rows

When the owner of a prefix changes, the engine needs "the targets the new owner redistributes to"
followed by "the targets only the old owner redistributed to". The helper takes the two rows and
returns a fresh list: the new owner's targets first, then those of the old owner's targets that are
not already present. The caller frees the list. VERIFIED [ip_cmn_rte_table.ex.c, the
matrix-entries-combine function and the `prg_list_free` at the end of the redistribute function].

### 13.5 Pruning the backup list for one target

```
prune_backups(table, route_copy, target_routeproc_id, source_row) -> number of backups left:
    for each backup b in route_copy.backup_list:
        src = normalise(b.route_proto)
        row = matrix_row(table, src)
        keep b iff row != nil and row contains an entry whose routeproc_id == target_routeproc_id
    remove the others from the copy's backup list
    return the number kept
```

VERIFIED [ip_cmn_rte_table.ex.c, the prune function; it also builds a human-readable
"PROTOCOLS: …" string for the trace output]. So the target protocol receives a connected route
whose backup list has been filtered down to exactly the protocols that are configured to
redistribute into *it*. That filtered backup list is the payload: it tells the target which
protocols are offering this connected prefix.

### 13.6 The exchange: interrupt and ICI

```
inject(redist_type, target_process_handle, route_copy, table):
    ici = ici_create("ip_ext_route")
    info = { rte_table_entry: route_copy, redist_type: redist_type, route_table_ptr: table }
    ici_attr_set(ici, "redist info", info)
    ici_install(ici)
    intrpt_schedule_process(target_process_handle, now, -100)
    ici_install(nil)
```

VERIFIED [ip_cmn_rte_table.ex.c, the inject function].

| Fact | Value |
|---|---|
| ICI format name | `ip_ext_route` |
| its only attribute | `redist info`, type **structure**, default *(none)* |
| payload struct | `{route entry copy*, redist type int, route table*}` |
| interrupt code | **−100** (`IPC_EXT_RTE_REMOTE_INTRPT_CODE`) |
| scheduling | `op_intrpt_schedule_process(handle, op_sim_time(), -100)` — a **process** interrupt at the current time, not a remote module interrupt |
| ownership | the route copy and the info struct are allocated by the table; the table exposes a destructor for the info struct, so the receiving protocol frees it |

VERIFIED [ip_ext_route.ic.m, which contains exactly one attribute, `redist info`, of type
`structure` with an empty default; ip_cmn_rte_table.h for the interrupt-code macro and the
info-destroy declaration]. A commented-out line next to the schedule call shows that an earlier
version used a forced remote interrupt to the module; the live code uses a process interrupt.
VERIFIED [ip_cmn_rte_table.ex.c].

### 13.7 What the receiving protocol must do

| `redist_type` | Expected handling |
|---|---|
| ADD (0) | originate the prefix into your own protocol with the translated metric (section 14) |
| UPDATE (2) | re-originate it; the next hops and/or metric and/or owner changed |
| WITHDRAW (1) | stop originating it; the copy's `route_src_proto` names the protocol that went away |
| UPDATE_DIRECT (4) | the prefix is directly connected; originate it if either the connected source itself or one of the protocols left in the copy's pruned backup list is configured to be redistributed into you — and stop originating it if the pruned backup list is empty and the connected source is not configured |

Three logging/notification helpers exist for the protocols to announce what they did, one per type
(add / withdraw / update), in both a classful and a prefix form, each taking (destination
routeproc, source routeproc, prefix, next hop, metric). VERIFIED [ip_cmn_rte_table.h, the six
`redist_proto_*_message` declarations].
