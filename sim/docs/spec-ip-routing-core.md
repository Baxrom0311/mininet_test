# Behaviour specification: the IP routing core (common route table, routing CPUs, redistribution, policy) as implemented in OPNET Modeler 14.5

Status: **complete, and independently fact-checked** — sections 1–26 written, revised once end to
end by the author, then re-verified claim by claim against the installation by a second reader who
corrected roughly two dozen statements (most consequentially the static-route administrative-weight
default of 18.3/23.3, the backup-list ordering of 7.2, the statistic accounting of 8.1 and 19, the
behaviour of a failed backup promotion in 8.3, the entry-update semantics of 8.4 and the
default-network mechanics of 10.4). Implementation-ready
behaviour spec, written from a clean-room study of the real OPNET 14.5 standard model library
(`~/opnet_std/std/`, read-only). Nothing here is copied from OPNET sources, headers, model files or
documentation: what is recorded are facts — names, numeric values, orderings, field layouts,
formulas — and behaviour described in my own words. Every claim carries a tag:

* **VERIFIED [file]** — I read it in that file of the installation and the text says what I saw.
* **UNVERIFIED** — reasoning, or a value whose definition lives outside the extracted library.

This document is the companion of [`spec-ip-icmp.md`](spec-ip-icmp.md). That spec covers the IP
data plane (forwarding pipeline, fragmentation, TTL, QoS, ICMP) and sketches the route table in
its section 13. **This spec is the control plane**: the part every routing protocol shares. Where
the two overlap, this one is the finer-grained of the two and supersedes it; section 23 lists the
places where I corrected or sharpened the earlier text.

Files read for this spec (all under `~/opnet_std/std/`). Those marked ● were read in full or in
the parts this spec cites; those marked ○ were read only for the one fact attributed to them.

Plain text:
● `ip/ip_cmn_rte_table.ex.c` (route table, ~310 kB — the central file of this spec),
● `ip/ip_rte_table_v4.ex.c` (static table), ● `ip/ip_rte_map_support.ex.c` (policy engine),
● `ip/ip_ot_support.ex.c` (export/import), ● `ip/ip_notif_log_support.ex.c` (log entries),
● `ip/ip_rte_slot.ex.c`, ● `ip/ip_dispatch.pr.c` (initialisation, wake-up, registry, export
driver, router id), ● `ip/ip_rte_central_cpu.pr.c`, ● `ip/ip_rte_distrib_cpu.pr.c`,
● `rip/rip_v3.pr.c` (the model client of the redistribution configuration),
○ `ip/ip_rte_support.ex.c` (the two default-metric functions only),
○ `ip/ip_rtab_sup_v4.ex.c` (the classful "fast address" conversion only),
○ `ip/ip_rte_sup_v4.ex.c`, ○ `ospf/ospf_v2.pr.c`, ○ `eigrp/eigrp.pr.c`, ○ `bgp/bgp.pr.c`,
○ `isis/isis.pr.c`, ○ `rip/rip_ng.pr.c` (the registry publication and matrix-install sites only).

Headers: ● `include/ip_cmn_rte_table.h`, ● `include/ip_rte_map_support.h`,
● `include/ip_acl_support.h`, ● `include/ip_rte_slot.h`, ● `include/dci_redistribution.h`,
● `include/oms_routing_convergence.h`, ○ `include/ip_rte_v4.h`, ○ `include/ip_rte_support.h`,
○ `include/ip_rte_table_v4.h`, ○ `include/ip_addr_v4.h`, ○ `include/ip_ot_support.h`,
○ `include/eigrp_summary_support.h`, ○ `include/eigrp_redist_support.h`.

Binary model files: ● `ip/ip_dispatch.pr.m`, ● `ospf/ospf_v2.pr.m`, ● `rip/rip_v3.pr.m`,
● `igrp/igrp.pr.m`, ● `eigrp/eigrp.pr.m`, ● `bgp/bgp.pr.m`, ● `isis/isis.pr.m`,
● `ip/ip_ext_route.ic.m`, ● `ip/ip_rte_req_v4.ic.m`, ● `ip/ip_rte_ind_v4.ic.m`,
● `ip/ip_rte_table_import.ic.m`, ● `ip/ip_rte_slot.ic.m`.

Facts taken over from [`spec-ip-icmp.md`](spec-ip-icmp.md) rather than re-read here are marked as
such at the point of use; everything else in this document was read for this document.

Reading method: `.ex.c`, `.pr.c` and `.h` are plain text and were read directly. `.pr.m` and
`.ic.m` are binary model files; their attribute trees, symbol maps and defaults were recovered in
two steps. First, printable runs were extracted with a small script (`python3` + a printable-run
regex) to locate an attribute by name. Second, the bytes around that offset were read as hex: an
attribute is stored as a big-endian 32-bit name length, the name, a fixed header (range limits and
a type code), then the **default value** as a small record of {tag, 32-bit integer part, optional
length-prefixed label} — a symbol-valued attribute carries the label and the integer part is
unused, an integer attribute carries the integer and no label — then a 32-bit symbol count and the
symbol map as that many (length-prefixed label, 32-bit value) pairs. The default's label is then
resolved through the symbol map: `Unlimited` → −1 for the multipath threshold, `Destination-Based`
→ 1 for load balancing. Numeric symbol values therefore *are* recoverable and
several are quoted in this document (the multipath threshold's `Unlimited` = −1, the load-balancing
options 0 and 1, the administrative-weight symbol sets); where a value did not decode cleanly it is
flagged, and section 26 lists the one case where it mattered.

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
27. Fact-check log: what the independent re-read changed
28. Corrections made while implementing the spec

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
| static-table package | support code (`ip_rte_table_v4.ex.c`) | IP module memory | parses `Static Routing Table`, keeps resolved/unresolved lists per address family, offers an install procedure so a static route can be reinstalled (11.4) |
| address/network registry | support code (`ip_rtab_sup_v4.ex.c`) | process-global | the network-wide tables of registered addresses and networks; supplies the classful "fast address" index the classful install procedures need (8.3.2) |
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

VERIFIED [ip_cmn_rte_table.h, the protocol enumeration and the custom-protocol base constant 100;
ip_cmn_rte_table.ex.c, a twenty-element array of printed names indexed by protocol code. The names,
in code order 0…19, are: Direct, OSPF, RIP, IGRP, BGP, EIGRP, IS-IS, Static, EXT_EIGRP, IBGP,
Default, RIPng, TORA, AODV, OLSR, Mobile IP, LDP, Custom, Local, HAIPE — these are the strings the
exported forwarding table carries in its protocol column (16.6), so an implementation must spell
them identically].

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

`Direct` is printed for Directly Connected, except that most **convergence reason** strings
substitute the word `Local` for `Direct`. For OSPF the AS number is translated back into the
configured process tag and appended; EIGRP appends its AS number. Custom protocols print their
registered label. VERIFIED [ip_cmn_rte_table.ex.c, the protocol-name printer; the route table
builds a convergence reason at **ten** sites and **seven** of them substitute `Local` for `Direct`.
The three that do not are the three default-route sites — the default-candidate add, the
default-route delete and the default next-hop delete — so a connected route that is somehow a
default candidate would be reported as `Direct` there and as `Local` everywhere else].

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

Three further attributes are published on the same record and are not part of the routing-core
contract, but an implementation that reproduces the record should know they exist:
`protocol type` = `radio ip` (a string, only when the node has at least one radio interface), and
the pair `ip table handle` / `ip networks table handle` (pointers to the network-wide address and
network tables of 26.9). VERIFIED [ip_dispatch.pr.c, the three further attribute-set calls].

VERIFIED [ip_dispatch.pr.c; the `ip route table` publication is immediately followed by the
multipath-threshold and load-balancing reads in the same block, both inside a gateway-only test].
The last two of the table above are published later than the rest: `ip route table` when the table
is created in phase 2, `routing information` when the static table has been parsed. VERIFIED
[ip_dispatch.pr.c].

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
`"routing information 0"` with the quotes included in the name. One caveat an implementation has to
settle: OSPF builds the name from its configured **process tag**, while the route table builds the
lookup name from the **AS-number half of the routeproc id** of the backup. The two agree only if
OSPF composes its routeproc ids from the same process tag. VERIFIED that the two format strings are
identical and that OSPF uses the process tag [ospf_v2.pr.c]; **UNVERIFIED** that the routeproc id
OSPF installs its routes with carries that same tag — that belongs to the OSPF spec, and getting it
wrong silently breaks backup promotion of OSPF routes. Note also that OSPF uses the *array index*,
not the process tag, for the parallel `"router id <n>"` name (18.2), so the two conventions are not
the same. VERIFIED on **both** sides:
ospf_v2.pr.c builds the attribute name with the format `"\"routing information %d\""` from the
process tag (and additionally publishes a plain `routing information` for its first process), and
eigrp.pr.c builds the same quoted form from its AS id; ip_cmn_rte_table.ex.c builds the identical
string on the lookup side. The same convention appears a third time for `"router id %d"`, which
ip_dispatch.pr.c reads from OSPF's record (section 18.2). IS-IS, BGP, RIP and RIPng publish the
plain, unquoted `routing information`. VERIFIED [isis.pr.c, bgp.pr.c, rip_v3.pr.c].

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
kernel's event ordering. An implementation must pick one order and state it; section 25 test 70
pins down the order we choose (connected routes first).

### 4.1 One process per protocol per node — never per interface

The wake-up is **per node, per protocol**, not per interface. The scan builds the node-wide
protocol bitmask by ORing the protocols of *every* interface (5.3), and then, for each bit that is
set, discovers the **single** process registered in this node under that protocol's name and
schedules **one** interrupt to its module. The names used in the discovery are exactly
`rip`, `igrp`, `ospf`, `bgp`, `eigrp`, `isis`, `ripng`, indexed by bit position, and the query is
`{node objid = this node, protocol = <name>}`. VERIFIED [ip_dispatch.pr.c, the name array and the
discovery call].

| Question | Answer |
|---|---|
| how many processes per protocol per node? | exactly one; zero or several is a configuration fault (a protocol-warning log entry, except for BGP) |
| how many wake-up interrupts does a protocol get? | one, even if it runs on eight interfaces |
| what tells it which interfaces it owns? | nothing in the interrupt — it reads the interface table itself and filters on each interface's `routing_protocols_lptr` |
| which bits are scanned? | 5 down to 0, i.e. IS-IS, EIGRP, BGP, OSPF, IGRP, RIP, in that order |
| what about RIPng (bit 6)? | it shares RIP's module: if the RIPng bit is set the RIP bit is set too, and only RIP is woken. Its registry handle is **not** cached: the scan stops at bit 5, so the branch that would store `ripng_procreg_handle` is unreachable and the handle is never assigned. A RIPng route sitting in a backup list can therefore never be promoted (8.3.1), because the promotion switch reads that handle |
| what about BGP? | its bit is also set from the node's own BGP configuration, independently of any interface; and a missing BGP process is **not** logged |
| what about custom protocols? | each active custom label is discovered by its own label and woken with code 0 — but only in *operate* mode: the loop is guarded by "the invoke selector equals operate", so with the import flag set (16.7) custom protocols get **no** wake-up at all, not even a stalled one. Zero or several matches **ends the simulation** |
| what about the MANET protocols (bits 8–11)? | they are outside the 0–5 scan and are started by their own path |

VERIFIED [ip_dispatch.pr.c, the whole wake-up function: the maximum bit position is set to 5 with
the comment that RIP and RIPng share a module; the RIPng bit ORs in the RIP bit; the per-protocol
registry handles are cached into the structure the route table later uses for backup promotion
(8.3.1), except RIPng's as noted above; the BGP exemption is an explicit string comparison; the
custom-protocol loop is guarded by the operate selector and ends the simulation on a bad match
count]. The whole function is called only when the node is a **gateway or a passive-RIP host**,
and, if MANET is enabled on the node, only when it is also a MANET gateway. VERIFIED
[ip_dispatch.pr.c, the condition around the two call sites]. Immediately afterwards the IP root
registers the destinations of the configured static routes in the network-wide address table
(26.9).

A protocol must therefore not assume that being woken means "run on every interface". It is woken
because *at least one* interface named it.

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

VERIFIED [ip_cmn_rte_table.ex.c, the table-create function, where the creation value 1 is justified
as a safeguard for the passive-RIP configuration]; a router overwrites it immediately from
`Multipath Routes Threshold`. **Consequence to reproduce:** a *host* running passive RIP never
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
check. Both of these log entries sit **inside** the file's `#ifndef OPD_NO_DEBUG` guards, so they
exist only in a debug build of the model; the port-info correction itself is unconditional.
VERIFIED [ip_cmn_rte_table.ex.c, the two guard positions]. Our implementation should emit them
always and treat them as diagnostics, not as behaviour.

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
    insert(entry.backup_list, b, insert_position)   # b lands AT index insert_position
    return (insert_position == 0)
```

VERIFIED [ip_cmn_rte_table.ex.c, the backup-insert function]. Two details that matter:

* the list is kept in ascending admin-distance order, but an equal distance sorts **in front of**
  the entries that already hold it. The insert position counts only the entries whose distance is
  strictly lower, and `op_prg_list_insert` at position *i* puts the new element *at* index *i* and
  shifts everything from there to the tail up by one. So among equal distances the **most recent**
  registration ends up first, and `enter_backup` consequently returns "best backup" = true for a
  newcomer that merely ties with the current head. VERIFIED [ip_cmn_rte_table.ex.c, the insert
  position is incremented only on `existing.admin_distance < admin_distance`; the insert semantics
  are the documented ones of the list package]. The order is still deterministic, which is what our
  implementation needs, but it is last-in-first-out among equals, not first-come-first-served;
* a protocol can hold **at most one** backup per prefix; a second offer from the same routeproc id
  is silently discarded, even if its distance is lower. There is no "update the backup" path. (The
  record is allocated before the duplicate scan, so a rejected duplicate leaks it. VERIFIED
  [ip_cmn_rte_table.ex.c]; irrelevant to behaviour, listed only so an implementer is not puzzled
  by the allocation order.)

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
| new distance < current | the new route; the old owner enters the backup list | backup list, in front of any entry with the same distance (7.2) | UPDATE with *removed protocol* = the old owner |
| new distance > current | the current route | backup list | nothing, **unless** the current owner is Directly Connected, in which case UPDATE_DIRECT |
| new distance == current, different routeproc id | the current route (first come, first served) | backup list, **in front of** the entries that already hold that distance | as the previous row |
| current distance is infinity (a withdrawal in progress) | the new route; the old owner is **not** backed up | discarded | UPDATE with removed protocol = the old owner, except when the new route is Directly Connected and the old distance was infinity (then also the old owner) |
| custom protocol, prefix taken | the current route | nowhere | nothing; the add returns failure |

VERIFIED [ip_cmn_rte_table.ex.c]. The "equal distance, different protocol" row is the one most
easily got wrong: the comparison in the code is `cur.admin_distance > admin_distance` for the
replace branch, so equality falls into the *backup* branch.

### 7.5 Route summarisation and aggregation — where it is *not*

An implementer looking for an aggregation step in the routing core will not find one, and that is
the fact to record. The common route table has **no** notion of a summary: no "install this
summary and suppress the components it covers", no automatic classful summarisation at a major
network boundary, no supernet collapsing. A grep of the route table's 310 kB for *summary*,
*aggregate* and *supernet* returns nothing. VERIFIED (the grep).

Summarisation happens entirely inside each protocol, and reaches the routing core as **one more
ordinary prefix**:

| Step | Where |
|---|---|
| decide that a set of prefixes should be advertised as one | the protocol's own tables |
| advertise the summary to neighbours | the protocol |
| install the summary locally | an ordinary `add()` call on the common route table |
| keep the component prefixes out of the way | nothing is done — longest-prefix match handles it |

The canonical example is EIGRP's auto-summary, and it is worth copying because it shows the shape
every protocol uses: the summary is installed with next hop **Null0**, port info naming the Null0
pseudo-interface (index −10), **metric 0** and the administrative weight **5**. VERIFIED
[eigrp_table_support.ex.c, the summary installation; eigrp_summary_support.h, the weight constant].
That is Cisco's "summary with a discard route": a packet to an address inside the summary but not
inside any component prefix matches the summary, is sent to Null0 and is dropped, instead of
following a default route back out.

Two consequences for our implementation:

* nothing has to be built in the routing core for summarisation beyond (a) accepting a route whose
  port info is the Null0 pseudo-interface without a connectivity check — which section 7.1 already
  requires — and (b) longest-prefix match, which already prefers a /24 component over a /16
  summary for the component's own addresses;
* the *order* in which a protocol installs a summary and withdraws its components is the
  protocol's business and is visible in the statistics of section 19, so a protocol spec must pin it
  down rather than leave it to the table.

---------------------------------------------------------------------------------------------------

## 8. Route withdrawal and backup promotion

There are two withdrawal entry points and they behave differently. Both are VERIFIED
[ip_cmn_rte_table.ex.c, the entry-delete, route-delete and list-entry-delete functions].

### 8.1 Withdrawing one next hop

```
entry_delete(table, prefix, next_hop, proto):
    lock(table)
    if mask_len == 0 and family == IPv4 and not VRF:
        default_route_next_hop_delete(...); unlock; return        # section 10
    entry = tree.exact_lookup(prefix)
    if entry is nil: unlock; return FAILURE
    if entry.route_src_proto != proto:
        unlock; return SUCCESS                                    # silent no-op
    removed = next_hop_remove(entry, next_hop)       # removes it even if it is the last one,
                                                     # and frees its cache keys
    if removed != 1: unlock; return FAILURE          # no hop had that address
    last = (size(entry.next_hop_list) == 0)
    # these three happen on BOTH paths, before the whole-route deletion
    write Route Table.Number of Next Hop Updates = 1
    write Route Table.Total Number of Updates    = 1
    stamp_last_update(table, "Deleted <proto> route to destination <prefix>")
    if last:
        rte_list_entry_delete(table, entry, proto)                # 8.3
    else:
        redistribute(table, entry, UPDATE or UPDATE_DIRECT, INVALID)
        if entry has DEFAULT_NETWORK flag: default_network_route_update(table, entry)
    unlock; return SUCCESS
```

**Two things an implementation must copy.** First, the hop is removed unconditionally — there is no
"is this the last one?" test before the removal, despite a comment in the file that says otherwise.
Second, and observably, the next-hop statistics and the convergence stamp are written **even when
the removal empties the entry**, and `rte_list_entry_delete` then writes its own three. Withdrawing
a route's only next hop through this entry point therefore writes `Number of Next Hop Updates`
once, `Number of Route Deletions` once, `Size` once and `Total Number of Updates` **twice**.
VERIFIED [ip_cmn_rte_table.ex.c, the entry-delete function]. Going through 8.2 instead writes
`Total Number of Updates` only once, so the two withdrawal entry points are distinguishable in the
statistics.

### 8.2 Withdrawing a whole route

Note before the pseudocode: unlike the add, the update and the next-hop delete, this entry point
**takes no lock at all**. VERIFIED [ip_cmn_rte_table.ex.c: the table's spinlock is acquired in
exactly four functions — entry-add, entry-delete, entry-update and clear-family — and route-delete
is not one of them]. Recorded as deviation 22.20.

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
        remove the entry from the tree
        table.num_entries -= 1
        redistribute(table, entry, WITHDRAW, INVALID)    # BEFORE the statistics
        write Route Table.Number of Route Deletions = 1
        write Route Table.Total Number of Updates   = 1
        write Route Table.Size (number of entries)  = table.num_entries
        stamp_last_update(table, "Deleted <proto> route to destination <prefix>")
        resolved_routes_check(table, entry)              # 10.5: dependants go back to unresolved
        free the cache keys of every remaining next hop
        free the entry
```

VERIFIED [ip_cmn_rte_table.ex.c, the list-entry-delete function, read end to end]. Four details:

* the WITHDRAW redistribution is issued while the entry is still intact but already out of the
  tree, and **before** the three statistics and the stamp — so a target protocol that re-adds the
  prefix synchronously from inside its interrupt cannot, but one that inspects the table can
  already see the prefix gone;
* the three delete statistics are written for `Local` routes too, because the delete path has no
  protocol guard. VERIFIED (and already recorded in spec-ip-icmp 13.8);
* the default-network re-evaluation is **not** unconditional: it runs only on the two early exits
  of the backup branch — a missing install-procedure record, and a classful destination that the
  fast-address conversion rejects (8.3.2). The successful-promotion path does not call it, because
  the promoted protocol's own `add()` does;
* when the install-procedure record cannot be found the entry is **not** dropped. A recoverable
  simulation error is raised and the function returns success, leaving the entry in the tree with
  administrative distance infinity, one fewer backup, and its old next hops — a poisoned entry that
  any later `add()` will win (case 3). VERIFIED [ip_cmn_rte_table.ex.c]. That is a defect; see
  deviation 22.21.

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

Note what the handle struct buys: the registry **discovery** runs once per protocol per node, while
the protocols are woken, and a promotion then only reads an attribute off a handle it already
holds. A discovery walks every process registered in the whole simulation under one network-wide
lock, so an implementation that discovers per promotion pays O(processes in the simulation) for
every withdrawal that has a backup — which is what a convergence storm consists of. Our
implementation installs the record it can resolve locally in phase 3 and consults that first, and
memoises a successful registry discovery per protocol; a *failed* one is not memoised, because the
owner's process may simply not have reached its own phase 3 yet.

#### 8.3.2 Which install procedure is called

| Owner | Form | Arguments |
|---|---|---|
| Static, RIPng, BGP, IS-IS, OSPF | prefix form | (table handle, common table, destination prefix) |
| RIP, IGRP, EIGRP, custom | classful form | (fast-address index of the destination network, table handle, common table, destination address, mask) |

VERIFIED [ip_cmn_rte_table.ex.c, the promotion branch]. For the classful form the destination must
be convertible to a "fast address" (a known classful network of the simulation); if it cannot be,
nothing is re-installed and the entry is left poisoned as described in 8.3. The guard reads
"the conversion succeeded **or** the protocol's printed name is `IS-IS` or `EIGRP`", so in the code
two protocols are exempt — but IS-IS is reached through the prefix form and never enters this
branch, which leaves **EIGRP as the only effective exemption**. VERIFIED [ip_cmn_rte_table.ex.c,
the string comparisons in the guard and the protocol list of the branch above it]. The conversion
itself is described in 26.9.

### 8.4 Updating a route in place

```
entry_update(table, prefix, old_next_hop, proto, new_next_hop, new_port_info, new_metric, src_obj):
    if new_next_hop is the IPv4 "invalid address" literal: new_next_hop = INVALID
    lock(table)
    if mask_len == 0 and family == IPv4 and not VRF:
        s = default_route_update(...); unlock; return s
    if not exact_lookup(prefix, &entry): unlock; return FAILURE
    if entry.route_src_proto != proto:
        # NOT a failure: the caller only holds a backup, so refresh the backup's source object
        s = backup_src_obj_update(entry, proto, src_obj)
        unlock; return s
    entry.route_src_obj_ptr = src_obj                      # unconditional
    if new_next_hop is valid:
        next_hop_list_update(table, entry, old_next_hop)   # keep only the named hop
    changed = next_hop_update(entry, old_next_hop, new_next_hop, new_port_info, new_metric, table)
    if not changed: unlock; return FAILURE
    write Route Table.Number of Next Hop Updates = 1
    write Route Table.Total Number of Updates    = 1
    stamp_last_update(table, "Updated <proto> route to destination <prefix>")
    if entry has DEFAULT_NETWORK flag: default_network_route_update(table, entry)
    redistribute(table, entry, UPDATE, INVALID)            # ALWAYS plain UPDATE
    unlock; return SUCCESS
```

VERIFIED [ip_cmn_rte_table.ex.c, the entry-update function, read end to end]. Three points the
earlier draft of this section got wrong and an implementation must get right:

* a call from a protocol that is **not** the owner is not an error — it updates that protocol's
  backup record's source-object pointer and returns, which is how a protocol keeps a route-map
  match target alive while it sits in the backup list;
* supplying a valid new next hop first **collapses the hop list down to the named old hop** and
  only then rewrites it, so an entry with several hops loses all but one. The helper that does it
  raises a *recoverable* simulation error naming the update operation if that leaves the list empty
  — and then leaves the empty entry in the tree, which is deviation 22.22: our implementation
  leaves the hop list untouched instead and returns FAILURE.
  VERIFIED [ip_cmn_rte_table.ex.c, the next-hop-list-update function];
* the redistribution type is **always** `UPDATE`, never `UPDATE_DIRECT` — the file's own comment
  says a connected route's next hop never changes, so the case is not handled. A connected entry
  updated through this entry point therefore produces a plain `UPDATE`, unlike every other write
  path.

### 8.5 Route ageing — there is none

The routing core has **no ageing and no expiry**. A route entry's `route_insert_time` and each next
hop's `route_insert_time` are recorded and are exported (column 8 of section 16.3), but nothing
ever reads them to decide that a route is stale. There is no timer, no sweep and no garbage
collection. VERIFIED: the two insert-time fields are written in the entry-create, next-hop-add and
entry-replace functions and read only by the export writer and the route-map match callbacks; the
whole route table schedules exactly one event, the redistribution interrupt of 13.6 (section 21).

A route therefore leaves the table through exactly four doors, and an implementation that adds a
fifth will diverge:

| Door | Caller | Section |
|---|---|---|
| the owning protocol withdraws one next hop | the protocol's own expiry/SPF/decision process | 8.1 |
| the owning protocol withdraws the whole route | the protocol | 8.2 |
| a non-owner withdraws, removing its backup | the protocol | 8.2 |
| an interface or link goes down, deleting the connected and local routes of that physical interface and all its sub-interfaces | the IP root, from an observer event | 5.5, 12 |

plus the whole-family clear, which is a configuration/teardown operation rather than a routing
event. VERIFIED [ip_cmn_rte_table.h, the clear function; ip_cmn_rte_table.ex.c, it clears the tree
with the entry-free procedure and destroys the destination cache].

So every ageing constant an implementer may be looking for — RIP's 30 s update / 180 s invalid /
120 s flush, OSPF's 3600 s MaxAge and 1800 s LSRefresh, BGP's 60/180 s keepalive and hold, EIGRP's
hold time — belongs in that protocol's own spec, and each protocol must call one of the two
withdrawal entry points when its own timer fires. The core's only contribution to convergence
timing is that the withdrawal is **synchronous**: by the time the protocol's call returns, the
backup has been promoted (8.3) and the redistribution interrupts for the current instant have been
scheduled.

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

**Invalidation is per next hop, never a scan.** Every next hop carries the list of cache keys that
currently resolve to it (`table_key_lptr`, section 6.3), and every write path that changes a next
hop drops exactly that hop's keys: the hop deletion, the hop-list collapse of 8.4, the entry
replacement of 7.3, and — for every hop of the entry at once — the entry withdrawal of 8.3 and the
gateway change of 10.3. So the cost of a route change is the number of flows cached *on that route*
and not the size of the cache, and a route change never disturbs a flow that resolved to a
different prefix. VERIFIED [ip_cmn_rte_table.ex.c, the key-list add and the two removal helpers,
and their six call sites]. Our implementation keeps the reverse index per *prefix* rather than per
next hop, which coincides with the model everywhere the model clears a whole entry's hops; the two
sites that clear one hop's keys (the hop deletion and the hop-list collapse) therefore invalidate
the prefix's other flows as well, one unnecessary re-resolution each. Those flows re-resolve to the
same prefix, so they keep their next hop and spend no RNG draw, and the result is unchanged.

Two consequences an implementation must not get wrong, because both change results:

* a **whole-cache clear** on any route change makes every unrelated per-destination flow
  re-resolve. A flow whose entry has several next hops then spends one extra draw of its calling
  process's RNG stream, which shifts every later draw of that process;
* a **gateway-of-last-resort change** clears only the old gateway's own next hops' key lists, and
  only when the old gateway was a true 0/0 route — not the whole cache.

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
maximum lookup index of 14, i.e. at most 15 resolution steps; exceeding either logs the
recursive-lookup entry of section 20 and fails the lookup. VERIFIED [spec-ip-icmp 13.3, which I
re-checked against the recursive-lookup function for this spec]. A 0/0 route cannot take part in
the resolution, because the default is only reachable through the tree-miss branch of 9.1 and the
resolution explicitly rejects a default entry (section 10.2).

The function's own header documents a second stopping rule that the earlier draft of this section
missed. In my own words: when the caller does *not* ask for the route entry, the next hop that comes
back is guaranteed to be directly connected; when the caller *does* ask for the entry, the recursion
also stops at an entry with **more than one** next hop. So when the caller asks for the entry, each
level additionally does this:

```
n = hop_num(table, entry)                        # the CAPPED count of 9.3
if n == 0: return FAILURE
if n > 1:
    find the first i in 0 .. n-1 whose hop's port info is NOT defined   # list order, no draw
    if there is none:
        return SUCCESS with the entry            # every hop is on-link: the caller load-balances
    *next_hop = hop(i).next_hop                  # only the ADDRESS is replaced
# then the ordinary test: if *port_info is defined, return SUCCESS
```

VERIFIED [ip_cmn_rte_table.ex.c, the recursive-lookup function's multi-next-hop branch; its own
comment gives the reason, which in my own words is that the return convention has no way to say
"use only these hops of this entry", so the function either hands over an entry whose hops are all
usable or keeps recursing]. Two details that change results:

* the hop the recursion follows is the **first** unresolved one in list order, not the one the
  level's own weighted draw picked, so the resolution can end somewhere else entirely;
* only the next-hop *address* is replaced. The port info is still the one the level's lookup wrote
  for the hop **it** picked, so if that hop happened to be directly connected the recursion ends
  right there and returns the first unresolved hop's address beside the picked hop's interface.
  That is a defect of the original, but it is not switchable here: it is the only behaviour, and a
  caller that wants a guaranteed-connected next hop asks for the next hop instead of the entry.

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
    # ALWAYS the 0.0.0.0/0 literal: the add path of section 7 reaches this function on a mask
    # length of 0 alone, so a protocol offering <network>/0 still produces a 0.0.0.0/0 candidate.
    # Only the default-NETWORK path of 10.4 keeps the network address in the key.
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

The reachability test is **exactly** "the lookup of the next hop failed, or the entry it found has
mask length 0" — a pure prefix-length test, nothing to do with the CANDIDATE_DEFAULT flag. That
flag sits on ordinary *tree* entries that happen to resolve a default network (10.4 point 3), and
such an entry resolves anything else perfectly well; reading the flag as "unresolvable" files every
0/0 route pointing through it under the unresolved candidates and leaves the node with no gateway
of last resort from it. The same test, with the same wording, governs the static-route resolution
of 11.3 and both re-checks of 10.5. VERIFIED [ip_cmn_rte_table.ex.c, the guard in the default-route
add and its `is default` macro, which is a mask-length comparison and nothing else].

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
    # the candidate's key keeps the NETWORK address but a ZERO mask: <network>/0
    cand = entry_create(<network_address>/0, proto = (Default,0), distance = INFINITY, src = nil)
    free cand.next_hop_list; cand.next_hop_list = nil        # it will borrow the resolver's

    if lookup(table, network_address) fails or the hit is itself a default:
        append cand to table.unresolved_default_routes; return

    if network_address is classful:
        if classful_entry_exists(table, network_address, &resolver):   # the MAJOR-network route
            append cand to table.resolved_default_routes
            set DEFAULT_NETWORK and CANDIDATE_DEFAULT on **resolver**
            cand.admin_distance = resolver.admin_distance
            cand.next_hop_list  = resolver.next_hop_list     # SHARED BY REFERENCE
            new_default_route_handle(table, cand)            # incremental, see below
        else:
            append cand to table.unresolved_default_routes
    else:
        append cand to table.unresolved_default_routes
        major = natural network of network_address
        if no entry for `major` exists:
            # a side effect that is easy to miss: a STATIC route is installed
            static_route_add(table, table.static_table, major, next_hop = network_address,
                             port_info = local_network_lookup(network_address),
                             admin_distance = 1)
```

VERIFIED [ip_cmn_rte_table.ex.c, the default-network-add, classful-entry-exists,
new-default-route-handle and default-network-route-resolve functions]. Five facts to copy exactly:

1. the candidate is a **separate entry** whose prefix is `<network>/0` — the network address with a
   zero-length mask. It is **appended** to the list, not folded in by the `default_route_list_add`
   of 10.2: every default network is owned by the one pseudo-protocol `Default`, so folding would
   leave a single candidate and rule 4 of 10.3 could never fire (28.5). Because its mask length is 0 it answers "is a default" like a real 0/0 route,
   and because its *address* is the network it can be told apart from one; that is what rule 4 of
   10.3 compares and what the 19.1 reason strings print;
2. its next-hop list is the resolver's list, **shared by pointer, not copied**. The candidate
   therefore tracks the resolver's metric automatically, which is why the update function below
   only has to copy the administrative distance;
3. it is the **resolver** that gets the `DEFAULT_NETWORK` and `CANDIDATE_DEFAULT` flags, not the
   candidate; the *resolve-later* path (10.5) additionally sets the resolver's `DEFAULT` flag and
   points the candidate's `route_src_obj_ptr` at the resolver;
4. the gateway choice is updated **incrementally**: if there is no gateway of last resort yet the
   candidate simply becomes it (and becomes the best default route as well if its address is
   0.0.0.0); otherwise a full re-scan runs only when the candidate beats the current gateway;
   otherwise only the best-default-route pointer may move. VERIFIED
   [ip_cmn_rte_table.ex.c, the new-default-route-handle function]. The full
   `gateway_of_last_resort_update` of 10.3 is reached from the delete paths and from the
   default-network update;
5. a **non-classful** default network is never resolved immediately, and if the node has no route
   to its natural network the table installs a static route to that natural network via the
   configured address at administrative distance **1**. That static route is a visible FIB entry
   with a `Static` owner, counted in `Size`.

When the resolving entry's distance later changes, a dedicated update function finds the candidate
whose address matches the entry's, copies the new administrative distance (the metric needs no
copy, see point 2) and re-runs the full gateway choice. VERIFIED [ip_cmn_rte_table.ex.c, the
default-network-route-update function, which is the one called from the three places in the add
path of section 7 and from the next-hop delete and update paths].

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
`resolved_routes_check`].

The static half of the deletion check is more than a list move, and an implementation that only
moves the row leaks a duplicate next hop on every flap:

```
resolved_static_routes_check(table, gone):
    family = family of gone.dest_prefix                     # only this family is scanned
    temp = []
    for each row in static_table.resolved_static_route_lists[family]:    # in list order
        if not gone.dest_prefix contains row.next_hop: continue
        if row.next_hop is Null0 or INVALID: continue        # it was never resolved by a route
        alt = lookup(table, row.next_hop)
        if alt not found or alt is a default:                # mask length 0
            remove row from the resolved list; append row to temp
        else:
            set alt's STATIC flag                            # the new resolver inherits it
    for each row in temp:                                    # only after the scan: the deletes recurse
        append row to static_table.unresolved_static_route_lists[family]
        entry_delete(table, row.dest_prefix, row.next_hop, Static)      # the 8.1 entry point
```

VERIFIED [ip_cmn_rte_table.ex.c, the resolved-static-routes check: the containment pre-filter, the
temporary list that keeps the recursion safe, the `else` arm that re-flags the alternative route,
and the entry-delete call that withdraws the row's forwarding entry]. Withdrawing the forwarding
entry is what makes the recovery path of 11.3 re-*create* the route: without it the re-install
finds the prefix still owned by `Static` at the same administrative distance and insertion case 2
appends the same next hop a second time, once per flap, unbounded. **Both** checks short-circuit on a VRF table, not only the deletion one,
and the addition check also skips the static sub-check when the node has no static table and skips
the default sub-check for IPv6 and for an empty unresolved list. VERIFIED [ip_cmn_rte_table.ex.c,
the guards at the head of `unresolved_routes_check`].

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

The IPv4 table as `ip router parameters` defines it has **seven** columns, in this order:

| Column | Meaning |
|---|---|
| `Destination Address` | prefix address; invalid or multicast rows are skipped |
| `Subnet Mask` | dotted mask, or the symbol `Class Based` = the natural mask of the destination |
| `Next Hop` | an address, an interface name, or the symbol `Null0` |
| `Administrative Weight` | the admin distance of the resulting route |
| `VRF Name` | the VRF this row belongs to |
| `Route Tag` | a tag carried on the route |
| `Community` | `Not Specified`, `NO_ADVERTISE`, `NO_EXPORT`, `NO_EXPORT_SUBCONFED` |

and the IPv6 table (`V6 Static Routing Table`, a **host**-side attribute) has four:
`Destination Address`, `Prefix Length`, `Next Hop`, `Administrative Weight`.

VERIFIED [ip_dispatch.pr.m, the recovered column sequences of both tables; spec-ip-icmp 13.4 for
the parser's treatment of the first three]. The table attribute's own default is `None` (an empty
table). VERIFIED [ip_dispatch.pr.m]. The column defaults are in 18.3. `Route Tag` and `Community`
are out of scope for this spec (the core never reads them).

### 11.3 Installing a static route

```
static_route_add(table, static_table, prefix, next_hop, port_info, admin_distance):
    row = {dest_prefix: copy(prefix), next_hop: copy(next_hop), admin_weight: admin_distance}
    # note: the row's `valid` field (6.3 of the static table, 11.1) is never written here

    if mask_len(prefix) == 0 and family == IPv4:
        add(table, row, prefix, next_hop, port_info, metric 0, STATIC, admin_distance)
        return               # straight to the default handler, 10.2; the row is NOT listed

    if next_hop is Null0, invalid, or an unnumbered interface's address:
        add_route = true;  flag_route = false
    elif lookup(table, next_hop) fails or the hit is a default route:
        append row to static_table.unresolved_static_route_lists[family]; return
    else:
        add_route = flag_route = true

    append row to static_table.resolved_static_route_lists[family]
    add(table, row, prefix, next_hop, port_info, metric 0, STATIC, admin_distance)
    if flag_route: set STATIC flag on the route that resolved the next hop
```

VERIFIED [ip_cmn_rte_table.ex.c, the static-route-add function]. Three details:

* the source object handed to the table is the configuration **row**, not nil;
* the resolver's `STATIC` flag is set **after** the `add()` returns, so anything the add triggers
  (the unresolved re-check of 10.5, a redistribution interrupt) runs before the flag exists;
* a `/0` static row is handed straight to the default handler and is put on **neither** list, so it
  can never be re-installed through the install procedure of 11.4.

Metric **0** when the route is first installed and the literal **1** when it is re-installed
through the install procedure during backup promotion — both are literal zeros and ones in the two
call sites. VERIFIED [ip_cmn_rte_table.ex.c passes a literal 0 at both of its add sites;
ip_rte_table_v4.ex.c passes a literal 1 in the install procedure]. `ip_rte_support.h` does declare
a static-route metric constant whose value is 0, but the only place that uses it is the **VRF**
branch of the static-table parser; the main path does not. VERIFIED (the grep: one use in
ip_rte_table_v4.ex.c, inside the VPN-site branch).

A static route whose next hop is an interface name, Null0 or an unnumbered interface skips
resolution entirely and is installed immediately. VERIFIED [ip_cmn_rte_table.ex.c, the guard
before the resolution lookup].

### 11.4 The static install procedure

The IP root publishes the static table's `{table handle = the static table, install proc}` record
as the registry attribute `routing information` on IP's **own** registry record, which is how the
promotion path of 8.3.1 reaches it. VERIFIED [ip_dispatch.pr.c, the publication; ip_cmn_rte_table.ex.c,
the Static case of the promotion switch uses IP's own record handle].

The procedure itself is the *prefix* form (8.3.2) and is simple:

```
static_install(static_table, cmn_table, dest_prefix):
    family = family(dest_prefix)
    for each row in static_table.resolved_static_route_lists[family]:        # in list order
        if row.dest_prefix == dest_prefix:
            port_info = local_network_lookup(row.next_hop)
            add(cmn_table, src_obj = row, dest_prefix, row.next_hop, port_info,
                metric = 1, proto = Static, admin_distance = row.admin_weight)
    return SUCCESS
```

VERIFIED [ip_rte_table_v4.ex.c, the route-install function]. Two consequences: the source object
handed to the table is the **static row** (so a route map matching a static route matches the
configuration row, which is why the static package registers its own access/match/print callbacks),
and because the loop does not stop at the first hit, **two configured static rows with the same
prefix are both re-installed** — the second becomes a second next hop at metric 1. A plain
configuration parse would have produced the same two hops at metric 0; after a promotion they both
read metric 1.

The static package registers its own route-map callbacks and print procedure for protocol code 7 at
table-creation time, mirroring what the route table does for code 0. VERIFIED
[ip_rte_table_v4.ex.c, the two registrations; ip_cmn_rte_table.h declares the static access, match
and print entry points]. Note that the creator of a dynamic-routing-info record initialises the
table handle and the classful install procedure but **not** the prefix-form procedure. VERIFIED
[ip_rte_table_v4.ex.c, the record creator]. The allocation is zero-filled, so the field is nil
rather than garbage, but an implementation should initialise both explicitly.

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
  another protocol's backup route for the same prefix. The withdrawal is the mirror image of the
  insertion above, and both details matter:

```
entry_delete(table,                                        # the ONE-NEXT-HOP entry point of 8.1
    prefix   = the address range of that address,          # /32 on a MANET interface, as on insert
    next_hop = the interface's own address,                # the hop the insert used
    proto    = Directly Connected)
if mask_len != 32:                                         # the same guard as the insert
    entry_delete(table, address/32, same next hop, proto = Local)
```

VERIFIED [ip_dispatch.pr.c, the one insert/withdraw function: the withdrawal rebuilds the MANET
/32 before the delete exactly as the insertion does, the `Local` pair sits inside the same
"mask is not /32" guard, and both deletes are the four-argument entry-delete, never the
three-argument whole-route delete]. Two consequences an implementation must not lose:

  * because the withdrawal goes through 8.1 and not 8.2, each entry writes
    `Number of Next Hop Updates` once and `Total Number of Updates` **twice** (8.1), on top of the
    `Number of Route Deletions` and `Size` samples of the entry removal itself;
  * a MANET interface never had a route to its configured range and never had a `Local` route, so
    deleting the configured range, or deleting the /32 as `Local`, removes nothing — and because a
    delete aimed at a protocol that does not own the prefix is a silent success (8.2), the mistake
    leaves a connected route over a dead link and reports it as removed.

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

VERIFIED [ip_cmn_rte_table.ex.c, the entry-redistribute function, read end to end]. The three
UPDATE_DIRECT cases above are the three branches of that function's first half, named here the way
I understood them rather than the way the file labels them; the branch conditions are as read.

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
  route is not injected into a target configured for EBGP only. The variable it tests is the *raw,
  un-normalised* protocol code — of the route on a normal row, and of the removed protocol on a
  withdrawal row — taken from the original entry and not from the copy, whose codes have been
  normalised. So the filter can suppress a withdrawal as well as an update, but it has no effect at
  all on the UPDATE_DIRECT path, which never consults it. When the filter does suppress an
  injection the per-target copy is simply dropped on the floor and leaked; behaviourally it is as
  if the target had been skipped. VERIFIED [ip_cmn_rte_table.ex.c, the final `if` of the loop];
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

---------------------------------------------------------------------------------------------------

## 14. Metric translation per protocol pair and the redistribution filters

The metric a redistributed route gets is **not** computed by the routing core. The core only
*stores* it, per (source process, target process, address family), and hands it back to the target
protocol on request. Everything in this section is read from the configuration side.

### 14.1 The configuration shape every protocol shares

Each routing protocol has a sub-tree named **`Redistribution`** — *not* `Route Redistribution`,
which appears in no model file of the extracted library. VERIFIED (the grep: zero occurrences of
`Route Redistribution` in rip_v3.pr.m, ospf_v2.pr.m, eigrp.pr.m, bgp.pr.m, isis.pr.m and
igrp.pr.m; `Redistribution` is the name both the attribute tree and the reading code use, and
rip_v3.pr.c fetches the sub-tree by exactly that name from the process-parameters object). Its
shape, read off OSPF's, which is the richest (RIP, IGRP, EIGRP, BGP and IS-IS have the same
skeleton):

| Attribute | Default | Values |
|---|---|---|
| `Redistribution` | **Disabled** | Disabled, Enabled (and an "edit" compound) |
| ` Default Metric` | **Not Configured** | an integer, or Not Configured |
| ` Routing Protocols` | **None** (and in the per-row form `All w/ Default Metric`) | a compound with one row per source protocol |
| ` Redistribution Limit` | **None** | an integer cap — present on **OSPF, EIGRP and IS-IS only**; RIP, IGRP and BGP have no such attribute. VERIFIED (the grep over the six model files) |

and one row per source protocol — `Directly Connected`, `Static`, `IGRP`, `EIGRP`, `IS-IS`, `BGP`,
`RIP`, `RIPng` and (for non-OSPF protocols) `OSPF` — whose value is one of

| Row value | Meaning |
|---|---|
| **`No Redistribution`** (the default for every row) | do not accept routes from that protocol |
| `Redistribute w/ Default` | accept them and use this protocol's `Default Metric` |
| *(edit)* | a compound with the per-pair settings below |

and the per-pair compound:

| Sub-attribute | Default | Meaning |
|---|---|---|
| `Redistribution` | Enabled (inside an edited row; the enclosing tree's own default is Disabled) | per-pair on/off |
| `Metric` | **`Use Default Metric`** | the metric to stamp on routes from this pair |
| `Route Filter` | **None** | the prefix list applied to this pair — the model's equivalent of a "distribute-list out" |
| `Route Map / Route Policy` | **None** | the route map applied to this pair |
| `Subnet Redistribution` | **Enabled** | when disabled, only non-subnetted (classful) prefixes are redistributed |
| `Metric Type` | **`External Type-2`** | OSPF only: External Type-1 or External Type-2 |
| `Process Tag` | — | OSPF only: which OSPF process is the source |
| `AS Number` | — | EIGRP only: which EIGRP process is the source |
| `Redistribution Type` | — | BGP as the *source* only: EBGP only, or IBGP and EBGP |

VERIFIED [ospf_v2.pr.m, the recovered attribute tree with these names, defaults and symbol labels —
the per-pair defaults `Use Default Metric`, `None`, `None`, `Enabled` and `External Type-2` were
each decoded from their own default record; rip_v3.pr.c reads exactly `Redistribution`,
`Process Tag`, `AS Number`, `Metric`, `Redistribution Type` and `Route Map / Route Policy` from the
per-pair row]. `Subnet Redistribution` is **OSPF-only** (it appears in no other protocol's model
file). The help text of OSPF's `Redistribution` does say that Enabled allows updates from all other
protocols with an OSPF metric of 20 applied. VERIFIED [ospf_v2.pr.m, the attribute's help text];
UNVERIFIED where that 20 comes from in code — it is not the header constant of 14.5.

### 14.2 The algorithm a protocol runs once per source protocol

```
redist_set(ip_route_table, my_proc_id, source_protocol, redist_subtree, my_default_metric):
    src_name = name of source_protocol in the configuration tree
                 # "Directly Connected", "Static", "BGP", "OSPF", "EIGRP", "IGRP", "IS-IS"
    if source_protocol == my own protocol and my protocol has one process only: return
    if source_protocol is Custom:
        install_matrix_entry(table, to = my_proc_id,
                             from = (Custom, AS 0), metric = my_default_metric,
                             bgp_type = NOT_BGP)        # the IPv4-only installer form
        return                                   # custom protocols are accepted unconditionally
    if source_protocol is not one of the seven named above: return    # the switch's default arm

    row_set   = attribute(redist_subtree, src_name)
    num_rows  = child_count(row_set)
    if num_rows > 1 and source_protocol not in {EIGRP, OSPF}: num_rows = 1
    for i in 0 .. num_rows - 1:
        row = child(row_set, i)
        if not row.Redistribution: continue
        if source_protocol == OSPF:  as_number = process_index(row."Process Tag")
        elif source_protocol == EIGRP: as_number = row."AS Number"
        else: as_number = 0
        from_id = (source_protocol << 32) | as_number
        if from_id == my_proc_id: continue        # a process never redistributes itself
        metric = row."Metric"
        if metric == NOT_CONFIGURED:
            if my_default_metric == NOT_CONFIGURED:
                my_default_metric = vendor_default_metric(source_protocol, my_protocol,
                                                          vendor, os_version)      # 14.3
                interpret(my_protocol, &my_default_metric, &enabled)               # 14.4
                if not enabled: continue
            metric = my_default_metric
        if source_protocol == BGP:
            bgp_type = is_vrf(table) ? IBGP_AND_EBGP : row."Redistribution Type"
        else:
            bgp_type = NOT_BGP
        route_map = (row."Route Map / Route Policy" != "None")
                      ? route_map_by_label(module_data.rte_map_table, that label) : nil
        if metric == INVALID (-7):
            if route_map is nil: continue
            if route_map has no "set metric" statement: continue
        install_matrix_entry(table, to = my_proc_id, from = from_id, metric = copy of metric,
                             bgp_type = bgp_type, family = IPv4, route_map = route_map)
```

VERIFIED [rip_v3.pr.c, the per-source redistribution-configuration function, read end to end].
BGP and RIPng do the same with the address-family-aware installer. VERIFIED [bgp.pr.c, rip_ng.pr.c,
the same installer calls].

`install_matrix_entry` itself is deliberately dumb, and an implementation that makes it clever
changes observable behaviour:

```
install_matrix_entry(table, to, from, metric, bgp_type, family, route_map):
    if metric is nil: return                        # "not configured" never reaches the matrix
    row = matrix_row_search(table, from)
    if row is nil: row = matrix_row_create(from); insert it in ascending `from` order
    info = redist_info_create(to, metric, bgp_type) # ALWAYS a fresh record
    set exactly the one `family` flag on info
    info.rte_map_entry = route_map
    append info at the TAIL of row.redist_routeproc_lptr
```

VERIFIED [ip_cmn_rte_table.ex.c, the installer: the nil-metric early return, the search for the
SOURCE row only, the unconditional record creation, the single family set and the tail insert].
There is **no** search for an existing (source, target) pair and **no** "a process never
redistributes into itself" test — rule 1 below is the protocol-side algorithm's, applied before
the call. Three observable consequences:

* configuring one pair for IPv4 and then for IPv6 leaves **two** one-family records, not one
  two-family record. The row's record count is what the owner-change withdrawal split of 13.4
  counts, so folding them shifts the index at which the target list turns into withdrawals;
* configuring one pair and family twice leaves two matching records, so the target protocol
  receives **two** interrupts per route change;
* "metric not configured" is represented by a nil pointer in the real signature and is rejected
  here. Our `install_redist_matrix_entry` takes the metric by value, so that state cannot reach
  the core at all; `configure_redistribution` is where it is handled (rule 3 below).

Five rules an implementation must carry over:

1. **A process never redistributes into itself**, and a protocol with a single process skips its own
   row entirely.
2. **A metric of "not configured" at both levels falls back to a vendor/OS table** (14.3) and the
   fallback can turn redistribution *off*.
3. **A route map with a `set metric` statement substitutes for a missing metric**; without it an
   invalid metric means the pair is simply not installed. There is no "redistribute with metric 0".
4. **Multiple source processes are only honoured for OSPF and EIGRP**; for every other source
   protocol only the first configuration row is read, even if the GUI shows more.
5. `Directly Connected` is a source protocol like any other and is configured in the same table.

### 14.3 The vendor/OS default-metric matrix

When no metric is configured anywhere, the model consults a shared table indexed by
(source protocol, target protocol, vendor, OS version). Its shape:

| Property | Value |
|---|---|
| source protocols | 8: BGP(0), EIGRP(1), IGRP(2), IS-IS(3), OSPF(4), RIP(5), Connected(6), Static(7) |
| target protocols | 6 |
| per vendor | a list of (minimum OS version, maximum OS version, 8×6 integer matrix) |
| unknown vendor | treated as Cisco |
| where the numbers live | a data file loaded at start-up, not in the model library |
| "infinity" | 1.0 × 10²⁰ |

VERIFIED [dci_redistribution.h, the protocol and interface-type enumerations, the matrix
dimensions and the infinity constant; ip_rte_support.ex.c, the wrapper that maps the route-table
protocol codes onto those enumerations and defaults the vendor to "unknown" = Cisco].
**UNVERIFIED: the numbers themselves.** They are read from an external data file that is not part
of the extracted standard-model library, so I could not read a single cell of the matrix.

### 14.4 The metric sentinels and how each protocol interprets them

The matrix cell is a plain `int`. A value in [−7, −1] is one of the *codes* below; **any other
value is an ordinary metric** and the pair is redistributed with it, which is the whole purpose of
the matrix. The interpretation switch has one arm per code and a `default: break` that leaves the
metric untouched and redistribution enabled — so "the cell is a number" is the ordinary case and
the codes are the exceptions, not the other way round. VERIFIED [ip_rte_support.ex.c, the
default-metric getter returns the raw cell and every inner switch of the interpretation ends in
`default: break`].

The codes are:

| Code | Name |
|---:|---|
| −1 | no redistribution |
| −2 | use the IGP metric |
| −3 | native metric |
| −4 | use the redistributed protocol's metric |
| −5 | use the interface information (bandwidth/delay/…) |
| −6 | use the route map |
| −7 | error |

VERIFIED [dci_redistribution.h]. The route table's own metric-code enumeration, which is what the
protocols store, is a *different* set with overlapping values:

| Code | Name |
|---:|---|
| −7 | invalid metric |
| −6 | no default metric |
| −5 | use interface-info metric |
| −4 | use native metric |
| −3 | use the redistributed protocol's metric |
| −2 | use the IGP metric |

VERIFIED [ip_rte_support.h, the default-metric-code enumeration]. The translation between the two
is a per-target-protocol switch:

| Target | −1 no redist | −2 use IGP | −3 native | −4 use redist proto | −5 use iface info | −6 use route map | −7 error |
|---|---|---|---|---|---|---|---|
| BGP | off | use IGP metric (−2) | off | use IGP metric (−2) | off | invalid (−7) | off |
| OSPF | off | use redist-proto metric (−3) | off | use redist-proto metric (−3) | off | invalid (−7) | off |
| EIGRP | off | off | use iface-info metric (−5) | off | use iface-info metric (−5) | invalid (−7) | off |
| IGRP | off | off | use iface-info metric (−5) | off | use iface-info metric (−5) | invalid (−7) | off |
| IS-IS | off | use redist-proto metric (−3) | off | use redist-proto metric (−3) | off | invalid (−7) | off |
| RIP, RIPng | off | use redist-proto metric (−3) | off | use redist-proto metric (−3) | off | invalid (−7) | off |
| Directly Connected, Static | *(no translation; the code is passed through)* | | | | | | |
| *any other value* | *(an ordinary metric: enabled, unchanged, for every target)* | | | | | | |

VERIFIED [ip_rte_support.ex.c, the metric-interpretation switch, every case read]. Note the
commented-out "native metric" handling for EIGRP and IGRP: the model deliberately substitutes the
interface-info metric because native metric configuration is not implemented. VERIFIED (the
commented line is right there next to the substitution).

### 14.5 The legacy per-protocol default metrics

The header also declares five fixed redistribution metrics and the OSPF external metric types:

| Constant | Value |
|---|---:|
| RIP external route metric | 0 |
| IGRP external route metric | 1 000 000 000 |
| EIGRP external route metric | 1 000 000 000 |
| BGP external route metric | 0 |
| OSPF external route metric | 100 |
| OSPF external metric type: unused / type 1 / type 2 | −1 / 1 / 2 |
| OSPF external metric type default | 2 (External Type-2) |

VERIFIED [ip_cmn_rte_table.h]. **But**: a grep over every `.c` and `.h` of the extracted library
finds no reader for the five metric constants — only the two metric-type constants are used (by
OSPF, to turn the configured type into its AS-external LSA link type). So the five numbers are
dead configuration in 14.5 and must not be implemented as live behaviour; the live path is 14.2.
VERIFIED (the grep).

### 14.6 The two filters applied to a redistributed route

| Filter | Where it lives | What it does |
|---|---|---|
| `Route Filter` (a prefix list) | per (source, target) pair | drops prefixes the list denies; for a link-state protocol it is the only filter that can be applied, and it applies to redistributed routes only |
| `Route Map / Route Policy` | per (source, target) pair, stored in the matrix entry | matches and *alters* the route (section 15) |

VERIFIED [ospf_v2.pr.m, the two attributes and their help text; ip_cmn_rte_table.h, the matrix
entry stores the route-map pointer]. The prefix list is **not** stored in the matrix entry — only
the route map is. UNVERIFIED where the prefix list is applied; I did not find its application site
in the route-table code, which suggests each protocol applies it itself.

There is also a *global* warning: when redistribution is enabled with the default metric and the
default metric was left at 0, the model writes a one-off log entry naming the source protocol, the
target protocol and the node, and says the default metric should be set. VERIFIED
[ip_notif_log_support.ex.c, the redistribution-default warning, guarded by a static flag so it is
written at most once per simulation; eigrp.pr.c is one caller].

---------------------------------------------------------------------------------------------------

## 15. Route maps, prefix lists, access lists, policy routing

### 15.1 The three policy flavours

| Type | Used for |
|---|---|
| route map | the classic IOS route-map: match/set terms applied to routes and to packets |
| firewall filter | the Juniper-style filter |
| RPL | the IOS-XR routing policy language |

VERIFIED [ip_rte_map_support.h, the policy-type enumeration]. A policy handle is a tagged union of
a route-map entry and an RPL entry. VERIFIED [same header].

### 15.2 Structure of a route map

```
RouteMapTable = string hash: label -> RouteMapEntry
RouteMapEntry { label, term_array[], term_count, next_label }
RouteMapTerm  { term_name, match_info[], set_info[], action, match_count, set_count }
MatchInfo     { match_property, match_condition, union{int, string, value array} }
SetInfo       { set_attr, set_oper, value* }
ValueArray    { count, union{ filter entries (name + list ptr), (except, address range) pairs,
                              numeric ranges } }
```

VERIFIED [ip_rte_map_support.h, the five structures].

Term actions:

| Value | Action |
|---:|---|
| −1 | no action (the term did not match) |
| 0 | permit |
| 1 | deny |
| 2 | go to the next term |
| 3 | go to the next map (the entry's `next_label`) |
| 5 | accept |
| 6 | discard |
| 7 | reject |

VERIFIED [ip_rte_map_support.h, the action enumeration — note that 4 is not used].

Set operations: set-as, add-to, subtract-from, prepend. VERIFIED [same header].

### 15.3 Match properties

| Value | Property | | Value | Property |
|---:|---|---|---:|---|
| 0 | none | | 20 | IP precedence |
| 1 | IP address | | 21 | neighbour |
| 2 | AS path | | 22 | interface |
| 3 | community | | 30 | destination MAC |
| 4 | AS-path length | | 31 | DSCP |
| 5 | MED | | 32 | fragment offset |
| 6 | next hop | | 33 | ICMP code |
| 7 | origin | | 34 | ICMP type |
| 8 | route type | | 35 | IP protocol |
| 9 | redistribution source protocol | | 36 | fragment flags |
| 10 | route tag | | 37 | IP options |
| 11 | metric | | 38 | TCP flags |
| 12 | LSA type | | 39 | keyword |
| 13 | packet length | | 40 | port |
| 14 | source IP address | | 41 | source MAC |
| 15 | destination IP address | | | |
| 16 | not applicable | | | |
| 17 | source port | | | |
| 18 | destination port | | | |
| 19 | ToS | | | |

VERIFIED [ip_rte_map_support.h, the match-property enumeration, every value read].

Match conditions:

| Value | Condition |
|---:|---|
| 0 | equals |
| 1 | contains |
| 2 | starts with |
| 3 | ends with |
| 4 | is one of |
| 5 | is not one of |
| 6 | extended ACL |
| 7 | AS-path list |
| 8 | community list |
| 9 | prefix list |
| 10 | less than |
| 11 | greater than |
| 12 | not equals |
| 13 | prefix list or access list |

VERIFIED [ip_rte_map_support.h].

### 15.4 Set attributes

| Value | Attribute | | Value | Attribute |
|---:|---|---|---:|---|
| 0 | none | | 16 | metric type |
| 1 | local preference | | 17 | AS path |
| 2 | MED | | 18 | IGRP/EIGRP composite metric |
| 3 | metric | | 19 | default next hop |
| 4 | community | | 20 | default interface |
| 5 | next hop | | 21 | DSCP |
| 6 | origin | | 30 | forwarding class |
| 7 | weight | | 31 | loss priority |
| 8 | route tag | | 32 | policer |
| 9 | interface | | 33 | IPsec SA |
| 10 | IP precedence | | 34 | syslog |
| 11 | IP ToS | | 35 | sample |
| 12 | IP source | | 36 | count |
| 13 | IP destination | | 37 | log |
| 14 | IP source port | | | |
| 15 | IP destination port | | | |

VERIFIED [ip_rte_map_support.h, the set-attribute enumeration].

### 15.5 Evaluating a route map against a route

```
apply_to_route(table, map_entry, orig, new, redist, as_path_lists, comm_lists, ext_acls,
               prefix_lists, src_proto, dest_proto, out is_edited) -> action:
    match_proc = per-protocol match callback registered for src_proto
    alter_proc = per-protocol alter callback registered for dest_proto
    if map_entry is nil: return "pass"                  # an unknown map passes everything
    action = NO_ACTION
    for each term in map_entry.term_array (in order):
        override = NONE
        match = term_match(term, orig, ..., match_proc, &override)   # 15.6
        action = (override == NONE) ? term.action : (action) override
        if match:
            if action != DENY:
                target = (redist or new != nil) ? new : orig
                is_edited = term_set(term, target, alter_proc)       # applies every set clause
            if action == NEXT_TERM: continue
            else: break
        else:
            action = NO_ACTION
            continue
    if action == NEXT_MAP:
        action = apply_to_route(table, map_by_label(table, map_entry.next_label), ...)
    return action
```

and the Boolean wrapper returns true exactly for `permit` and `accept`. VERIFIED
[ip_rte_map_support.ex.c, the apply-core function and its wrapper].

Three behaviours to copy exactly:

* **a term with no match statements matches by default** — VERIFIED [ip_rte_map_support.ex.c, the
  term-match function returns true immediately when the match array is empty or nil];
* **the match statements of one term are ANDed**, and evaluation stops at the first false;
* **`set` clauses are applied even on a term whose action is `next term`**, and they are applied to
  the *new* route when redistributing (or when the caller passed a copy), otherwise in place on the
  original route — which is the peer-to-peer advertising case.

The override mechanism is subtle: a prefix-list entry can carry an *override* action
(none −1, permit 0, deny 1, next term 2, next map 3) and that override **replaces the term's own
action**. VERIFIED [ip_acl_support.h, the override enumeration; ip_rte_map_support.ex.c, the
assignment of the override to the action].

### 15.6 Prefix lists and access lists

| List type | Code | Entry |
|---|---:|---|
| extended ACL | 0 | {action, fragments flag, protocol, source address pair, destination address pair, ToS, precedence, DSCP, source port, destination port} |
| IPv6 extended | 1 | as above, IPv6 |
| PIX extended | 2 | as above, PIX semantics |
| prefix list | 3 | {network, action, prefix length, ge value, le value, override} |
| IPv6 prefix list | 4 | as above, IPv6 |
| AS-path list | 5 | AS-path terms |
| community list | 6 | standard(0) / expanded(1) community groups |
| standard ACL | 7 | {action, address pair} |
| firewall filter | 8 | — |

VERIFIED [ip_acl_support.h, the list-type enumeration and the entry structures]. An ACL match
returns deny(0), permit(1) or no-match(2). VERIFIED [same header].

Extended-ACL port opcodes: none −1, not-equal 0, equal 1, greater-than 2, less-than 3. Port
specifications are a range, an object group, or invalid. Address information can name an object
group or an interface name. Object groups come in three kinds: network, protocol, service.
VERIFIED [ip_acl_support.h].

The prefix-list entry's `ge`/`le` pair is the `ge`/`le` of the IOS `ip prefix-list` command; an
entry therefore matches a prefix whose network part equals `network` masked to `net_length` and
whose own length lies in [`ge`, `le`]. UNVERIFIED in that exact form — I read the fields, not the
comparison.

### 15.7 Policy routing on packets

A packet-side route map is applied through a separate entry point that takes the module data, the
map's name, the packet, a packet-match callback, a packet-alter callback, and three out-parameters:
the next hop, the output interface and a **route-table-lookup mode**:

| Mode | Value | Meaning |
|---|---:|---|
| normal lookup | 0 | do the ordinary FIB lookup |
| bypass the lookup | 1 | the map set an output interface or next hop; no lookup is needed |
| lookup without defaults | 2 | the map set a *default* interface or next hop: do the lookup, and if it misses or returns a default route, use the map's values instead |

VERIFIED [ip_acl_support.h, the lookup-mode enumeration with its explanatory comment;
ip_rte_map_support.h, the packet-apply signature]. Note that mode 2 is not a *lookup* variant: the
route table has no "ignore the defaults" lookup at all, and the caller does the ordinary cached
lookup of 9.2 and then tests whether the answer came from a default route. An implementation that
offers the mode as a lookup option (ours does) must keep that option out of the destination cache
in both directions — the cache key has no room for it, so a cached ordinary answer would be
returned to a no-defaults lookup and vice versa. The map's name comes from the receiving
interface's `Policy Routing` attribute, which is held per interface as `policy_routing_name`.
VERIFIED [ip_rte_v4.h].

### 15.8 Per-protocol callbacks

The policy engine is protocol-agnostic: each protocol registers three callbacks, indexed by
protocol code — an *access* procedure (fetch a property from a route object), a *match* procedure
and an *alter* procedure — plus a *print* procedure. The route table registers the ones for
Directly Connected at table-creation time, and the static table registers its own. VERIFIED
[ip_rte_map_support.h, the callback typedefs and the registration functions;
ip_cmn_rte_table.ex.c, the registration of the directly-connected match, the IOS-XR match and the
print procedure; ip_cmn_rte_table.h declares the static-route access, match and print entry
points].

Because matching uses the *source* protocol's callback and altering uses the *target* protocol's,
a redistribution route map matches on the source protocol's own route object and writes into the
target protocol's route object. VERIFIED [ip_rte_map_support.ex.c, the two array lookups at the
top of the apply-core function].

Configuration-error logs the policy parser can write (all protocol-warning category): an invalid
match property, an invalid match condition, an invalid property/condition combination, and an
invalid filter named inside a match statement. VERIFIED [ip_notif_log_support.ex.c, the four
route-map log writers].

---------------------------------------------------------------------------------------------------

## 16. Forwarding-table export and import

### 16.1 The simulation attributes

| Attribute | Default | Values |
|---|---|---|
| `IP Routing Table Export/Import` | Not Used | Not Used (0), Export (1), Import (2) |
| `IP Routing Table Source` | Flow Analysis | Flow Analysis (2), DES (1) |

VERIFIED [ip_rte_v4.h, the three export/import constants; ip_ot_support.ex.c reads the source
attribute and compares it against 1 and 2; spec-ip-icmp 16.7 for the defaults].

### 16.2 Export

Export is per node, driven by a table-export time list rather than by the route table:

```
export_tick(code):
    if first call:
        times = export times configured for this module's "IP Forwarding Table"
        if reachability-analysis export is on, or the simulation attribute says Export:
            ensure "end of simulation" is in `times`
        else if times is empty: return
        open the OT file
        schedule the next export interrupt from `times`
        return
    write the table now (16.3)
    if `times` is now empty: close the OT file; return
    schedule the next export interrupt from `times`
```

VERIFIED [ip_dispatch.pr.c, the export driver]. It is started once at the end of initialisation,
and only on a router or a MANET-enabled node. VERIFIED [ip_dispatch.pr.c, the guarded call].

### 16.3 The exported table

One table per address family per export time, named

* `Performance.IP Forwarding Table at End of Simulation` — at the end of the run,
* `Performance.IP Forwarding Table at <n> seconds` — otherwise, with *n* the simulation time
  truncated to a whole second,
* `Performance.IPv6 Forwarding Table at <n> seconds` — the IPv6 table (no end-of-simulation form).

VERIFIED [ip_ot_support.ex.c, the three format strings]. Nine columns, in this order:

| # | Column tag | Column title |
|---:|---|---|
| 0 | `DestAddr` | Destination |
| 1 | `SrcProto` | Source Protocol |
| 2 | `AdminDist` | Route Preference |
| 3 | `RouteMetric` | Metric |
| 4 | `NextHopAddr` | Next Hop Address |
| 5 | `NextHopNode` | Next Hop Node |
| 6 | `OutgoingIfc` | Outgoing Interface |
| 7 | `NextHopLsp` | Outgoing LSP |
| 8 | `InsertTime` | Insertion Time (secs) |

VERIFIED [ip_ot_support.ex.c, the two parallel arrays and the index enumeration]. Entries carrying
the "don't display" flag (the `Local` /32 routes on a non-Juniper node) are left out.

One row per next hop. The destination cell of the FIRST hop carries the CIDR destination, with a
trailing `*` appended to the whole string when the entry is serving as a candidate default; the
destination cell of every further hop carries a single SPACE, not an empty cell, which is what
makes the import side's "does this cell contain a slash" test fail for it. VERIFIED
[ip_ot_support.ex.c, the destination-cell branch of the next-hop loop and the `*` append].

Cell texts that are not simply the stored value:

| Column | Value |
|---|---|
| Metric | `Infinite` when the metric is the sentinel, the plain integer otherwise |
| Next Hop Address | `Null0` for the Null0 pseudo-interface, `LSP` for an LSP hop, `Unresolved` when the address cannot be printed, the printed address otherwise |
| Next Hop Node | `Unresolved` when the address cannot be printed, the resolved node name when it can, `N/A` for a Null0 or LSP hop |
| Outgoing Interface | `N/A` for an LSP hop, `Unresolved` when the interface name is unknown, the interface name otherwise |
| Outgoing LSP | the LSP's name for an LSP hop, `LDP controlled` for an LDP-bound hop, `N/A` otherwise |
| Insertion Time | three decimal places |

VERIFIED [ip_ot_support.ex.c, the per-column writes of the next-hop loop]. The metric sentinel is
compared against `(int) 0xFFFFFFFFU` and then against -1; the first cast yields -1 as well, so -1
is the only value that prints `Infinite`.

THREE extra rows are produced for the gateway of last resort when one is set, two when none is:

1. a blank row -- every cell empty -- as a separator;
2. the gateway row: cell 0 reads "Gateway of last resort is" and cell 1 either
   "`<next hop>` to network `<network>`" or "not set";
3. only when a gateway IS set, the legend row for the `*` marker: cell 0 reads
   "`* - candidate default`" and every other cell is empty.

VERIFIED [ip_ot_support.ex.c, the gateway writer: the blank row is written before anything is set,
the legend row only inside the "gateway is set" branch]. On the import side rows 1 and 3 both fail
the "destination contains a slash" and "route preference is a number in [0, 65535]" tests and are
skipped, which is how the parser tolerates them (16.5).

### 16.4 Import

```
import(module_data):
    if this node is neither a gateway nor MANET-enabled: return SUCCESS
    source = simulation attribute "IP Routing Table Source"
    table_name = (source == DES)  ? "Performance.IP Forwarding Table at End of Simulation"
               : (source == FLAN) ? "Performance.IPv4 Forwarding Table"
    locate the output-table file named "ot_import_bk" among the scenario's out-tables
    if not found, or it cannot be opened, or it holds no table of that name for this node:
        write a warning and return FAILURE                      # the simulation continues
    parse the table (16.5) and close the file
```

VERIFIED [ip_ot_support.ex.c, the import entry point, including the file name and both table
names]. Note that **the Flow Analysis table name has no time suffix while the DES one does** —
these are two different producers.

### 16.5 Parsing one exported row back into the table

```
for each row:
    col 0 (Destination):      must contain "/"; split into network and prefix length
                              (a trailing "*" marker on the length is cut off);
                              network "0.0.0.0" sets a "0/0 is present" flag
                              a row with no "/" has an invalid prefix but may still be a
                              further next hop of the previous row
    col 1 (Source Protocol):  if it contains "to network", this is the gateway-of-last-resort
                              row: unless a 0/0 route was already seen, take the text after the
                              last space as a default network and add it (10.4), then skip
                              otherwise map the text to a routeproc id (16.6)
    col 2 (Route Preference): an integer in [0, 65535]; a parse error *together with* an invalid
                              destination prefix makes the row invalid and it is skipped
    col 3 (Metric):           an integer in [0, infinity]
    col 4 (Next Hop Address): "LSP" -> interface index -20 and the default address;
                              "N/A" -> leave the address unset; otherwise parse the address
    col 5 (Next Hop Node):    ignored
    col 6 (Outgoing Iface):   "Unresolved" -> port info with interface index -50;
                              "Null0"      -> port info with index -10 and the Null0 next hop;
                              otherwise look the name up in this node's interfaces, and if the
                              index exceeds the interface count the row is invalid
    col 7 (Outgoing LSP):     only read when the interface index is -20
    then: add(table, nil, prefix, next_hop, port_info, metric, proto, route_preference)
```

VERIFIED [ip_ot_support.ex.c, the row/column parser]. The sentence "a parse error *together with*
an invalid destination prefix" is the model's own trick for multi-next-hop routes: the exported
table repeats a route's extra next hops in rows whose destination cell is blank, and those rows are
added as further next hops of the same prefix because the prefix variable still holds the previous
row's value.

### 16.6 Protocol names on the wire of the export

The protocol column holds the protocol's printed name (section 2.4). On import, the text is
matched against the name array; a plain match yields a routeproc id with AS number 0, the special
case `EBGP` maps to BGP (because the Flow Analysis engine writes EBGP where DES writes BGP), and
anything else is parsed as `<protocol> <process number>`. VERIFIED [ip_ot_support.ex.c, the
name-to-routeproc-id function].

### 16.7 What import switches off

While the global flag says Import:

* `redistribute()` returns immediately — **no redistribution interrupt is ever sent**. VERIFIED
  [ip_cmn_rte_table.ex.c, the first test in the redistribute function];
* the routing protocols are woken with code **1** instead of 0, which tells them to stall instead
  of operating. VERIFIED [ip_dispatch.pr.c: the invoke helper is called with the "stall" selector
  when the flag is Import, and that selector schedules the remote interrupt with code 1];
* the import itself runs in the phase after the protocols were woken, just before the ICMP child is
  created. VERIFIED [ip_dispatch.pr.c].

### 16.8 The unused import ICI

An ICI format `ip_rte_table_import` exists with two integer attributes, `Start Marker` and
`End Marker`, both without a default. VERIFIED [ip_rte_table_import.ic.m, extracted; the format
holds exactly those two attributes]. **No `.c` file in the extracted library references the format
name**, so it is dead. VERIFIED (the grep). Our implementation should not provide it.

---------------------------------------------------------------------------------------------------

## 17. The routing CPUs

The three CPU process models belong to the *data* plane: they model forwarding delay. They are in
scope here only because the choice between them changes which process owns an interface's stream,
and because the routing protocols' own packets pass through them. Their state tables are in
`spec-ip-icmp.md` 12.1 and 12.2 and are not repeated; what follows is the part that matters to a
control-plane implementer, with the attributes and statistic names at full precision.

### 17.1 Which model runs

| `Processing Scheme` | Children created |
|---|---|
| Central Processing (the default) | one `ip_rte_central_cpu` |
| Slot Based Processing | one `ip_rte_distrib_cpu`, plus one `ip_rte_slot` per slot that has at least one connected interface |

VERIFIED [ip_dispatch.pr.m: the attribute's recorded default is `Central Processing`;
spec-ip-icmp 12.1/12.2 for the creation].

### 17.2 Attributes, exact names and defaults

`ip processing information`, row 0:

| Attribute | Default | Units / symbols |
|---|---|---|
| `Processing Scheme` | `Central Processing` | Central Processing, Slot Based Processing |
| `Datagram Forwarding Rate` | **100,000** | in `Forwarding Rate Units`; symbol choices 5,000 / 50,000 / 100,000 / `Infinity`, the last meaning Efficiency Mode |
| `Forwarding Rate Units` | **packets/second** | packets/second, bits/second |
| `Datagram Switching Rate` | **500,000** | packets/sec; used only for labelled (MPLS) packets |
| `Memory Size` | **16 MB** | bytes |
| `Backplane Transfer Rate` | **Not Used** | bits/second |

VERIFIED [ip_dispatch.pr.m, each attribute's recorded default; ip_rte_central_cpu.pr.c and
ip_rte_distrib_cpu.pr.c read exactly these names in this order, the distributed one additionally
reading the backplane rate]. The node model `ethernet4_slip8_gtwy_adv` overrides the forwarding
rate to 50,000 (VERIFIED in spec-ip-icmp 16.4).

`ip slot information`: one row per slot with that slot's own forwarding rate, rate units and memory
size; every physical interface must map to a slot or the model raises a configuration error, and
logical interfaces are assigned to the loopback slot. VERIFIED [spec-ip-icmp 12.2;
ip_rte_distrib_cpu.pr.c reads the attribute by that name].

### 17.3 Efficiency mode

The attribute is read as a **double**, and the CPU compares it against the literal −1.0, which is
the value the `Infinity` symbol carries. VERIFIED [ip_rte_central_cpu.pr.c declares its own
efficiency-mode constant as −1.0 and compares the attribute value against it]; the symbol's own
8-byte value in the model file did not decode cleanly, so −1.0 is taken from the code, not from the
attribute. When the rate is that value the central CPU:

* sets an "infinite rate" flag and **creates no buffer at all**,
* writes a one-off log entry saying CPU statistics will not be recorded,
* forwards every arriving packet immediately,
* registers **none** of the `IP Processor.*` statistics.

VERIFIED [ip_rte_central_cpu.pr.c, the early return from the processor-info initialiser before the
buffer pool and the statistic registration, and the one-shot log flag].

### 17.4 Statistics of the CPU buffer

Both CPU models register the same seven statistics from the same nine-slot name array (two slots
are deliberately empty and the corresponding statistics are marked unused):

| Statistic | Note |
|---|---|
| `IP Processor.Forwarding Memory Overflows` | |
| `IP Processor.Forwarding Memory Free Size (bytes)` | |
| *(slot 2 empty — "free size in packets", suppressed because the buffer has no packet limit)* | |
| `IP Processor.Forwarding Memory Queue Size (bytes)` | |
| `IP Processor.Forwarding Memory Queue Size (packets)` | |
| `IP Processor.Forwarding Memory Queue Size (incoming bytes)` | |
| `IP Processor.Forwarding Memory Queue Size (incoming packets)` | |
| `IP Processor.Forwarding Memory Queuing Delay` | |
| *(slot 8 empty — delay variation, ignored)* | |

VERIFIED [ip_rte_central_cpu.pr.c and ip_rte_distrib_cpu.pr.c, the identical name arrays and the
loop that skips the empty names]. The buffer pool is created with the byte capacity from
`Memory Size` and an **unlimited** packet count, named "Routing Processor Pool"; a failure to
create it ends the simulation with one of three distinct messages (invalid byte size, invalid
packet size, allocation failure). VERIFIED [both files].

### 17.5 The one ICI the slot model uses

`ip_rte_slot` carries exactly one attribute, `packet`, of type structure, default nil. VERIFIED
[ip_rte_slot.ic.m, extracted]. It is how one slot hands a packet to another through the backplane:

```
slot_forward(packet, slot_index, shared):     # shared = {num_slots, slot handles[], cpu handle,
                                              #           forwarding_rate in bits/s}
    if shared.forwarding_rate < 0:            # "Not Used": no backplane delay
        invoke(shared.slot_handles[slot_index], packet)        # direct invocation, same event
    else:
        delay = total_size_bits(packet) / shared.forwarding_rate
        ici = ici_create("ip_rte_slot"); ici_attr_set(ici, "packet", packet); ici_install(ici)
        intrpt_schedule_process(shared.slot_handles[slot_index], now + delay, 89)
        ici_install(nil)
```

VERIFIED [ip_rte_slot.ex.c, the whole file is this one function; ip_rte_slot.h declares the
interrupt code **89** and the parent-to-child memory structure]. So `Backplane Transfer Rate` =
`Not Used` makes the inter-slot hand-off free *and synchronous* (a direct invocation inside the
same event), while any configured rate makes it a separate event `size/rate` seconds later. That
is an observable difference in event ordering, not only in delay.

### 17.6 What this means for the control plane

* a routing protocol's own packets are subject to the same CPU delay as transit traffic, so
  convergence times depend on `Datagram Forwarding Rate` — a point our validation scenarios must
  control for;
* with Efficiency Mode the delay is zero and no CPU statistics exist, which is the configuration to
  use when a test wants to isolate protocol timing;
* the routing core itself never reads any of these attributes.

---------------------------------------------------------------------------------------------------

## 18. Attribute trees of the routing core

Everything in this section is the attribute name as the model reads it, with the default as the
model file records it. Where `spec-ip-icmp.md` 16 already lists an attribute, this section repeats
it only when it adds a value, a symbol map or a correction.

### 18.1 `ip router parameters` — the control-plane subset

| Attribute | Default | Notes |
|---|---|---|
| `Router ID` | **`Auto Assigned`** | a string attribute; the literal `Auto Assigned` triggers the computation of 18.2 |
| `Autonomous System Number` | **`Auto Assigned`** (the integer −1) | auto means "allocate one" |
| `Static Routing Table` | **`None`** | columns in 18.3 |
| `Default Network(s)` | **`None`** | classful networks that become default candidates (10.4) |
| `Default Gateway` | **`Unassigned`** | present but **not supported**; a warning is logged if it is set, and the read tests the text against exactly `Unassigned` |
| `Multipath Routes Threshold` | **`Unlimited`** = −1 | symbol map: Unlimited = **−1**, `1` = 1, `2` = 2, `3` = 3 |
| `Load Balancing Options` | **`Destination-Based`** | symbol map: `Packet-Based` = **0**, `Destination-Based` = **1** |
| `Administrative Weights` | **`(....)`** | OPNET's placeholder label for a populated compound, not a word; the contents are the per-protocol table of 18.4 |
| `Extended ACL Configuration` | `None` | |
| `Prefix Filter Configuration` | `None` | |
| `Route Map Configuration` | `None` | |
| `Interface Information` | one row per physical interface | the routing-relevant columns in 18.5 |
| `Loopback Interfaces` | **`None`** | a node model may ship a row named `Loopback`, which is the row's content and not this attribute's default; the row also carries `Static Routing Table`, `Extended ACL Configuration`, `Prefix Filter Configuration` |

VERIFIED [ip_dispatch.pr.m, each default recovered from the model file; the two symbol maps
recovered as (label, value) pairs from the attribute's binary symbol table;
ip_dispatch.pr.c reads `Multipath Routes Threshold` and `Load Balancing Options` into the route
table **only on a gateway node**].

**Correction worth flagging:** the attribute default for load balancing is *Destination-Based*,
while the table is *created* with per-packet load balancing (6.2). A host therefore load-balances
per packet and a router per destination, from the same code. VERIFIED (the two sites).

### 18.2 Router ID

```
if the attribute text is exactly "Auto Assigned": router_id = computed from the interfaces
else: router_id = the dotted-quad parsed from the text
```
VERIFIED [ip_dispatch.pr.c; the literal is the string `Auto Assigned`, declared in ip_addr_v4.h].
The AS number uses the parallel constant −1 for auto-assignment and is then allocated by a
network-wide helper. VERIFIED [ip_addr_v4.h, ip_dispatch.pr.c]. Both are read **only on a router**.
VERIFIED [ip_dispatch.pr.c, inside the gateway-only block].

There is a second, odd path: when *every* interface of the node is unnumbered and runs OSPF or
OSPFv3, IP discovers the node's OSPF process in the registry, reads its `process count` and then,
for each process *i*, reads the registry attribute whose name is the literal `"router id i"`
(**quotes included in the name**) as a pointer to the router id, and registers each router id as a
local address of the node. VERIFIED [ip_dispatch.pr.c, the whole function]. This is the strongest
evidence for the quoting convention of section 3.2, and it also settles it: OSPF really does
publish quoted per-process attribute names.

### 18.3 `Static Routing Table` columns, with defaults

`ip_dispatch.pr.m` defines the attribute name `Static Routing Table` **twice**, once inside
`ip host parameters` and once inside `ip router parameters`, and the two definitions differ. The
one the routing core reads is the router one, because the IP root fetches the attribute from the
parameter compound it resolved for this node (`ip_parameters_objid`). Both are recorded here
because mistaking one for the other is exactly how a wrong default gets implemented.

`ip router parameters` → `Static Routing Table` (the one that matters):

| Column | Default | Notes |
|---|---|---|
| `Destination Address` | `Specify ...` (underlying `0.0.0.0`) | must be an address or network that exists in the model |
| `Subnet Mask` | **`Class Based`** | `Class Based` = the natural mask of the destination's class |
| `Next Hop` | `Specify ...` (underlying `0.0.0.0`); symbol `Null0` offered | an address, an interface name, or `Null0` |
| `Administrative Weight` | **1** | stored as the symbol `1`, one-entry symbol map {`1` → 1} |
| `VRF Name` | `None` | |
| `Route Tag` | — | not read by the core |
| `Community` | `Not Specified` | not read by the core |

`ip host parameters` → `Static Routing Table` (read only on a MANET host, 18.6):

| Column | Default |
|---|---|
| `Destination Address` | `Specify ...` (underlying `0.0.0.0`) |
| `Subnet Mask` | `Class Based` |
| `Next Hop` | `Specify ...` (underlying `0.0.0.0`); **no** `Null0` symbol |
| `Administrative Weight` | **10**, with a two-entry symbol map {`10` → 10, `20` → 20} |
| `VRF Name` | `None` |

`ip host parameters` → `V6 Static Routing Table`: `Destination Address` (`Specify ...`),
`Prefix Length` default **64** (a plain integer), `Next Hop` (`Specify ...`),
`Administrative Weight` default **1** (a plain integer, no symbol map).

VERIFIED [ip_dispatch.pr.m: each default decoded from the attribute's own default record and symbol
table at the offsets of the two definitions; the two blocks are told apart by their enclosing
attribute (`ip host parameters` at the lower offset, `ip router parameters` at the higher one) and
by the router block's extra `Route Tag` and `Community` columns and its `Null0` next-hop symbol].

**So the default administrative distance of a configured static route on a router is 1**, which is
what `spec-ip-icmp.md` 13.1/13.4 and `sim/modules/ip` already use. An earlier draft of this spec
claimed 10 and filed it as a correction; that was the *host* table's column and the claim is
withdrawn — see 23.3.

### 18.4 `Administrative Weights` — the per-protocol defaults

The administrative distance of a route is not a constant of the route table: every protocol reads
its own attribute and passes the value in. The names and the recorded defaults:

| Protocol | Attribute | Default |
|---|---|---:|
| Directly Connected | *(none — a header constant)* | **0** |
| Local (/32 host route of an interface) | *(none)* | **0** |
| Static | `Administrative Weight` column of `Static Routing Table` | **1** (router table; the host table's column defaults to 10 — 18.3) |
| OSPF intra-area | `Administrative Weight (Intra-Area)` | **110** |
| OSPF inter-area | `Administrative Weight (Inter-Area)` | **110** |
| OSPF external | `Administrative Weight (External)` | **110** |
| RIP | `Administrative Weight` | **120** |
| RIPng | `Administrative Weight` (RIP's module) | **120** |
| IGRP | `Administrative Weight` | **100** |
| EIGRP internal | `Administrative Weight (Internal)` | **90** |
| EIGRP external | `Administrative Weight (External)` | **170** |
| IS-IS | `Administrative Weight` | **115** |
| BGP, EBGP routes | `Administrative Weight (EBGP)` | **20** |
| BGP, IBGP routes | `Administrative Weight (IBGP)` | **200** |
| BGP, locally originated | `Administrative Weight (Local)` | **200** |
| EIGRP summary routes | *(a header constant of the EIGRP package)* | **5** |

VERIFIED: the connected weight is the header constant in ip_cmn_rte_table.h; the EIGRP summary
weight is the header constant in eigrp_summary_support.h; every other default was recovered from
the owning protocol's own `.pr.m` model file (ospf_v2.pr.m, rip_v3.pr.m, igrp.pr.m, eigrp.pr.m,
isis.pr.m, bgp.pr.m) at the attribute of the stated name. The symbol map offered on the OSPF and
EIGRP weights is {20, 90, 100, 110, 115, 120, 170, 220}; VERIFIED (recovered as (label, value)
pairs). The attribute names and the fact that IP compares them are also stated in the attributes'
own help text, which says the protocol with the lower weight wins the primary route.

Every protocol additionally has an `Administrative Weight (Prefix)` table whose default is `None`:
a per-prefix override of the protocol's administrative weight. VERIFIED [the same `.pr.m` files;
ip_rte_support.h declares the parser `…per_prefix_admin_weights_parse(process params, module data,
out array size)` and a lookup that returns an administrative distance for a prefix]. UNVERIFIED:
its column names and the lookup's exact matching rule.

### 18.5 Per-interface routing attributes

| Column of `Interface Information` | Default | Notes |
|---|---|---|
| `Routing Protocol(s)` | **`None`** at the attribute's top level | a multi-select over None, RIP, IGRP, OSPF, BGP, EIGRP, IS-IS, RIPng; the per-row form inside a node model defaults to `RIP` |
| `Metric Information` | compound | `Bandwidth` (kbps, default "Link Bandwidth"), `Delay` (units of 10 µs, default "Default"), `Reliability` 255, `Load` 255 |
| `Policy Routing` | `None` | names a route map; held as the interface's policy-routing name |
| `Packet Filter` | `None` | inbound/outbound ACLs |
| `Routing Instance` | `None` | VRF membership |
| `Status` | `Active` | `Shutdown` suppresses the connected route entirely |
| `Operational Status` | `Infer` | Infer / Up / Down |
| `Address`, `Subnet Mask` | `Auto Assigned` | the connected route's prefix |

VERIFIED [ip_dispatch.pr.m, the recovered defaults for `Routing Protocol(s)`, with its symbol
labels None, RIP, IGRP, OSPF, BGP, EIGRP, IS-IS; the rest from spec-ip-icmp 16.2a, re-checked].
UNVERIFIED: the numeric symbol values of `Routing Protocol(s)` — the labels are stored as strings
but the values are binary and did not decode cleanly; the enumeration of section 5.2 is the one the
code uses.

### 18.6 Host-side

| Attribute | Default |
|---|---|
| `Default Route` | **`Auto Assigned`** |
| `IPv6 Default Route` | **`Auto Assigned`** |
| `Passive RIP Routing` | **`Disabled`** |
| `Static Routing Table` (host) | **`None`** — read only on a MANET host |
| `Multicast Mode` | `Disabled` |

VERIFIED [ip_dispatch.pr.m, the recovered defaults].

### 18.7 Simulation attributes the routing core reads

| Attribute | Default | Read by |
|---|---|---|
| `IP Routing Table Export/Import` | Not Used | the IP root, once, into a file-global flag |
| `IP Routing Table Source` | Flow Analysis | the import parser |
| `IP Dynamic Routing Protocol` | Default | overrides every interface's routing protocol network-wide |
| `Routing Activity Idle Timer` | 20 s (choices 20/50/100/200/500) | the convergence package |

VERIFIED [spec-ip-icmp 16.7, re-checked; ip_dispatch.pr.c reads the export/import attribute into a
single global and re-reads it only when it is still the "not determined" sentinel].

---------------------------------------------------------------------------------------------------

## 19. Statistics of the routing core

Six statistics, all registered by the route table at creation time, all **local** (per node) and
all un-dimensioned:

| # | Statistic name | Units | Written when |
|---:|---|---|---|
| 1 | `Route Table.Total Number of Updates` | events | a new tree entry (not `Local`), a next-hop removal, an in-place next-hop change, a tree-entry deletion (including `Local`), a default-candidate addition. **Not** written for a next-hop *addition* to an existing entry, and **not** for the replacement of an entry's owner (the add path's cases 2, 3 and 4 write no statistic) |
| 2 | `Route Table.Number of Route Additions` | events | a new tree entry was created, except for a `Local` route. A replacement (case 3) creates no entry and writes nothing |
| 3 | `Route Table.Number of Route Deletions` | events | a tree entry was removed — **including** a `Local` route |
| 4 | `Route Table.Number of Next Hop Updates` | events | a next hop was **removed** (8.1, including the removal that empties and therefore deletes the entry) or a next hop's address/metric/port **changed** (8.4). **Not** written when a next hop is *added* to an existing entry — the add path's case 2 writes no statistic at all |
| 5 | `Route Table.Size (number of entries)` | entries | after every addition (not `Local`) and every deletion (including `Local`); the value is the table's own entry counter, which counts both address families and counts `Local` routes |
| 6 | `Route Table.Time Between Updates (sec)` | seconds | on every stamp of the last-update time: the sample is `now − previous last-update time` |

VERIFIED [ip_cmn_rte_table.ex.c, the six registrations in the create function with exactly these
names, `OPC_STAT_INDEX_NONE` and `OPC_STAT_LOCAL`; the write sites in the add, delete, next-hop and
default-route paths]. Registration order in the create function is Total Updates, Route Additions,
Route Deletions, Next Hop Updates, Time Between Updates, Size, and the six handles are kept in the
table. Registering them once at creation rather than on first write is result-file visible: a run
in which no route is ever deleted still produces a `Number of Route Deletions` vector, empty. The time-between-updates statistic is written **first** inside the
last-update-time setter, before the stored time is overwritten, so the very first sample is
`now − table creation time`. VERIFIED [ip_cmn_rte_table.ex.c, the setter].

### 19.1 Convergence statistics

The **IP root**, not the table, registers the table with the shared routing-convergence package as
a *forwarding table* object immediately after creating it, and stores the handle it gets back in
the table's `convg_handle`. It hands over two statistic-name pairs, its own and its parent's.

| Pair | Names |
|---|---|
| this object | `Route Table.Forwarding Table Convergence Duration`, `Route Table.Forwarding Table Convergence Activity` |
| parent (network-wide) | `IP.Network Convergence Duration (sec)`, `IP.Network Convergence Activity` |

VERIFIED [ip_dispatch.pr.c, the two name arrays and the registration call]. The convergence object
types the package knows are IP forwarding table (0), OSPF, RIP, BGP, IS-IS, IGRP, EIGRP, PIM-SM,
IKE, GDC, HAIPE-LEPT, HAIPE-PEPT, Custom, in that order, and a status check returns either
"in progress" (0) or "reached" (1). VERIFIED [oms_routing_convergence.h].

Every stamp of the last-update time triggers a convergence event for this table, with the stamped
time and a **reason string**; and the *reason* is only built when the table's convergence status
says "reached" — in other words, only a change *after* the network has converged carries a human
reason. VERIFIED [ip_cmn_rte_table.ex.c, the setter, and the `status_check == Reached` guard at
every call site]. The reason strings the routing core produces (the only place where the word
`Direct` is replaced by `Local`):

| Event (write path) | Reason text pattern | `Direct` → `Local`? |
|---|---|---|
| another next hop from the same owner (add, case 2) | `Added <proto> route to destination <prefix>.` (with a full stop) | yes |
| the owner changed to a better protocol (add, case 3) | `Added <proto> route to destination <prefix>` (no full stop) | yes |
| a new entry (add, CREATE) | `Added <proto> route to destination <prefix>` | yes |
| a default candidate added (10.2) | `Updated <proto> route to destination <prefix>` | **no** |
| a default candidate deleted | `Updated <proto> route to destination <prefix>` | **no** |
| a default candidate's next hop deleted | `Updated <proto> route to destination <prefix>` | **no** |
| a default candidate updated in place | `Updated <proto> route to destination <prefix>` | yes |
| an entry removed from the tree (8.3) | `Deleted <proto> route to destination <prefix>` | yes |
| a next hop removed from an entry (8.1) | `Deleted <proto> route to destination <prefix>` | yes |
| an entry updated in place (8.4) | `Updated <proto> route to destination <prefix>` | yes |

VERIFIED [ip_cmn_rte_table.ex.c: **ten** sites build a reason string and **seven** of them perform
the `Direct` → `Local` substitution; the trailing full stop really is present in the first case
only]. A stamp with **no** reason at all also happens, and often: every `else` arm of the
convergence-status test, the gateway-of-last-resort change of 10.3 and the incremental
gateway update of 10.4 all stamp with a nil reason, which still writes
`Time Between Updates (sec)` and still triggers a convergence event.

### 19.2 What the routing core does **not** have

There is no statistic for the number of backup routes, none for redistribution events, none per
protocol and none per prefix. Any such number our implementation reports must be marked as our
addition.

---------------------------------------------------------------------------------------------------

## 20. Simulation-log messages of the routing core

The IP model creates eleven log handles at start-up; four of them carry routing-core entries:

| Handle | Category | Subject | Name |
|---|---|---|---|
| protocol error | Protocol | `IP` | `Protocol_Error` |
| protocol warning | Protocol | `IP` | `Protocol_Warning` |
| configuration error | Configuration | `IP` | `Model_Configuration_Error` (severity: error) |
| configuration warning | Configuration | `IP` | `Model_Configuration_Warning` (severity: warning) |

VERIFIED [ip_notif_log_support.ex.c, the eleven handle creations — each takes four arguments
(category, subject, name, per-category entry limit) — and the two severity assignments]. The other
seven are address mapping (low level, `Address_Mapping_via_NATO`), KP invocation error (low level,
`KP_Invocation_Error`), unexpected results (results, `Unexpected_Results`), packet drop (protocol,
`Packet Drop`), two wireless-assignment warnings (`Wireless2Intf_Auto_Assignment_Warning`,
`Static_Auto_Assignment_Warning`) and a general results handle (`Results`). VERIFIED [same file].
The entry limit of each handle comes from one of three simulation attributes, by category. The
whole set is created once, behind a static "already initialised" flag; PIM-SM creates six more
under its own subject, outside this spec.

The routing-core entries, described in my own words (the real texts are multi-paragraph
SYMPTOM/REASON/CAUSE/SUGGESTION forms and are not reproduced):

| Trigger | Handle | What the entry reports |
|---|---|---|
| a protocol installs a route whose named output interface cannot reach the next hop | protocol warning | the protocol's name, the destination prefix, the next hop, the named interface; and that the port info will be corrected if the next hop turns out to be directly connected |
| a protocol installs a route with no output interface although the next hop *is* directly connected | protocol warning | the protocol's name, the destination, the next hop, and the interface index that will be filled in |
| a recursive lookup met a loop, **or** exceeded the step limit (lookup index > 14) | protocol error | the destination address that could not be resolved, and that a loop was found while resolving the next hop. One single writer serves both exits, so they are not distinguishable in the log. VERIFIED [ip_cmn_rte_table.ex.c, the one call site covers both conditions; ip_notif_log_support.ex.c, the writer] |
| a protocol offers a prefix that is invalid or whose address family is not active on the node | *(none)* | nothing: the verifier writes only a debug trace, behind the no-debug guard and a trace-channel test, and the caller releases the lock and returns failure. VERIFIED [ip_cmn_rte_table.ex.c, the prefix verifier and its caller] |
| the table lost its route to a prefix and a backup from another protocol exists | protocol warning | the prefix, the protocol that lost it, and whether a backup exists. VERIFIED that this is written **only** on the branch that has a non-empty backup list, and always with "does have a backup" = true [ip_cmn_rte_table.ex.c, the single call site] |
| redistribution is configured with the default metric but the default metric is 0 | protocol warning | the source protocol, the target protocol and the node name; written **at most once per simulation** (a static flag) |
| the wake-up scan found zero or several processes registered under a protocol's name | protocol warning | the protocol's name. BGP is exempt: no entry is written when the missing protocol is BGP |
| a custom protocol's wake-up scan found zero or several processes | *(none — this ends the simulation)* | the protocol label |
| an interface's configured routing protocols are inconsistent with those of other interfaces on the same network | configuration error | the interfaces concerned |
| several routing protocols are configured where only one is allowed | configuration error | — |
| the host's `Default Route` is not directly connected | configuration warning | the configured address |
| the host's `Default Route` string is invalid | configuration error | the string and the address family |
| `Default Gateway` is configured | configuration warning | that the attribute is ignored |
| a default router was picked automatically for a host | configuration (info) | the host and the chosen router |
| a multi-homed non-routing node | configuration warning | the number of interfaces |
| the forwarding table was read from a file | *(its own writer)* | that the table came from an external file |
| in slot-based processing, an interface maps to no slot / to several slots | configuration error / warning | the interface list, or the interface and the two slot numbers |
| the CPU rate is infinite so CPU statistics are not recorded | *(one-shot)* | — |
| an OSPF route is not redistributed | configuration warning | the destination |

VERIFIED [ip_notif_log_support.ex.c, each named writer; the call-site facts stated in the table
were checked individually]. Two entries that look like routing-core entries but belong to the data
plane are "no route to destination (RIP/OSPF)" and "no route to destination (static)". VERIFIED
[same file].

Debug trace tags the routing core uses (our implementation may map them to trace channels; the
engine has no interactive debugger, so they are inert): `ip_cmn_rte_table` (adds, replacements,
deletions, invalid entries), `ip_redist` (every redistribution decision, including the pruned
protocol list and the message type), `ip_golr` (every gateway-of-last-resort re-evaluation),
`redist_metric` (the vendor default-metric lookup), `ip_ot` (export file open/write/close),
`mpls_port_info`. VERIFIED [the respective `.ex.c` files].

---------------------------------------------------------------------------------------------------

## 21. Constants, timers and formulas — one table

| Name | Value | Where |
|---|---:|---|
| directly connected administrative weight | 0 | ip_cmn_rte_table.h |
| EIGRP summary administrative weight | 5 | eigrp_summary_support.h |
| static route administrative weight (attribute default, router) | 1 | ip_dispatch.pr.m |
| static route administrative weight (attribute default, host table) | 10 (choices 10, 20) | ip_dispatch.pr.m |
| administrative distance of the static route a non-classful default network installs | 1 | ip_cmn_rte_table.ex.c |
| administrative distance defaults | see 18.4 | per protocol `.pr.m` |
| administrative distance "poison" value | integer infinity | ip_cmn_rte_table.ex.c |
| custom protocol id base | 100 | ip_cmn_rte_table.h |
| number of address families | 2 | ip_cmn_rte_table.h |
| IPv4 Patricia tree key width | 32 bits | ip_cmn_rte_table.ex.c |
| IPv6 Patricia tree key width | 128 bits | ip_cmn_rte_table.ex.c |
| redistribution interrupt code | **−100** | ip_cmn_rte_table.h |
| protocol wake-up interrupt code, operate | **0** | ip_dispatch.pr.c |
| protocol wake-up interrupt code, stall for import | **1** | ip_rte_v4.h, ip_dispatch.pr.c |
| observer codes link fail / recover / node fail / recover | −9001 / −9002 / −9003 / −9004 | ip_observer.h |
| redistribution types ADD / WITHDRAW / UPDATE / UPDATE_DIRECT | 0 / 1 / 2 / **4** | ip_cmn_rte_table.h |
| BGP redistribution types EBGP-only / IBGP+EBGP / not-BGP | 0 / 1 / −1 | ip_cmn_rte_table.h |
| add options: none / indirect next hop | 0x00 / 0x01 | ip_cmn_rte_table.h |
| "ignore multiple processes" AS number | 0 | ip_cmn_rte_table.h |
| routeproc id composition | `(protocol << 32) \| as_number` | ip_cmn_rte_table.h |
| multipath threshold, unlimited | −1 | ip_dispatch.pr.m symbol map |
| multipath threshold at table creation | 1 | ip_cmn_rte_table.ex.c |
| load balancing per packet / per destination | 0 / 1 | ip_dispatch.pr.m symbol map |
| next-hop probability | `(1/metric_i) / Σ_j (1/metric_j)` over the first `min(threshold, n)` hops | ip_cmn_rte_table.ex.c |
| recursive resolution limit | 15 steps (lookup index ≤ 14) | spec-ip-icmp 13.3 |
| interface pseudo-indices | Null0 −10, LSP −20, LDP bind −30, MPLS6PE −35, MPLS −40, invalid −50, all major ports −60 | ip_rte_support.h |
| static route metric at parse / on re-install | 0 / 1 | ip_rte_table_v4.ex.c |
| connected route metric | 0 | ip_dispatch.pr.c |
| routing-protocol bits | RIP 1<<0 … OLSR 1<<11 | ip_rte_v4.h |
| route-entry flags | default 1<<0, default network 1<<1, static 1<<2, candidate default 1<<3, don't display 1<<4 | ip_cmn_rte_table.h |
| redistribution address-family flags | `1 << family` | ip_cmn_rte_table.h |
| route-table statistic count | 6 | ip_cmn_rte_table.ex.c |
| route-table pool-memory block sizes | 256 objects each, for entries, next hops and cache entries | ip_cmn_rte_table.ex.c |
| metric sentinels (configuration side) | −1 … −7 | dci_redistribution.h |
| metric sentinels (route-table side) | −2 … −7 | ip_rte_support.h |
| redistribution "infinity" | 1.0 × 10²⁰ | dci_redistribution.h |
| legacy external route metrics | RIP 0, IGRP 10⁹, EIGRP 10⁹, BGP 0, OSPF 100 | ip_cmn_rte_table.h (unused) |
| OSPF external metric type default | 2 | ip_cmn_rte_table.h |
| router id / AS number auto-assignment literals | `Auto Assigned` / −1 | ip_addr_v4.h |
| export/import flag values | not used 0, export 1, import 2 | ip_rte_v4.h |
| import backup file name | `ot_import_bk` | ip_ot_support.ex.c |
| exported table columns | 9 (section 16.3) | ip_ot_support.ex.c |
| default `Datagram Forwarding Rate` | 100 000 packets/s | ip_dispatch.pr.m |
| default `Datagram Switching Rate` | 500 000 packets/s | ip_dispatch.pr.m |
| default `Memory Size` | 16 MB | ip_dispatch.pr.m |
| routing activity idle timer | 20 s | simulation attribute |

There are **no timers in the routing core**. Every operation is synchronous with the call that
caused it, and the only scheduled event the core produces is the redistribution process interrupt,
which is scheduled at the *current* simulation time. That is a strong and useful property: the
routing core adds no delay of its own, so all convergence delay in a scenario comes from the
protocols, the CPU models and the links. VERIFIED [the whole of ip_cmn_rte_table.ex.c contains one
scheduling call, and its time argument is the current time].

---------------------------------------------------------------------------------------------------

## 22. Deliberate simplifications and defects versus the RFCs and versus Cisco

22.1 **A metric of 0 with several next hops divides by zero.** The multipath selection sums
`1/metric`. Connected routes and freshly parsed static routes have metric 0. Reachable whenever one
prefix has two such hops. Our implementation treats a non-positive metric as weight 1.

22.2 **Unequal-cost load sharing is unconditional.** Cisco needs `variance` (EIGRP) or explicit
configuration; here *any* two next hops of one owner at one administrative distance share load, in
inverse proportion to their metrics. A protocol that does not want that must not install the second
path.

22.3 **The multipath threshold truncates by insertion order, not by metric.** With the threshold set
to *n*, the *first n* hops installed are used and a later, much better hop is ignored. Cisco's
`maximum-paths` keeps the best paths.

22.4 **Replacement leaks surplus next hops.** The replacement loop iterates the capped hop count
(section 7.3). With a finite threshold and more hops than the threshold, the surplus hops survive
under the new owner. Our implementation deletes the whole list and records this as a deliberate fix.

22.5 **A protocol holds at most one backup per prefix, and a second offer is dropped, not
compared.** If a protocol later has a *better* route for a prefix it already backs up, the better
route is lost until the backup is promoted or deleted.

22.6 **The destination cache stores its creation time as a 32-bit float**, so the staleness test
against the table's double last-update time loses resolution at long simulation times. At a
simulation time of 10⁶ s the float granularity is about 0.0625 s, so a route change can go unnoticed
by a cached flow for that long.

22.7 **No per-prefix administrative distance is applied by the table.** The per-protocol
`Administrative Weight (Prefix)` table exists and has a parser, but the distance the table stores is
whatever the protocol passes in; the table has no notion of a prefix-specific override.

22.8 **Route summarisation/aggregation is not a routing-core feature at all.** There is no
aggregation step in the common route table: no "install a summary and suppress its components", no
automatic classful summarisation. Each protocol summarises in its own tables and installs the
summary as an ordinary route — EIGRP, for example, with its own administrative weight of 5. The
routing core only ever sees the summary as one more prefix. (Longest-prefix match then does the
rest: a /16 summary and a /24 component coexist and the /24 wins for its own addresses.)

22.9 **No route ageing or withdrawal timer in the core.** The table never expires a route. A route
disappears only because its owner calls a delete, or because a link/interface event deletes a
connected route. RIP's 180 s expiry, OSPF's MaxAge and BGP's hold timer all live in their
protocols.

22.10 **The default route is not in the tree**, so a 0/0 route cannot be found by longest-prefix
match, cannot resolve a static route's or another default's next hop, and (for IPv6) does not exist
at all.

22.11 **Equal administrative distance from two different protocols is resolved first-come,
first-served**, with no tie-break on metric, protocol code or prefix. Two protocols configured to
the same weight therefore give an order-dependent FIB.

22.12 **Only OSPF and EIGRP support multiple processes** as redistribution sources; for every other
source protocol only the first configuration row is read.

22.13 **The IBGP/EBGP redistribution filter is applied only on the non-direct path.** A connected
prefix redistributed through the UPDATE_DIRECT path never consults the BGP sub-selector.

22.14 **Redistributing the whole table exits instead of skipping an absent address family.** The
loop over the two trees leaves the function when a tree is nil. An IPv4-only node is unaffected
(IPv4 is index 0); an IPv6-only node redistributes nothing at all at start-up.

22.15 **The `Local` /32 route is counted but silent on add and loud on delete.** Its creation writes
no statistic; its removal writes three. A run that brings interfaces up and down therefore reports
more deletions than additions.

22.16 **`Default Gateway` is accepted by the configuration and ignored by the model.**

22.17 **The five legacy external-route metric constants are dead.** Anything that implements them as
behaviour will diverge.

22.18 **The vendor/OS default-metric matrix lives outside the model library.** Without the data file
the fallback path cannot be reproduced; our implementation must therefore require an explicit
metric and treat "not configured on both levels" as "do not redistribute", which is what the
interpretation switch does for most pairs anyway.

22.19 **No authentication, no route tagging enforcement, no graceful restart** anywhere in the core.

22.20 **The spinlock is the only concurrency control, and it does not cover every writer.** It is
acquired in exactly four functions — entry-add, entry-delete (one next hop), entry-update and
clear-a-family — and **not** in route-delete (8.2), which removes a whole route, promotes a backup
and calls a protocol's install procedure entirely unlocked. VERIFIED [ip_cmn_rte_table.ex.c, the
four acquire sites]. A partitioned implementation can keep each node's table inside its own
partition instead and needs no lock at all, which is what ours does — and which also removes this
gap rather than reproducing it.

22.23 **A cyclic route-map `next map` chain overflows the stack.** The route-map evaluator recurses
into the map named by `next map` with no visited set, no depth bound and no self-reference check,
and a term with no match statements matches by default (15.5) — so a single route map whose
`Next Map Label` is its own label, or any cycle A→B→A, recurses until the process dies and takes
the whole simulation with it. There is no configuration-time validation of the chain either.
VERIFIED [ip_rte_map_support.ex.c, the apply-to-route core: the `next map` arm looks the label up
and calls itself, and the only termination is a label that does not resolve]. Our implementation
carries the set of maps already entered on the chain, reports
`PolicyEngine::ConfigError::RouteMapNextLoop` when the next map is one of them, and returns
"no action" (which denies the route) instead of recursing. This divergence is not switchable: the
original behaviour is a crash, so no test could assert it.

22.22 **An in-place update naming an absent next hop blackholes the prefix.** `entry_update` with a
valid new next hop collapses the hop list down to the named old hop by removing every hop and
re-inserting only the one that matches. If no hop matches, the list is left EMPTY, the helper
raises a recoverable simulation error, and the caller gets FAILURE — but the empty entry stays in
the tree with its owner, its administrative distance and the entry counter unchanged, and no
WITHDRAW is issued. It then wins longest-prefix match for the whole prefix, so the covering
supernet and the gateway of last resort are both unreachable for it until some protocol happens to
re-add the prefix. VERIFIED [ip_cmn_rte_table.ex.c, the next-hop-list-update helper: the recoverable
error is its only reaction to an empty list, and the caller's `changed == 0` path only releases the
lock]. Our implementation leaves the entry untouched and fails the call
(`Deviations::fix_empty_update_hop_list`).

22.21 **A failed backup promotion leaves a poisoned entry in the table forever.** There are three
ways out of the promotion that leave the entry behind: the backup owner's registry record or its
`routing information` attribute cannot be found; a classful destination fails the fast-address
conversion (and the owner is not EIGRP), so the install procedure is never even called; or the
install procedure is called and re-adds nothing. In each case the withdrawal aborts after having
already set the entry's administrative distance to infinity and popped the backup. The entry stays
in the tree with the departed protocol as its owner and its stale next hops, is still returned by
lookups, and is never withdrawn or redistributed. Because RIPng's registry handle is never cached (4.1), *every*
promotion of a RIPng backup hits this path. Our implementation removes the entry and issues the
WITHDRAW instead, and records the divergence.

---------------------------------------------------------------------------------------------------

## 23. Corrections and sharpenings relative to `spec-ip-icmp.md`

23.1 **Section 3.2's open question is closed.** OSPF and EIGRP really do publish their per-process
registry attribute with the quote characters inside the name: OSPF writes `"routing information
<process tag>"` and also a plain `routing information` for its first process; EIGRP writes
`"routing information <AS id>"`. VERIFIED [ospf_v2.pr.c, eigrp.pr.c, the format strings]. The same
convention appears for `"router id <n>"`, which OSPF keys by the process **array index** rather
than by the process tag. VERIFIED [ospf_v2.pr.c, ip_dispatch.pr.c]. What remains open is whether
OSPF's routeproc ids carry the same process tag the attribute name is built from, since the table
looks it up by the id's AS half — see 26.13.

23.2 **spec-ip-icmp 13.2's "better (smaller or equal with different protocol)" wording is loose.**
The code's test is `current.admin_distance > new.admin_distance` for the replace branch, so *equal*
distance from a different protocol falls to the backup branch. The present spec's section 7.4 is
the precise table.

23.3 **No correction here: the default administrative weight of a static route really is 1.** An
earlier draft of this document claimed 10 and asked the implementation to change. That was wrong:
the 10 (with symbol choices 10 and 20) is the column default of the `Static Routing Table` inside
`ip host parameters`, while the attribute the routing core reads on a router is the one inside
`ip router parameters`, whose column default is the symbol `1` = **1**. The IPv6 form's default is
1 as well. VERIFIED [ip_dispatch.pr.m, both definitions decoded; 18.3]. spec-ip-icmp 13.1 and
`sim/modules/ip` are therefore both correct and must not be changed.

23.4 **spec-ip-icmp 13.7 calls redistribution "out of scope"; it is now fully specified** (sections
13 and 14 here), including the ICI's single attribute name and payload, the four types, the
three-case UPDATE_DIRECT algorithm and the backup-list pruning.

23.5 **spec-ip-icmp 13.5's remark that "the gateway of last resort is chosen among [several next
hops] by the same 1/metric weighting" conflates two steps.** The gateway of last resort is *one*
candidate entry, chosen by the four-rule comparison of 10.3; the `1/metric` weighting then picks
one next hop *inside* that entry, exactly as for any other entry. Both statements are true but they
are different selections.

23.6 **The load-balancing default is Destination-Based at the attribute and per-packet at table
creation** (18.1). spec-ip-icmp 13.1 records the creation value and 16.2 the attribute value
without connecting them; the consequence (hosts load-balance per packet, routers per destination)
is new here.

23.7 **spec-ip-icmp 13.3's "lookup index above 14" is the cache key's third component**, not a
separate counter: the recursion level *is* the lookup index, which is why each level gets its own
cache entry (9.2).

---------------------------------------------------------------------------------------------------

## 24. How this plugs into our modules, and what `sim/modules/ip` must gain

### 24.1 What already exists and matches

`sim/modules/ip` (see [`ip.md`](ip.md)) already has, and I checked each against the sources for this
spec:

* `Fib` on `netaddr::Ipv4PrefixTable` — the Patricia tree of 6.1, one per node;
* the entry shape of 6.3 with prefix, protocol, `source_id` (the AS/process number of the routeproc
  id), administrative distance, insertion time, hop vector and backup vector;
* the four insertion cases of section 7 as `AddOutcome::{Created, HopAdded, Replaced, Backed,
  DefaultStored}`, and `AddOptions::only_if_absent` for the custom-protocol rule;
* the `indirect_next_hop` option of 6.5;
* `PortResolver` as the port-info verification of 7.1;
* the backup list with per-protocol install hooks (`InstallHook`), promoted on withdrawal — the
  mechanism of 8.3, with the registry lookup replaced by a registered callback;
* `1/metric`-weighted next-hop choice drawn from the caller's stream (9.3, 9.4);
* default candidates held apart with one gateway of last resort (10.1);
* recursive resolution with a loop check and the 15-step limit (9.5);
* the six `Route Table.*` statistics through a `StatSink` (19);
* the interface table, interface up/down through `set_link_state` and the observer codes
  −9001…−9004 (5.5);
* `RouteApi` as the protocol-facing facade, with `attach`, `interfaces`, `install`, `withdraw`,
  `withdraw_next_hop`, `set_install_hook`, `subscribe_events` (3.5, 4);
* `kCodeRedistribute = -100` and the `ip_ext_route` ICI format name, both already declared.

### 24.2 The two items the wave-3 reviewers left open, and exactly what to do

**(a) Redistribution must become a process interrupt carrying an ICI, not a C++ callback.**

Today: `Fib::set_redist_sink(proto, source_id, RedistSink)` with
`RedistSink = std::function<void(RedistAction, const RouteEntry&)>` and three actions
(Add / Update / Withdraw); `Fib::announce` calls the sinks directly, in `(protocol, source_id)`
order, inside the add/delete path.

Required:

1. a fourth action, `UpdateDirect`, with the value **4** (keep 0/1/2 for Add/Withdraw/Update so the
   numbers match section 13.2, and leave 3 unused);
2. a **redistribution matrix** on the FIB, exactly the shape of 13.1: a vector of rows keyed by the
   source routeproc id, each row a list of
   `{target routeproc id, metric, bgp_redist_type, address-family flags, route map}`, kept in
   ascending-source order; plus the routing-process vector of 3.4, `{routeproc id, process handle}`
   sorted ascending, which is what the UPDATE_DIRECT path iterates;
3. `install_redist_matrix_entry(target, source, metric, bgp_type, family, route_map)`,
   `redist_metric(target, source, family)`, `redist_route_map(target, source, family)` and
   `process_redistributes_direct(routeproc, family)` on the FIB;
4. `announce` replaced by the algorithm of 13.3 — including the per-target entry **copy**, the
   normalisation of 2.2 inside the copy, the backup-list pruning of 13.5, the three UPDATE_DIRECT
   cases, the combined target list of 13.4 with its `non_withdraw_count` split, and the IBGP/EBGP
   filter;
5. delivery as `op_intrpt_schedule_process(handle, op_sim_time(), kCodeRedistribute)` with an
   installed `ip_ext_route` ICI whose single attribute is named `redist info` and carries
   `{entry copy, redist type, table}` — the format already exists in `formats.hpp` and is unused;
6. the suppression of 16.7: no interrupt at all while the forwarding table is being imported;
7. `RouteApi`: replace `set_redistribution_sink` / `clear_redistribution_sink` with
   `install_redistribution(target, source, metric, …)` plus the protocol-side handling of interrupt
   code −100, and add the six "I redistributed this" notification helpers of 13.7 if the protocols
   want them.

The C++ sink must go, not merely be wrapped: a callback runs *inside* the installer's call, while a
process interrupt runs as a separate event at the same simulation time, after the installer
returned. Two protocols in one node therefore see different interleavings in the two designs, and
the real model's one is observable in event order.

**(b) The `routing information` registry attribute must be published.**

Today `sim/modules/ip` publishes the registry record of spec-ip-icmp 6.6 but not
`routing information`. Required: after the static table has been parsed, publish on IP's own
registry record the attribute `routing information` as a pointer to the record of 3.3
(`{table handle = the static table, install proc, inet install proc}`), so that the promotion path
of 8.3.1 can find the static install procedure the way the real model does — and so that a wave-4
protocol can publish its own record under the same name (and under the quoted per-process name for
OSPF and EIGRP, 23.1). The FIB's existing `InstallHook` registry then becomes the *implementation*
of that record rather than a parallel mechanism, and the lookup goes through
`op_pro_registry_attr_get`.

### 24.3 The other changes this spec requires in `sim/modules/ip`

| # | Change | Section |
|---:|---|---|
| 24.3.1 | *(withdrawn)* `default_admin_distance(Static)` stays **1**; the per-row `Administrative Weight` of the router's static table defaults to the symbol `1`. Add the `Null0` next-hop symbol and accept (and ignore) the `Route Tag` and `Community` columns | 18.3, 23.3 |
| 24.3.2 | static route metric: 0 at parse time, **1** when re-installed through the install hook | 11.3 |
| 24.3.3 | a `Default` (code 10) route source and the classful `Default Network(s)` attribute, with the four-rule candidate comparison of 10.3 including rules 2–4 (currently absent — spec-ip-icmp deviation 20.33) | 10.3, 10.4 |
| 24.3.4 | the resolved/unresolved **static** route lists and the re-check on every new entry; today only default candidates carry a `resolved` flag | 10.5, 11 |
| 24.3.5 | the entry flags of 6.4 as a flag word: our `resolves_default`, `resolves_static`, `hidden` cover three of the five; `candidate default` and `default network` are missing | 6.4 |
| 24.3.6 | a per-destination load-balancing cache keyed by (source, destination, lookup index) and invalidated by the table's last-update time, plus the `load_type` attribute; today every lookup is per packet | 9.2, 18.1 |
| 24.3.7 | `usage_threshold` with the creation value **1** and the router-only overwrite from `Multipath Routes Threshold`; and `hop_count` capping | 6.2, 9.3 |
| 24.3.8 | custom-protocol registration (label → id from 100 upwards) and the restricted semantics of 2.3 | 2.3 |
| 24.3.9 | the normalisation of 2.2 (External EIGRP → EIGRP, IBGP → BGP, ≥100 → Custom) as a function used by the redistribution engine and by the promotion switch | 2.2 |
| 24.3.10 | the convergence hook: a last-update stamp that carries a reason string only once the table has converged, and the four convergence statistic names of 19.1 | 19.1 |
| 24.3.11 | route maps, prefix lists and ACLs (section 15) — entirely absent today; at minimum the route-map table, the term/match/set model, the evaluation of 15.5 and the three lookup modes of 15.7, because the wave-4 protocols reference route maps from their redistribution configuration | 15 |
| 24.3.12 | forwarding-table export with the nine columns of 16.3 and import with the parser of 16.5; the export is also how a validation run captures a reference FIB from the real simulator | 16 |
| 24.3.13 | a deliberate, documented fix for 22.4 (replacement must clear the whole hop list) and 22.1 (metric 0 as weight 1) | 22 |
| 24.3.14 | `Route Table.Size` must count `Local` routes and both families, and the add path must suppress only the three writes (already correct per spec-ip-icmp 13.8 — re-assert it with a test) | 7, 19 |

### 24.4 Where it sits in our module graph

* **`sim/modules/ip`** keeps the FIB, the static table, the policy tables, the redistribution matrix
  and the registry publication. Nothing new is needed from `netmodel` beyond what `ip` already uses:
  nodes, processor modules, streams and the objid space of [`netmodel.md`](netmodel.md) §4.
* **`sim/modules/process`** supplies the FSM engine and the `op_*` layer
  ([`process.md`](process.md), [`process-kp-coverage.md`](process-kp-coverage.md)). The routing core
  is not a process, so it needs no new FSM; it needs KPs (24.5).
* **`netaddr`** supplies `Ipv4Prefix`, `Ipv4Address` and `Ipv4PrefixTable` — the longest-prefix match
  of 9.1 and the address-range arithmetic the prefix comparison of 10.3 rule 4 needs.
* **`results`** receives the six statistics of section 19 and the two convergence pairs of 19.1.
* The **wave-4 protocol modules** depend on `ip` only through `RouteApi` plus, after 24.2, the
  `ip_ext_route` ICI and the `routing information` registry attribute.

### 24.5 `op_*` KPs the routing core needs that the process module does not have

Checked against [`process-kp-coverage.md`](process-kp-coverage.md) (327 procedures).

Already present and sufficient: `op_ici_create`, `op_ici_attr_set`, `op_ici_attr_get`,
`op_ici_install`, `op_intrpt_schedule_process`, `op_intrpt_schedule_remote`,
`op_intrpt_force_remote`, `op_intrpt_code`, `op_intrpt_ici`, `op_pro_valid`, `op_dist_uniform`,
`op_stat_reg`, `op_stat_write`, `op_sim_time`, `op_sim_error`, `op_prg_log_handle_create`,
`op_prg_log_entry_write`, `op_prg_list_*` (including `insert_sorted`), `op_prg_mem_alloc`,
`op_prg_mem_free`, `op_prg_mem_copy_create`, `op_ima_obj_attr_get`, `op_ima_sim_attr_get`,
`op_topo_child`, `op_topo_child_count`, `op_id_self`, `op_pro_id`, and the registry under our own
names `op_pro_registry_register` / `_attr_set` / `_attr_get` / `_discover`.

**Missing, needed by this module:**

| KP family | What the routing core uses it for | Status today |
|---|---|---|
| `op_prg_vector_create` / `_access` / `_insert` / `_size` / `_destroy` | the routing-process vector (3.4) and the redistribution matrix (13.1) are both `PrgT_Vector` | **absent from the coverage table entirely** |
| `op_prg_bin_hash_table_create` / `_insert` / `_get` / `_destroy` | the per-destination load-balancing cache (9.2), keyed by a small integer array | **absent** |
| `op_prg_string_hash_table_create` / `_insert` / `_get` / `_destroy` | the route-map table (15.2), the custom-protocol label table (2.3) and IS-IS's process-id string→int map (2.1) | **absent** |
| `op_sim_at_end` | the export path chooses the "at End of Simulation" table name (16.3) | **unimplemented** |
| `op_intrpt_type_register` | steering FAIL/RECOVER interrupts to the observer child (5.5) | **unimplemented** (already a gap for `ip`) |
| `op_prg_pmo_define` | the three pool-memory object classes of the route table | **unimplemented**; an implementation detail we can simply not have |
| `op_prg_log_entry_write_options` | not used by the routing core | unimplemented, not needed |

**Needed but not `op_*` at all** — these are OPNET *packages*, not kernel procedures, and we supply
our own:

| Package | Our equivalent |
|---|---|
| `oms_ptree_*` (Patricia tree with "keep existing" insert, index access, size, clear with a free procedure) | `netaddr::Ipv4PrefixTable`; it must grow an *insert-keeping-the-existing-entry* operation that returns the existing entry, which is what section 7 relies on, and an index-ordered traversal for the export of 16.3 |
| `oms_routing_convergence_*` (register, event trigger with a reason, status check) | new; four statistic names in 19.1 and the 13-value object-type enumeration |
| `oms_pr_*` (process registry) | present as `op_pro_registry_*`; needs **quoted attribute names** to work (23.1) and an ordering guarantee on discovery, which the coverage table already states ("ordered by handle") |
| `oms_buffer_bgutil_*` (the CPU memory pool) | already modelled inside `ip` for the central CPU |
| `Oma_Ot_*` (output-table reader/writer) | new, only for 16.3/16.5; our `results` module writes binary scalars and vectors, so the OT text form is needed only to read the reference simulator's export |

---------------------------------------------------------------------------------------------------

## 25. Acceptance tests an implementation must pass

Each test states the expected number. Unless said otherwise the topology is built with
`sim/modules/ip/tests/ipnet.hpp` and every interface is /24.

**Identity and registry**

1. `routeproc_id(OSPF, 7)` equals `(1 << 32) | 7` = 4 294 967 303; `protocol_of` returns 1 and
   `as_of` returns 7. `routeproc_id(RIP, 0)` = 8 589 934 592.
2. Normalisation: External EIGRP(8) → 5, IBGP(9) → 4, 100 → 17, 137 → 17, every other code *c* → *c*
   for *c* in 0…19. AS numbers survive: normalise `(8 << 32) | 65000` = `(5 << 32) | 65000`.
3. Custom registration: registering the labels `"foo"`, `"bar"`, `"foo"` returns 100, 101, 100.
4. A node with one `ip` module publishes a registry record with `protocol` = `ip`; a protocol's
   discovery of `{protocol: "ip"}` in that node returns exactly **1** record. A router also
   publishes `gateway node`; a host publishes **0** such attributes.
5. After the static table is parsed, `routing information` is readable from IP's own record and the
   record's install procedure re-installs a static route (this is the 24.2(b) gap).

**Table creation**

6. A freshly created table on an IPv4-only node has: IPv4 tree present, IPv6 tree absent,
   `num_entries` = 0, `usage_threshold` = **1**, `load_type` = per-packet,
   `gateway_of_last_resort` = none, `last_update_time` = the creation time, and exactly **6**
   registered statistics with the names of section 19.
7. On a router, after initialisation, `usage_threshold` = **−1** (the `Multipath Routes Threshold`
   default `Unlimited`) and `load_type` = **1** (per destination). On a host both keep their creation
   values.

**Connected and local routes**

8. A router with four /24 interfaces, no protocols: the table's entry counter reports **8** and
   the `Route Table.Size` statistic's last sample is **7**, because the fourth `Local` route raises
   the counter without writing a sample (the samples are 1, 3, 5, 7 — see 28.1);
   `Number of Route Additions` has been written **4** times and `Total Number of Updates` **4**
   times (the four `Local` routes write nothing).
9. Failing the link of one of those interfaces: `Number of Route Deletions` is written **2** times,
   `Number of Next Hop Updates` **2** times and `Total Number of Updates` **4** times — the two
   routes leave through the one-next-hop entry point of 8.1, which writes the total twice per
   entry (section 12) — and the new `Size` sample is **6**. Recovering it: the counter is **8**
   again, the last `Size` sample is **7** (28.2) and only **1** more addition is counted.
10. A shutdown interface contributes **0** entries. An unnumbered interface contributes **0**.
11. A /32 interface address contributes exactly **1** entry (no `Local` route). A MANET interface
    contributes exactly **1** entry too, the `addr/32` connected route, and its link failure
    withdraws **that** route under **Directly Connected** — not the configured range, and not the
    /32 under `Local` (section 12).

**Insertion**

12. Free prefix: one `ADD` redistribution, outcome `Created`, hop count 1.
13. Same owner, same distance, second hop: outcome `HopAdded`, hop count **2**, one `UPDATE`, and
    **no** statistic written except `Time Between Updates (sec)` — not `Number of Next Hop
    Updates`, not `Total Number of Updates`, not `Size` (section 19, rows 1 and 4). Likewise for a
    replacement (test 15): the only write is the time-between sample.
14. OSPF (110) then RIP (120) for one prefix: the entry's owner is OSPF, its backup list has
    **1** element with distance 120, and **0** redistributions are issued for the RIP add (the owner
    is not connected).
15. RIP (120) then OSPF (110): the owner becomes OSPF, the backup list has **1** element with
    distance 120, one `UPDATE` is issued whose removed protocol is RIP.
16. Equal distance, different protocols (both configured to 110): the **first** installer keeps the
    entry; the second is a backup. Reversing the installation order reverses the result — the test
    asserts both.
17. Backup ordering: install owners at distances 110, 90, 200, 120 for one prefix (the 90 one wins).
    The backup list is then `[110, 120, 200]` in that order. Adding a second route at distance 120
    from a *different* protocol puts it **before** the existing 120 entry (list `[110, 120-new,
    120-old, 200]`, section 7.2); from the *same* protocol it is dropped and the list length stays
    **3**.
18. Directly connected (0) plus an OSPF route for the same prefix: owner stays connected, the OSPF
    route is in the backup list, and exactly **one** `UPDATE_DIRECT` is issued.
19. A connected route is never a backup: install OSPF first, then the connected route. Owner becomes
    connected, the backup list has **1** element (OSPF), and the connected route itself never appears
    in any backup list.
20. Custom protocol (id 100) into a free prefix succeeds; into a taken prefix returns failure and
    changes **nothing** (hop count unchanged, no redistribution, no statistic write). A second hop
    from the same custom protocol also fails.

**Withdrawal and promotion**

21. Owner withdraws one of two hops: hop count **1**, `Number of Next Hop Updates` and
    `Total Number of Updates` each written once, one `UPDATE`. Withdrawing a hop address the entry
    does not have returns **failure** and writes nothing.
22. Owner withdraws its only hop (the next-hop entry point, 8.1) with an empty backup list: the
    entry is gone, `Size` decreases by 1, and the counts are `Number of Next Hop Updates` **1**,
    `Number of Route Deletions` **1**, `Size` **1** and `Total Number of Updates` **2** — the
    double update write of 8.1 is the thing under test. One `WITHDRAW` redistribution. Withdrawing
    the whole route instead (8.2) gives `Total Number of Updates` **1** and no next-hop write.
23. Owner withdraws with a backup present: the install hook of the head backup is called **exactly
    once** with that prefix; after it re-installs, the entry's owner is the backup protocol, its
    distance is the backup's, the backup list is shorter by one, and the "route loss" log entry was
    written once. `Number of Route Deletions` is **not** written.
24. A non-owner calls withdraw-route: its backup entry is removed, the owner is untouched, the entry
    survives, and `Number of Route Deletions` is **not** written. A non-owner calling
    withdraw-next-hop changes nothing at all and returns success.
25. A missing install hook on promotion: a recoverable error is reported and the entry **stays** in
    the table, poisoned — owner unchanged, administrative distance infinity, backup list shorter by
    one, old next hops still present, `Number of Route Deletions` **not** written, **0**
    redistributions. A subsequent add from any protocol then replaces it (case 3). The test also
    asserts that our deliberate fix (deviation 22.21), if enabled, removes the entry instead —
    whichever behaviour the implementation picks must be the one asserted.

**Lookup and multipath**

26. Longest prefix match against a brute-force reference over 10 000 random prefixes and 10 000
    random addresses: **0** mismatches.
27. Two hops with metrics 1 and 1, threshold unlimited, 100 000 lookups from a fixed seed: each hop
    is chosen 50 000 ± 500 times (the test asserts the exact count for the fixed seed as a golden
    number, and the ±500 bound as the statistical check).
28. Two hops with metrics 1 and 3: the shares are 0.75 and 0.25 (weights 1 and 1/3 out of 4/3), so in
    100 000 draws 75 000 ± 600 and 25 000 ± 600.
29. Threshold 1 with hops of metrics 5 then 1: the metric-5 hop is returned **100 %** of the time
    (insertion order decides — test 22.3).
30. `least_cost` over hops 7, 3, 9 is **3** even with threshold 1. `cost_get(entry, 1)` is 3;
    `cost_get(entry, 99)` is 0.
31. A route whose next hop is invalid (a tunnel) returns the **destination address** as the next hop.
32. Recursion: a /32 route via a next hop that is itself reached through another route resolves in
    **2** steps; a two-route cycle fails with `loop = true` and writes one "invalid routing table"
    log entry; a chain of **15** indirect routes resolves (one lookup per route) and a chain of
    **16** fails (28.6).

**Defaults**

33. Two 0/0 routes at distances 110 and 1: the gateway of last resort is the distance-1 one,
    `best_default_route` is the same entry, `Size` stays **unchanged** (defaults never enter the
    tree), `Number of Route Additions` is **not** written and `Total Number of Updates` is written
    **twice** (once per candidate).
34. One owner announcing two 0/0 next hops: **1** candidate with **2** hops, one `ADD` then one
    `UPDATE`.
35. A 0/0 route whose next hop is unreachable goes to the unresolved list and is **not** the gateway
    of last resort; adding a route that resolves the next hop promotes it, sets the resolving route's
    *default* flag and makes it the gateway of last resort. The resolving route itself writes the one
    `Route Additions` sample of the step; the promotion writes none (28.3).
36. A lookup that misses the tree returns the gateway of last resort, with `via_default = true`; with
    no gateway it fails. For IPv6 it always fails.
37. Default-network comparison: a default-network candidate and a 0/0 candidate at equal distance and
    equal metric → the **default network** wins (rule 3); at metrics 5 and 3 → the 0/0 one wins (rule
    2); two default networks 10.0.0.0 and 192.168.0.0 at equal distance → **10.0.0.0** wins (rule 4).
38. Two 0/0 candidates at the same distance: the one added **first** stays the gateway of last resort.

**Static routes**

39. A static row with next hop on a connected network installs immediately: owner Static, distance
    **1** (the router column default, 18.3), metric **0**, and the resolving route carries the
    *static* flag only after the add returned.
40. A static row whose next hop needs another route stays unresolved; it is installed when that route
    appears, and the resolving route carries the *static* flag. Deleting the resolving route returns
    the static route to the unresolved list.
41. A static route resolved only by a 0/0 route stays **unresolved** (a default cannot resolve).
42. A `/0` static row becomes a default candidate with distance **1**, `Size` is unchanged, and the
    row appears on **neither** the resolved nor the unresolved static list (11.3).
43. A static route re-installed through the promotion path of 8.3 gets metric **1**.
44. A static next hop that is an interface name or `Null0` installs with **no** resolution lookup;
    the Null0 one has interface index **−10**.

**Redistribution**

45. With no matrix row for the source protocol, a non-direct add produces **0** interrupts.
46. One matrix row RIP→OSPF: a RIP add produces exactly **1** interrupt, with code **−100**, carrying
    an `ip_ext_route` ICI whose `redist info` holds type **0** (ADD) and a *copy* of the entry (the
    copy's address differs from the table entry's).
47. The same row, the RIP route then replaced by an OSPF route (better distance): the interrupt type
    is **2** (UPDATE) and the removed protocol in the engine's input is RIP. With the matrix instead
    holding only OSPF→RIP, the RIP process receives a **WITHDRAW** (type 1) whose copy's source
    protocol is RIP.
48. Address families: a matrix entry whose flags request IPv6 only receives **0** interrupts for an
    IPv4 route.
49. IBGP filter: an IBGP route (code 9) with a target configured for EBGP-only receives **0**
    interrupts; with IBGP+EBGP it receives **1**, and the copy's source protocol is **4** (BGP, after
    normalisation).
50. UPDATE_DIRECT: node has a connected /24, plus RIP and OSPF processes, with the matrix row
    RIP→OSPF only. The RIP route for that /24 enters the connected entry's backup list and OSPF
    receives exactly **1** interrupt of type **4**, whose copy's backup list has exactly **1**
    element (RIP). The same route with the matrix row IGRP→OSPF instead gives OSPF **0** interrupts.
51. UPDATE_DIRECT case 2: with a matrix row Connected→OSPF and no backups, OSPF receives **1**
    interrupt of type 4.
52. UPDATE_DIRECT case 3: with the RIP→OSPF row, after RIP's backup is deleted, OSPF receives **1**
    interrupt of type **1** (WITHDRAW) whose copy's source protocol is RIP.
53. Order: a node with processes registered as OSPF-1, RIP, EIGRP-5 receives UPDATE_DIRECT interrupts
    in ascending routeproc-id order — OSPF `(1<<32)|…`, RIP `(2<<32)|…`, EIGRP `(5<<32)|…`.
54. A target process that does not exist yet is skipped: **0** interrupts and no error.
55. With the import flag set, **0** redistribution interrupts are produced by any operation.
56. The whole-table redistribute entry point on an IPv4-only router with *n* entries produces exactly
    *n* UPDATE_DIRECT rounds; on an IPv6-only node it produces **0** (defect 22.14 — our
    implementation fixes it and the test asserts *n* with a note).

**Metric configuration**

57. A matrix row installed with metric 7 for (OSPF→RIP, IPv4): `redist_metric` returns 7 for that
    triple and *nothing* for (OSPF→RIP, IPv6) or (RIP→OSPF, IPv4).
58. A pair whose metric is "invalid" (−7) and whose route map has no `set metric` statement is **not**
    installed; with such a statement it is.
59. A process never installs a matrix row to itself: configuring RIP→RIP through the protocol-side
    algorithm of 14.2 yields **0** rows (the core's installer has no such test; see 14.2).

**Route maps**

60. A term with no match statements matches; its `set` clauses are applied; the action is the term's.
61. A map with terms `[deny if prefix in list A, permit]` denies a prefix in A and permits one not in
    A. Matching stops at the first term whose match succeeds unless its action is "next term".
62. A term with action "next term" applies its sets and continues; a term with action "next map"
    recurses into the named map, and a map naming a missing map passes the route.
63. A prefix-list entry carrying the override "deny" overrides a term whose action is "permit".
64. Policy routing: a map setting an output interface returns lookup mode **1** (bypass); one setting
    a *default* interface returns mode **2**; no such set returns mode **0**.

**Export/import**

65. Exporting a table with 3 entries and one gateway of last resort writes **9** columns in the order
    of 16.3, one row per next hop, plus the **three** rows of the gateway block: a blank separator,
    the gateway row, and the `* - candidate default` legend (two rows when no gateway is set);
    `Local` entries are omitted, a further next hop's destination cell holds a single space, and a
    candidate-default route's destination cell ends in `*`.
66. Re-importing that export reproduces the same entries: same prefixes, protocols, distances,
    metrics and interface indices; a row with a blank destination becomes an extra next hop of the
    previous prefix.
67. An import whose file is missing writes **1** warning and the simulation continues with an empty
    table.

**Determinism**

68. A 20-node scenario with two protocols per node and redistribution configured both ways produces a
    byte-identical result digest for 1/2/4 partitions and 1/2/4/8 threads.
69. The next-hop draw comes from the calling process's stream: forwarding the same packet sequence
    through the same node gives the same hop sequence regardless of what other nodes did first.

**Start-up order and wake-up**

70. **Initialisation order (our chosen order, section 4).** A router with two /24 interfaces and a
    RIP process: when the RIP process runs its first invocation, the FIB already holds the **4**
    connected and local entries and the static routes. The test asserts the entry count is 4 at the
    protocol's first invocation, and 0 before the IP root's route-table phase.
71. A node whose interfaces name RIP on one and OSPF on three sends exactly **2** wake-up
    interrupts, one per protocol, each with code **0**. A node whose interfaces name OSPF on eight
    interfaces sends exactly **1**.
72. Bit order: a node naming RIP, OSPF, BGP, EIGRP and IS-IS receives the five wake-ups in the
    order IS-IS, EIGRP, BGP, OSPF, RIP.
73. A node naming only RIPng sends **1** wake-up, to the RIP module, and **0** to a separate RIPng
    module.
74. A node naming OSPF on an interface but with no OSPF process registered writes **1**
    protocol-warning log entry and sends **0** interrupts. The same with BGP writes **0** log
    entries.
75. With the import flag set, every wake-up carries code **1** instead of 0, and the forwarding
    table is imported after the wake-ups were scheduled.

**Summarisation and ageing (negative tests)**

76. Installing a /16 with next hop Null0 (interface index −10), metric 0, administrative weight 5
    alongside a /24 component: a lookup inside the /24 returns the /24's next hop; a lookup inside
    the /16 but outside the /24 returns the Null0 port info. The table performs **no** suppression:
    both entries are present and `Size` counts both.
77. A route installed at simulation time 0 and never withdrawn is still present, with its original
    `insert_time`, after 10 000 simulated seconds with no protocol activity: the table ages
    nothing.

---------------------------------------------------------------------------------------------------

## 26. What I could not verify, and why

26.1 **The vendor/OS default redistribution metric matrix.** Its dimensions, its protocol
enumeration and its sentinel codes are verified, but every actual number lives in a data file loaded
at run time that is not part of the extracted standard-model library. I read none of the 8 × 6
cells. Section 14.3.

26.2 **`Routing Protocol(s)` numeric symbol values.** The labels decode cleanly from the model file
but the numeric values are stored in binary that did not decode reliably at that attribute. The
enumeration in section 5.2 is the one the *code* uses and is verified from the header, so an
implementation is safe; what is unverified is only the mapping the GUI writes.

26.3 **`Administrative Weight (Prefix)`.** The attribute exists on every protocol with default
`None` (re-verified in rip_v3.pr.m, igrp.pr.m and isis.pr.m for this check), and
`ip_rte_support.h` declares both a parser returning an array of prefix/distance pairs and a
per-prefix lookup. Neither body was read, so the column names and the matching rule (longest
prefix? exact? with ge/le?) are unknown. Section 18.4.

26.4 **Where the per-pair `Route Filter` prefix list is applied.** It is configured per (source,
target) pair but it is *not* stored in the redistribution-matrix entry, and I did not find its
application site. My reading is that each protocol applies it itself when it processes the
redistribution interrupt, but that is inference. Section 14.6.

26.5 **The OSPF "metric of 20" in the help text** of `Redistribution` = Enabled (the help text itself is now VERIFIED present in ospf_v2.pr.m). No code path
I read produces 20, and the header constant for OSPF external routes is 100 (and dead). Section
14.1/14.5.

26.6 **The prefix-list matching rule.** I read the entry fields (network, action, length, ge, le,
override) but not the comparison function, so the exact semantics of ge/le and of an entry whose
ge/le are unset are inferred from IOS. Section 15.6.

26.7 **The bulk "redistribute from all protocols" configurator.** Declared in the header and called
from the VRF code; I did not read its body, so the order in which it installs the rows and whether
it includes the connected source by default are unverified. Section 13.1.

26.8 **Whether a wake-up interrupt or a connected-route insertion reaches a protocol first.** Both
happen at simulation time 0, in different initialisation phases of the IP root; the wake-up is
*scheduled* in the earlier phase and the connected routes are inserted in the later one, so the
kernel's event ordering decides. Our implementation fixes the order (connected routes first) and
test 70 of section 25 pins it down. Carried over from section 4.

26.9 **Which destinations the classful "fast address" conversion accepts.** I did read the
conversion: it is a lookup of the address in a *global, network-wide* table of the IP networks that
exist in the simulation (the "NATO" networks table), returning a small integer index, or the
invalid sentinel −1; on a miss it writes a line (time, module hierarchical name, the address) into
a separate address-error log file and writes one simulation-log entry pointing at that file.
VERIFIED [ip_rtab_sup_v4.ex.c, the network-conversion function]. What I could **not** verify is how
that global table is populated — which addresses and networks get registered into it and when — so
I cannot say for a given prefix whether the conversion succeeds. Section 8.3.2. Note that
`ip_dispatch.pr.c` deliberately adds the destinations of configured static routes to that table so
that statically configured but otherwise absent networks can still be redistributed. VERIFIED
[ip_dispatch.pr.c, the call that passes `Static Routing Table`, `Destination Address`,
`Subnet Mask` and the class-based mask sentinel].

26.10 **The Patricia-tree package's own behaviour** beyond the six operations the route table uses
(add-keeping-existing returning the existing entry, address lookup = longest prefix match, access by
index, remove by index, size, clear with a free procedure). In particular I did not verify that
index order equals prefix order; the route table's comment claims entries are "stored in decreasing
order of prefix length", which is a statement about the *lookup*, not necessarily about the index
order the export of 16.3 walks.

26.11 **IPv6 specifics.** Everything here is the IPv4 path. The IPv6 tree exists, the add/delete
paths are family-generic, and the differences I verified are: no gateway of last resort, no default
candidate lists, 128-bit keys, and the whole-table redistribute defect of 22.14. Anything else about
IPv6 in the routing core is unverified.

26.12 **VRF behaviour.** Every function in the route table has a VRF branch and I read the branch
conditions (a VRF table short-circuits the resolved-routes check; a /0 route in a VRF *does* enter
the tree; a VRF forces IBGP+EBGP redistribution from BGP) but not the VRF package. Out of scope and
unverified.

26.13 **Whether OSPF's routeproc ids carry its process tag.** OSPF publishes its per-process
`"routing information <n>"` attribute keyed by the configured **process tag**, while the route table
looks it up keyed by the **AS-number half of the routeproc id** of the backup entry. Both format
strings were read and are identical; what was not read is how OSPF composes the routeproc id it
installs routes with. If the two differ, promotion of an OSPF backup silently fails (and leaves a
poisoned entry, 22.21). Section 3.2.

26.15 **Two export cells the routing core cannot fill.** The `Next Hop Node` cell carries the node
name the next-hop address resolves to, and the `Outgoing LSP` cell of an LSP hop carries the LSP's
configured name. Both need a network-wide map the routing core does not have (the first an
address-to-node-name index, the second the MPLS package's LSP registry), so our writer leaves
`Next Hop Node` at the `N/A` the real writer starts from and names an LSP hop `LSP<minor port>`.
Neither cell is read on import. Section 16.3.

26.14 **Nothing in this document was executed.** The live simulator was reachable during both the
writing and the fact-checking session, but no scenario was built against it, so every number here
comes from reading, not from observation. The acceptance tests of section 25 are therefore
specifications of what our implementation must do, derived from the sources — not measurements of
what the reference simulator did. The expected numbers in section 25 were re-derived by hand
against the code during the fact-check; the ones that changed are listed in section 27.

---------------------------------------------------------------------------------------------------

## 27. Fact-check log: what the independent re-read changed

The document was re-read claim by claim against the installation by someone who was not its author.
Everything in sections 2.1–2.3, 5.1–5.4, 6.1–6.6, 7, 9.1–9.3, 13, 14.3–14.5, 15.2–15.7, 16.1–16.4,
17, 18.1, 18.4 and 19 survived unchanged. These claims did not, and the sections above now carry
the corrected version:

| # | Section | What was wrong | What it is |
|---:|---|---|---|
| 1 | 18.3, 23.3, 24.3.1, 21, tests 39/42 | "the static route's default administrative weight is 10, not 1" — filed as a correction to `spec-ip-icmp` and to `sim/modules/ip` | **1.** The 10 (choices 10/20) is the column default of the `Static Routing Table` inside `ip host parameters`; the router tree's column, which is the one the core reads, defaults to the symbol `1`. The implementation was already right and must not be changed |
| 2 | 7.2, 7.4, test 17 | equal-distance backups sort *behind* the entries already holding that distance | They sort **in front of** them: the insert position counts only strictly-lower distances and the list package inserts *at* that index |
| 3 | 8.1, tests 21/22 | the next-hop statistics and the stamp happen only when more than one hop remains | They happen on both paths, so withdrawing the last hop writes `Total Number of Updates` **twice**; the hop is also removed before the "was it the last one?" test |
| 4 | 8.3, test 25 | a missing install-procedure record drops the entry | The entry survives, poisoned at distance infinity, with no deletion statistic and no WITHDRAW (new deviation 22.21) |
| 5 | 8.3 | statistics, then stamp, then WITHDRAW; default-network re-evaluation at the end, unconditionally | WITHDRAW first, then the statistics and the stamp, then the resolved-routes check; the default-network re-evaluation runs only on the backup branch's two early exits |
| 6 | 8.3.2 | "EIGRP and IS-IS are exempt from the fast-address test" | Both names are in the guard, but IS-IS uses the prefix form and never reaches it, so EIGRP is the only effective exemption |
| 7 | 8.4 | a call from a non-owner fails; the redistribution type may be UPDATE_DIRECT | A non-owner call refreshes that protocol's backup source object and returns its status; the type is **always** UPDATE; a valid new next hop first collapses the hop list to the named hop; the source object is overwritten unconditionally |
| 8 | 8.2, 22.20 | the spinlock serialises "the whole add/delete operation" | Route-delete — whole-route withdrawal, backup promotion and the install-procedure call — runs entirely **unlocked**; the lock covers only entry-add, entry-delete, entry-update and clear |
| 9 | 10.4 | the default-network candidate takes its metric from the resolver and the resolver is flagged DEFAULT_NETWORK; then a full gateway re-scan | The candidate's key is `<network>/0`, it starts at distance infinity, it **shares the resolver's next-hop list by pointer**, the resolver gets DEFAULT_NETWORK *and* CANDIDATE_DEFAULT, and the gateway choice is updated incrementally. A **non-classful** default network additionally installs a static route to its natural network at distance 1 |
| 10 | 11.2, 18.3 | five/six static-table columns | Seven on the router (`Route Tag` and `Community` added, and `Next Hop` carries a `Null0` symbol); four on the IPv6 host table |
| 11 | 11.3 | the resolver's STATIC flag is set before the add; the metric comes from a named constant | The flag is set after the add returns; both the 0 and the 1 are literals, and the named constant is used only on the VRF path. A `/0` static row is put on neither list |
| 12 | 14.1 | the attribute tree is called `Route Redistribution`; every protocol has a `Redistribution Limit` | It is called **`Redistribution`** (`Route Redistribution` occurs in no model file); the limit exists on OSPF, EIGRP and IS-IS only, and `Subnet Redistribution` is OSPF-only |
| 13 | 4.1 | RIPng's registry handle is cached during the wake-up scan | The scan stops at bit 5, so the RIPng branch is unreachable and the handle is never set — which makes promotion of a RIPng backup always hit the defect of 22.21. The custom-protocol loop is also gated on *operate* mode, so an importing run wakes no custom protocol at all |
| 14 | 2.4, 19.1 | four `Direct`→`Local` sites and five reason-string sites | Ten reason-string sites, seven of which substitute; the three default-route sites do not. Four distinct patterns, and the reason table gained the next-hop-delete and entry-update rows |
| 15 | 19 rows 1, 2, 4 | `Total Number of Updates` is written on "every change", including a next-hop addition and an owner replacement | The add path writes statistics **only** when it creates a new entry; cases 2, 3 and 4 write nothing but the time-between sample. `Number of Next Hop Updates` is a removal/change counter, not an addition counter (tests 13 and 21 adjusted) |
| 16 | 3.1, 19.1, 20 | the record's attribute list; "the table registers with the convergence package"; log handles take three arguments | Three further registry attributes exist (`protocol type`, `ip table handle`, `ip networks table handle`); it is the IP root that registers the table; the handle creator takes four arguments |
| 17 | 7.1, 17.3 | the port-info log entries are unconditional; the Infinity symbol's value is −1 per the model file | Both log entries are inside debug guards; −1.0 comes from a constant in the CPU process model, the model file's symbol value did not decode |
| 18 | 3.2 | the quoted per-process attribute name is settled on both sides | The *names* match, but OSPF keys it by process tag while the table keys it by the routeproc id's AS half; whether those agree is now 26.13 |

Two clean-room repairs were made at the same time: the protocol-name array is now recorded as a
list of facts rather than reproduced as a source literal, a sentence that advertised its own
closeness to a source comment was rewritten, and a quoted error-message string was replaced by a
description of the error.

---------------------------------------------------------------------------------------------------

## 28. Corrections made while implementing the spec (`sim/modules/rtesupport`)

The module was built from this document and its acceptance tests. Six statements had to be
corrected on the way; each correction is marked in the section it belongs to as well, and the
implementation asserts the corrected number.

28.1 **Test 8's `Size` expectation.** "a router with four /24 interfaces … `Route Table.Size`
reports **8**" conflates the table's own entry counter with the statistic. The counter *is* 8, but
the fourth `Local` route raises it silently (section 19 row 5, deviation 22.15), so the last sample
the statistic carries is the one the fourth *connected* route wrote: the sequence is 1, 3, 5, 7.
The test now asserts `num_entries() == 8` and a last sample of 7.

28.2 **Test 9's recovery expectation.** Same cause: after the recovery the counter is 8 again and
the last `Size` sample is 7, because the pair's `Local` route is inserted last and writes nothing.

28.3 **Test 35's addition count.** "all without a further `Route Additions` write" reads as if the
whole step writes none. The route that resolves the unresolved default *is* a new tree entry and
writes exactly one; what writes nothing is the promotion of the candidate from the unresolved to
the resolved list. The test asserts exactly one addition.

28.4 **Test 65's gateway rows — WITHDRAWN.** This correction read "two extra rows are produced for
the gateway of last resort" as two *shapes* of one row and had the implementation write a single
gateway row. A wave-4 reviewer checked the writer itself and the correction is wrong: the function
writes a blank separator row, then the gateway row in one of its two shapes, and — only when a
gateway is set — a third row carrying the `* - candidate default` legend. So the export carries
**three** extra rows with a gateway set and **two** without, and the original "two extra rows" of
16.3 was the closer reading. 16.3 now states the three rows, the `*` marker they explain, and the
cell texts of the whole writer; test 65 expects 4 + 3 rows.

28.5 **A default-network candidate is appended, not folded.** Section 10.4's pseudocode says
"append cand to table.resolved_default_routes", while 10.2 uses `default_route_list_add`, which
folds a new candidate into an existing one of the same routeproc id. The two look alike and the
difference is load-bearing: every default network is owned by the one pseudo-protocol `Default`, so
folding them would leave a single candidate and rule 4 of the comparison in 10.3 (prefer the
numerically lower prefix of two default networks) could never fire. The append in 10.4 is
therefore *not* the folding list-add of 10.2.

28.6 **Test 32's step count.** "a 16-step chain fails, a 15-step chain succeeds" does not say what
a step is. Resolving the last host of a chain of *n* indirect routes costs *n* lookups (one per
host), so the chain of 15 routes is the one that resolves within the 15-step limit and the chain of
16 is the one that fails. The test builds the chains that way.

Two further findings are properties of our own kernel rather than corrections to this document, and
are recorded here because the next implementer will meet them:

* the `redist info` attribute of the `ip_ext_route` ICI (13.6) must be declared as an **unsigned**
  field in our packet/ICI model, because the pointer accessors store a pointer as an unsigned
  value; declaring it signed makes every `set` fail silently and the receiving protocol sees no
  payload;
* an attribute a process model *declares* (with its default) shadows a value set programmatically
  on the module, because `op_ima_obj_attr_get` answers from the declared default. `Backplane
  Transfer Rate` (17.2) is therefore configured by writing the module attribute, which is what the
  real model does anyway.

Where the module lives, and what it covers, is [`rtesupport.md`](rtesupport.md); the two items this
spec's section 24.2 asked of `sim/modules/ip` are implemented there.
