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
