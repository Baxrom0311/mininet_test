# multicast — IP multicast (IGMP and PIM sparse mode)

> **Known disagreements with the reference live in [`reference-findings.md`](reference-findings.md).**
> That register is the list this document defers to: an entry there is open until a pull request
> closes it, and a machine-checked test keeps the declared count honest. Anything this document
> says that the register contradicts, the register wins.

Library `netlab_multicast`, namespace `netlab::multicast`, sources in
`sim/modules/multicast/`. The behaviour contract is `sim/docs/spec-ip-multicast.md`; section 29 of
that file holds the corrections and clarifications this implementation produced, and this document
describes what was built.

Everything here is a process model on `netlab::process`: a static `FsmDef` table plus executives
and conditions bound by name, reaching the kernel only through the `op_*` KP layer. Nothing talks
to `netlab::kernel` directly and nothing was copied from OPNET.

## 1. What is modelled

OPNET 14.5 offers DVMRP, PIM-DM, PIM-SM, PIM-SDM and IGMP v1/v2/v3 in the GUI and simulates
**IGMPv2 + PIM-SM** (spec 1). So does this module. The IGMP `Version` selector, the per-interface
PIM `Priority`, the immediate-leave and allowed-groups ACLs, CGMP, the token-ring functional
address, multicast rate and route limits, multicast static routes and route-map scoping are
accepted and ignored, exactly as they are there. There is no PIM-DM and no DVMRP to write.

## 2. Processes and the module layout

| Model name | Class | Instances | Spec |
|---|---|---|---|
| `ip_mcast_dispatch` | `McastDispatch` | one per node | 3, 4, 5 |
| `ip_igmp_host` | `IgmpHost` | one per node that is not a multicast router | 10 |
| `ip_igmp_rte_intf` | `IgmpRouterIface` | one per IGMP-enabled interface of a router | 11 |
| `ip_igmp_rte_grp` | `IgmpRouterGroup` | one per (interface, group) a report was seen for | 12 |
| `ip_pim_sm` | `PimSm` | one per multicast router | 15–20 |
| `ip_custom_mrp` | `CustomMrp` | one per router whose protocol is not PIM-SM | 21 |

`ip_mcast_dispatch` is the root process; the other five are its children and own no module, no
stream and no queue, exactly as in the reference model. It plays the multicast part of
`ip_dispatch` and nothing else (spec correction 29.5): the module's input and output stream index
`i` is interface `i`, and the stream one past the last interface is the higher layer (an
application or `ip_encap`).

Supporting headers: `types.hpp` (the vocabulary), `formats.hpp` (the two packet formats and the
PIM body store), `registry.hpp` (the node's group registration list), `igmp_attrs.hpp` (the IGMP
attribute trees and derived timers), `mroute.hpp` (the multicast route table), `pim_nbr.hpp`
(neighbours and the DR election), `rp.hpp` (the group-to-RP mapping), `node.hpp` (the setup, the
module data and the root process).

## 3. Configuration

One `McastSetup` per module, installed with `set_mcast_setup(module, setup)` before the run, is
the seam that stands in for the node's attribute tree. It carries the interface table, the
`gateway` flag, `IP Multicasting → Multicast Routing` and `Multicast Routing Protocol`, the host
`Multicast Mode`, the `Start Time` outcome, the IGMP host and router attribute trees, the PIM
configuration, the two `Sim Efficiency` switches, the `RPF Interval Configuration` rows, the RP
selection switches and the node's unicast routes (or `use_ip_fib` to read the `ip` module's FIB
instead).

### 3.1 Defaults that matter

| Attribute | Default | Effect |
|---|---|---|
| `IP Multicasting → Multicast Routing` | Disabled | the node is a multicast router |
| `Multicast Routing Protocol` | As Specified On Interface | PIM-SM; `CUSTOM` builds `ip_custom_mrp` instead |
| `IP Multicasting → Start Time` | `constant (65)` s, clamped up to 5 s | PIM-SM's and every IGMP router interface's start |
| `IGMP Sim Efficiency` | **Enabled** | collapses every repeating IGMP message to one |
| `PIM-SM Sim Efficiency` | **Enabled** | one Hello per interface, no periodic Join/Prune, no RPF update, no (S,G) data timeout |
| IGMP `Query Interval` / `Query Response Time` / `Querier Timeout` | 60 s / 10 s / **120 s** | the 120 is a literal default, not the auto-calculated 125 |
| IGMP `Startup Query Interval` / `Count` | Auto ⇒ 15 s / 2 | |
| IGMP `Last Member Query Interval` / `Count` | 1000 ms / Auto ⇒ 2 | `timer*` = 2 s |
| IGMP `Group Membership Interval` | Auto ⇒ 130 s | |
| host `Robustness Variable` / `Unsolicited Report Interval` | 2 / 10 s | one repeat, at the full interval |
| PIM `Hello Interval` / `Hello Holdtime` | 30000 ms / `3.5 × Interval` ⇒ 105 s | |
| PIM `Join/Prune Interval` / `Holdtime` / `Data Timeout` | 60000 ms / `3.5 ×` ⇒ 210 s / 210000 ms | |
| PIM `SPT Threshold Configuration` | **0 rows** ⇒ threshold 0 bps, interval 1 s | the switch happens at the first data-rate tick |
| PIM `Register Suppression Timeout` / `Register-Stop Suppression Timeout` | 60 s / 1 s | |
| `RPF Interval Configuration` | 0 rows | no periodic RPF update |

`resolve_igmp_timers` implements the whole of spec 9.4: the per-interface value first, `-2`
falling back to the router-wide one, the five `Auto-Calculate` formulas with their integer
truncation, the `Query Response Time > Query Interval` clamp and the "no matching row reads the
router-wide group directly" rule.

## 4. Packet formats

`ip_igmp` is 64 bits (type 8, max resp time 8, checksum 16, group address 32) and `ip_pim_sm`
carries the 32-bit PIM header plus a zero-size body and a nested `data pkt`. Two mapping notes,
both following the convention `sim/modules/ip` already uses (declared field widths never determine
a packet's size, which is always set explicitly):

* `max resp time` is declared 32 bits wide although it is 8 bits on the wire, because the group
  process writes 1000 (milliseconds) into it and the reference field accessors do not truncate;
* a PIM body is a structure field of declared size 0 there, and our packet module has no structure
  fields, so `message` is a zero-width pseudo field holding a handle into `PimBodyStore` — the
  body costs no bits either, and a Register's encapsulated datagram does cost its own.

Simulated sizes: Hello 96 bits, Join/Prune `96 + 96·G + 64·S`, Register-Stop 96 bits, Register
`64 +` the encapsulated datagram. The carrying datagram adds the 160-bit IPv4 header, with TTL 1
for Hello and Join/Prune and 32 for Register and Register-Stop.

## 5. IGMP

### 5.1 `ip_igmp_host` (spec 10)

States `INIT`, `IDLE` (the only blocking one), `JOIN`, `QUERY`, `TIMER`, `REPORT`, `LEAVE` and
`ERROR`. The condition order out of `IDLE` is `JOIN_GROUP`, `LEAVE_GROUP`, `QUERY_RECVD`,
`REPORT_RECVD`, `DELAY_TIMER_EXPD`; an unrecognised event ends the simulation, which is what
`ERROR` is for (the reference model has no default transition there and calls `op_sim_end` from the
exit executive).

One record per (group, interface) with one delay timer shared by the unsolicited repeats and the
query answers. A join sends one report at once and, with efficiency off, `Robustness − 1` repeats
one full `Unsolicited Report Interval` apart. A query draws exactly one delay per group per query
as `max_resp − uniform(max_resp)`, so the result is in `(0, max_resp]` and never 0, and only
shortens a running timer. A report from another host cancels the timer and clears the repeat
counter for good. A leave is sent to `224.0.0.2` only if this host sent the most recent report.

A group-specific query for a group the host has not joined is **ignored** (the reference model
dereferences a null record).

### 5.2 `ip_igmp_rte_intf` (spec 11)

States `INIT`, `START`, `QUERIER`, `NON-QUERIER`, `REPORT_RECVD`, `QUERY_RECVD`. Every interface
starts as the querier and queries at the start time. The election is the IGMPv2 one, decided per
received general query by a **signed** comparison of the two 32-bit addresses, and three
asymmetries are reproduced: a leave is acted on only in `QUERIER`, a group-specific query only in
`NON-QUERIER`, and the query timer and the other-querier-present timer share one event handle.
With `IGMP Sim Efficiency` enabled the other-querier-present timer is never started, so a router
that once heard a lower-addressed querier stays a non-querier for the whole run.

`Query Response Time` is written into `max resp time` in **seconds** while the host reads that
field as tenths of a second, so the hosts' report spread is one tenth of the configured value.
That is the model's own unit defect and it sets an observable number, so it is reproduced.

### 5.3 `ip_igmp_rte_grp` (spec 12)

States `INIT`, `MEMBERS PRESENT`, `CHECKING MEMBERS`, `REXMT_TIMER_EXPD`, `LEAVE_RECVD`,
`GS_QUERY_RECVD`, `REPORT_RECVD`. The group-timer expiry and the efficiency-mode leave are handled
in the two exit executives, which notify PIM-SM with "−", unlink the child from its parent's list
and destroy it. The group-specific query the child sends carries `Last Member Query Interval`
(1000) in a tenths-of-a-second field, which the host reads back as 100 s — the unit confusion of
5.2 again, and the reason a leave expires the group after `timer*` = 2 s even with a member still
present.

An event neither blocking state lists is **ignored with a log entry** rather than ending the
simulation (deviation 26.4m).

## 6. PIM-SM

Three states (`INIT`, `START`, `IDLE`) and fourteen self-loops on `IDLE`, one per transition code,
plus a default that reports an invalid event. The containers are the ordered multicast route table
((S,G) at the head, (\*,G) at the tail), the neighbour list, the DR array, the per-interface array
and the merged RP list.

| Mechanism | Where | Notes |
|---|---|---|
| Hello and the holdtime option | `send_hello_msg`, `hello_msg` | one option (type 1, length 2, value = the holdtime); loopbacks skipped; the neighbour lookup is by address only; a refresh never re-runs the election |
| DR election | `pim_nbr.cpp` | highest address wins, full stop; the expiry sweep at the top is the only non-DR neighbour expiry and uses a 1 ns tolerance |
| RP discovery | `rp.hpp`, `shared_rp_config()` | there is no protocol: the auto-RP and bootstrap candidate lists are the union of every node's configuration, built in (module objid, row index) order before the first event, and merged into each router's list at its own start time |
| group-to-RP selection | `RpTable` | longest prefix, then source precedence, then bootstrap priority, then the RFC 2362 hash, then the higher address; memoised per group, including the "no RP" answer |
| (\*,G) and (S,G) state | `rte_plus`, `rte_minus`, `join_prune_msg`, `all_spt_entries_oif_*` | a Join is sent when the oif list is non-empty and a Prune when it is empty; that one rule plus the four entry types is the whole of the upstream signalling |
| oif expiry | `oif_entry_expire` | sends **no** Prune, unlike every other path that empties an oif list |
| (S,G) data timeout | `reset_data_timer`, `data_timeout` | every (S,G) forward resets it; expiry removes the entry and its byte counter and sends no Prune |
| data forwarding | `data_pkt`, `mcast_pkt_forward` | one copy per oif, in oif-list order, each handed to IP by a procedure interrupt at the current time; the byte counter lives on the (\*,G) entry, is keyed by source, holds **bits** and is updated once per datagram |
| register / register-stop | `send_register_msg`, `register_msg`, `register_stop_msg` | the Register is a unicast to the RP with TTL 32 carrying the original datagram; a Register-Stop with no matching (S,G) entry at the RP is not rate limited |
| SPT switchover | `spt_setup`, `data_rate_timer_expired` | with 0 threshold rows the test is "any data at all" at the first 1 s tick; with one row at its defaults (`First Packet`) the switch happens on the first counted datagram and the data-rate timer never starts |
| Assert | — | not modelled, because it does not exist in OPNET 14.5 |
| failure / recovery | `fail_recover` and friends | node failure clears every container and every timer; link failure clears that interface's oifs (for both reasons), iifs, neighbours and DR entry; recovery sends one Hello per interface and restarts the periodic Join/Prune and the RPF update (the latter at the constant 50 s offset) |
| periodic RPF update | `rpf_update` | a Join to the new upstream, **no** Prune to the old one, and the new iif is removed from the oif list |

`PIM-SM Sim Efficiency` rewrites the configuration rather than branching: every Hello holdtime,
the Join/Prune holdtime, the RPF period and the data timeout become the infinite sentinel. SPT
switchover still happens.

## 7. From the group address to the link layer

There is no IP-multicast-to-Ethernet-multicast mapping in OPNET 14.5 and there is none here. The
next hop written for a multicast datagram is the **outgoing interface's subnet broadcast address**,
and `netlab::arp` already sends a class-D or broadcast next hop to the MAC broadcast address with
no ARP exchange. Every station on a segment therefore receives every multicast frame and the
filtering happens at IP against the node's registration list. A switch cannot do IGMP snooping,
because there is nothing to snoop on in the MAC header.

A child that asks IP to route a message instead of naming an interface (`out_intf = -1`: a
Register towards the RP, a Register-Stop towards a first-hop DR) gets a unicast lookup and the real
next hop.

## 8. Statistics

| Group | Names |
|---|---|
| IP | `IP.Multicast Traffic Sent (packets/sec)`, `… Received (packets/sec)`, `… Dropped (packets/sec)`, `… Dropped (bits/sec)` |
| IGMP host | `IGMP Host.IGMP Traffic Sent/Received (bits/sec)` and `(packets/sec)` |
| IGMP router | `IGMP Router.IGMP Traffic Sent/Received (bits/sec)` and `(packets/sec)` |
| PIM-SM | `PIM-SM.PIM-SM Control Traffic Sent/Received (bits/sec)` and `(packets/sec)`, `PIM-SM.PIM-SM Register Messages Sent/Received (bits/sec)` and `(packets/sec)` — each registered local **and** global |
| per interface | `IP Interface.Multicast Traffic Sent/Received (packets/sec)` and `(bits/sec)`, with `" on <interface>"` appended. **Sent counts forwarded data, not only control** — it is written for every datagram PIM-SM hands to IP with a real interface index, which is what the reference's one funnel `ip_pim_sm_ip_process_invoke` does, and it is NOT gated on `pim_sm_status`; the Received side is (G1) |
| convergence | `PIM-SM.Router Convergence Activity` and `… Duration`, dimensioned per group |

Every one is written as "the value, then a 0 at the same simulated time", which is what makes a
bucket-average collector produce a rate. The `IGMP Router.*` series is one per module, shared by
every interface process and every per-group child (spec correction 29.7). The per-interface
statistics are registered under their final name, because the KP layer has no dimensioned-statistic
rename.

## 9. Logs

`McastLog` holds the eleven handles of spec 13.2 and 20.5, caps each at 25 entries as the real
handles do, and implements the accumulate-then-emit split: the "no RP for this group", "no unicast
route", "SPT set up" and "invalid RP configuration" warnings are collected during the run and
written as one consolidated entry per (kind, text) with its occurrence count at end of simulation.

## 10. Determinism

* Every container whose order is observable is ordered: the route table, the oif lists, the
  neighbour list, the RP list, the registration list and the custom-MRP table. No `unordered_*`
  anywhere.
* A timer never names a route entry or a neighbour by address: both carry a dense per-node id
  (`RteId`, `NbrId`) assigned in creation order and never reused, and the timer carries the id.
* The one random draw of the protocol (the register-suppression jitter) comes from a named
  `rng::Rng` stream keyed by (node, G, S) whose substream advances with the draw count, instead of
  the one image-wide `uniform(0.5, 1.5)` stream the reference model uses.
* The auto-RP and bootstrap candidate lists are built in (module objid, row index) order, not in
  process-initialisation order.
* The convergence dimension index is assigned per node in first-seen order.
* The module's registries are mutex-guarded, because a node registers its module data while a
  parallel run is initialising; nothing is ever iterated for a result.
* Acceptance test 51 compares a digest of every send, route table and delivery across 1, 2 and 4
  partitions crossed with 1, 2, 4 and 8 threads.

## 10a. The attribute interface

`FsmDef::attributes` is the list a model *declares*: the names, types, defaults, units, doc
strings and symbol maps that `process::Network` seeds onto a module at creation, that
`Network::attr_symbol` resolves display strings through, that the process editor encodes and
that the CLI lists. A model with an empty list cannot be configured from the CLI or the
interface at all.

An empty list is not automatically a gap. A reference `.pr.m` file's string table begins with
the model's *own* attributes and then the inherited module set (`begsim intrpt`, `doc file`,
`nd_module`, ... `super priority`); a model whose table starts straight at `begsim intrpt`
declares nothing of its own, and for that model an empty list here is the parity-correct answer.
Every model of this module was checked that way against the installed reference.

**The override rule.** This module already had its configuration as a C++ setup struct, and
existing scenarios and tests fill it programmatically. Declaring an attribute must not break
them, so the seam between the two obeys one rule: *an attribute whose current value differs from
the default its model declared wins over the setup struct; an attribute that is absent, or still
at its declared default, leaves the setup alone.* It is idempotent, it changes no run that does
not set an attribute, and a declared default is always the value **this port** falls back to --
never the reference's, where the two differ -- so a user who leaves a setting alone gets the
behaviour the module has always had. Where a reference default differs from the shipped one,
the attribute's own doc string says so.

Two of the six models declare attributes of their own in the reference, and both declare them
here: `ip_igmp_host` publishes `Robustness Variable` and `Unsolicited Report Interval` together
with the `IGMP Sim Efficiency` simulation attribute, and `ip_pim_sm` publishes `PIM-SM Sim
Efficiency`. `ip_igmp_rte_intf`, `ip_igmp_rte_grp` and `ip_custom_mrp` declare nothing, matching
their own model files; `ip_mcast_dispatch` is this port's own split of the reference's dispatch
module and has no counterpart.

`McastDispatch::init_enter` is where the interface is read, over the `McastSetup` a scenario
installed, before anything in it has been used.

## 11. Tests

`netlab_multicast_tests`, 173 cases:

| File | Covers |
|---|---|
| `test_formats.cpp` | the two packet formats, the body store, the datagram builders (acceptance 1–8, 20) |
| `test_registry.cpp` | the class-D test, the registration list and its asymmetric lookup (49, 50), the one address relation of the two elections, and that the shared RP configuration outlives the registry it came from |
| `test_igmp_attrs.cpp` | the attribute trees, the two magic values, the auto-calculate formulas |
| `test_mroute.cpp` | entry classification, the three lookups, insertion order, the oif rules, and that the table stays usable with thousands of (S,G) entries |
| `test_pim_nbr.cpp` | the neighbour list, the expiry sweep and the DR election (21–23), including the address pair that tells its relation apart from a numeric comparison |
| `test_rp.cpp` | the configuration readers, the selection rules, the hash (known answers, and that its reduction order cannot be observed), the memo cache |
| `test_igmp.cpp` | topology A in a live network (9–18, 47–50) |
| `test_pim.cpp` | topology B in a live network (19–44) |
| `test_pim_state.cpp` | every branch of the join/prune receiver, driven by a stub PIM neighbour |
| `test_acceptance.cpp` | the shared LAN (41), the custom hook (45, 46), determinism (51), the convergence indices (52) and a six-router chain against hand-computed trees (53) |

The fixture (`tests/mcastfix.hpp`) builds networks out of nodes, point-to-point links and a
repeater that stands in for a broadcast segment, plus an application model that joins, leaves,
sources multicast data and counts what it receives, and a stub PIM neighbour that sends
hand-built control messages into one interface of a target router.

None of the KP additions spec 25.3 lists turned out to be needed: the pooled allocators, the
string-keyed hash table, the dimensioned-statistic rename, the convergence service and the
network-wide data definitions are all replaced by ordinary C++ containers inside the module,
which is both simpler and easier to keep deterministic. What the module uses from the KP layer is
the already-implemented set: the process, interrupt, event, packet, ICI, statistic, distribution
and program families, plus the `oms_pr_` process registry.

## 12. Open items

1. **The OMS routing-convergence service does not exist in `results`.** The activity samples and a
   per-group duration at end of simulation are emitted locally (spec correction 29.8); the two
   network-wide series, and the proper "quiescent period" duration measure OSPF, RIP and BGP will
   want too, belong in `sim/modules/results`.
2. **No statistic rename.** The four per-interface multicast statistics are registered under their
   final name instead of being registered by base name and renamed, because the KP layer has no
   dimensioned-statistic handle (spec 25.3).
3. **Group-filter ACLs on RP rows are not applied.** A row that names an ACL instead of a group
   list is recorded with its name, never selected, and reported once in the consolidated
   configuration log. ACL evaluation is an `ip` module gap.
4. **No Assert, and no switch for one.** Spec 26.3d offers an optional RFC 2362 Assert behind a
   model option; only OPNET's behaviour (no Assert at all) is implemented.
5. **Subinterfaces.** The IGMP attribute tree reads `Subinterface Information` rows, but the
   interface table this module is given has no subinterface rows, so `link_fail` covers a single
   interface index rather than an interface and its logical children, and PIM's per-subinterface
   rows are never reached (spec unverified item 28.12). The custom hook's out-port minor port now
   travels with its datagram into the IP shared memory, as the reference puts it there, but no
   model acts on it while this is open.
6. **Acceptance test 41 is a white-box test.** The second forwarder's downstream oif is installed
   through the route-table API, because PIM-SM's own rules cannot produce two forwarders on one
   segment without making a router's incoming and outgoing interface the same, which loops the
   segment for ever (spec correction 29.2).
7. **Acceptance test 53 is a six-router chain**, not the spec's 50 routers and 200 receivers: the
   hand-computed expectation is per-router and per-interface, which is what gives the test its
   value, and the larger scenario would only add runtime.
8. **No background traffic.** `oms_bgutil_*` is not modelled, so the analytically modelled load the
   reference adds into the same four per-interface statistics is absent (spec 20.4).
9. **The two OT export tables are returned as data** (`PimSm::rp_mapping_table`,
   `PimSm::mroute_table`) rather than written to a report file; spec 25.5 wants them as
   `show ip mroute` and `show ip pim rp-mapping` in the `cli` module.
10. **Nothing has been compared against a run of the real simulator.** Every number in the tests
    comes from the spec and from reading the installation, as spec 28.8 says.
11. **`PimBodyStore` has one process-wide mutex, and sharding it is not worth doing yet.** Every
    `put`, `get` and `size` takes it, which a reviewer raised as serialising all PIM control
    traffic in a parallel run. Measured on a structural replica of the store (one mutex, a
    `std::map` keyed by handle, a `shared_ptr` per entry, the per-module eviction ring): 60 ns per
    put+get uncontended, ~1.1 us with 8 threads doing nothing else, and a ceiling of about 0.9 M
    put+get per second however many threads run. A scenario's control-message volume is nowhere
    near that: 50 routers with four interfaces each produce roughly 8 control messages per
    simulated second (a Hello per interface per 30 s, a Join/Prune per 60 s), so a two-hour run
    spends about 64 ms in total inside this lock. The Register path is the only per-data-packet
    user, and only while a first-hop DR is registering.
    The reviewer's proposed fix -- a per-module store held in `McastNode` and touched only by that
    module's partition thread -- cannot work: a handle names the SENDER's module, and a receiver
    on a shared segment that spans partitions reads a body its own thread did not write (which is
    exactly what acceptance 51 does with R1 and R2 on different partitions). Cross-partition reads
    are inherent, so the store has to be globally reachable and synchronised. What would help, if
    the volume ever rose by some four orders of magnitude, is sharding the mutex by module objid,
    which the handle layout `(module << 32) | counter` already supports.
12. **A failed node's IGMP timers re-arm rather than being cancelled.** See spec 29.11: the
    reference kernel disables the module, so the interrupt is never delivered and the reference
    model has no failure code of its own to compare against. PIM-SM cancels and restarts, the
    three IGMP models suppress and re-arm, so the two differ in which instants the first message
    after recovery lands on.
