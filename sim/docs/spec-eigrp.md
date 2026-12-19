# spec-eigrp — OPNET Modeler 14.5 EIGRP (`eigrp` / `eigrp_as`) and the IGRP metric it shares

Behaviour specification for a from-scratch NetLab `eigrp` module, written from a study of the real
OPNET 14.5 standard model library on this machine (`~/opnet_std/std/eigrp/`, `~/opnet_std/std/igrp/`,
`~/opnet_std/std/include/`) plus one data file read out of the live Windows installation.
Everything below is a paraphrase in our own words; no OPNET text, code, comment or model file is
reproduced. Identifier names (states, events, attributes, statistics, packet fields, constants) are
kept verbatim, because our implementation must expose the same names — that is a fact about the
interface we have to reproduce, not copied prose.

The reader is an engineer who will implement EIGRP in C++23 on the NetLab process/FSM engine
(`sim/docs/process.md`) without ever looking at OPNET.

## Source tags

Every claim carries a tag naming the file it came from and is marked **VERIFIED** (I read it in that
file and say what I saw) or **UNVERIFIED** (inference, Cisco/RFC knowledge, or something the files do
not show). Unmarked rows of a table inherit the marking stated for the table.

| tag | file (under `~/opnet_std/std/` unless stated) | how read |
|---|---|---|
| `[eigrp.h]` | `include/eigrp.h` (737 lines) | read in full |
| `[as.h]` | `include/eigrp_as.h` (62) | read in full |
| `[met.h]` | `include/eigrp_metric_support.h` (71) | read in full |
| `[msg.h]` | `include/eigrp_msg_support.h` (67) | read in full |
| `[tbl.h]` `[sum.h]` `[red.h]` `[sup.h]` `[lst.h]` `[ot.h]` | `include/eigrp_table_support.h`, `eigrp_summary_support.h`, `eigrp_redist_support.h`, `eigrp_support.h`, `eigrp_list_support.h`, `eigrp_ot_support.h` | read in full |
| `[root.c]` | `eigrp/eigrp.pr.c` (2731) — root process, generated C | FSM block read in full; function block read selectively |
| `[as.c]` | `eigrp/eigrp_as.pr.c` (7673) — per-AS child, generated C | FSM block in full; every DUAL / message / failure function read |
| `[met.c]` | `eigrp/eigrp_metric_support.ex.c` (440) | read in full |
| `[msg.c]` | `eigrp/eigrp_msg_support.ex.c` (379) | read in full |
| `[red.c]` | `eigrp/eigrp_redist_support.ex.c` (127) | read in full |
| `[sum.c]` | `eigrp/eigrp_summary_support.ex.c` (1005) | auto-summary and advertise paths read |
| `[tbl.c]` | `eigrp/eigrp_table_support.ex.c` (1918) | both sort procedures read in full; the rest as cited |
| `[sup.c]` | `eigrp/eigrp_support.ex.c` (417) | `eigrp_support_more_neighbors_exist` read in full; the rest as cited |
| `[log.c]` | `eigrp/eigrp_notif_log_support.ex.c` (1033) | log handles plus every log writer read |
| `[pk]` | `eigrp/eigrp_message.pk.m`, `igrp/igrp_message.pk.m` | binary; decoded with `strings`/`xxd` |
| `[attr]` | `eigrp/eigrp.pr.m` (274 829 bytes, binary, XML-imported) | attribute interface decoded with `strings -t d` + `xxd`; IEEE-754 big-endian doubles decoded by hand |
| `[gdf]` | `C:\Program Files\OPNET\14.5.A\models\std\eigrp\eigrp_metric_compute_support.gdf` | read through `winrun 'type ...'` on the live install |
| `[igrp]` | `igrp/igrp_message.pk.m`, `igrp/igrp_timer.ic.m`, `igrp/igrp.pr.c` | read as cited |
| `inferred` | not in the files | marked UNVERIFIED everywhere it appears |

**Fact-check pass.** This document was afterwards checked claim by claim against the same files by a
second reader who did not write it. That pass re-read both FSM blocks, `eigrp_metric_support.ex.c`,
`eigrp_msg_support.ex.c`, `eigrp_redist_support.ex.c`, `eigrp_support.ex.c`, both sort procedures and
the binary search in `eigrp_table_support.ex.c`, the log-init and log-writer block of
`eigrp_notif_log_support.ex.c`, every DUAL / message / failure function in `eigrp_as.pr.c` cited
below, the full attribute-string dump of `eigrp.pr.m`, both packet formats, both IP ICI formats, and
re-read the GDF file off the live Windows install. It corrected the places noted inline (most
substantially §9.4, §11.6/§12.2, §14.1, §16.1, §18.1–18.3 and acceptance test 21.35), added
deviations 19.28–19.31, and resolved two of §22's open items. Where it could not confirm something it
left or added an UNVERIFIED mark rather than a guess.

Four facts are worth stating before anything else, because they shape the whole port.

1. **EIGRP in OPNET 14.5 is two process models, not five.** `eigrp` is the root (one per `eigrp`
   processor module), `eigrp_as` is a dynamic child, one per configured autonomous system. There is
   no interface process and no neighbour process: interfaces and neighbours are plain C structures
   hanging off the AS parameters. **VERIFIED** `[root.c]` (`op_pro_create ("eigrp_as", …)` is the
   only `op_pro_create` in the suite), `[eigrp.h]` (`EigrpT_Interface_Info`, `EigrpT_Neighbor`).
2. **There is no RTP.** OPNET models no sequence numbers, no acknowledgements, no retransmissions
   and no working per-neighbour transmit queue. Updates, queries and replies are sent as **unicast
   IP datagrams, one per neighbour**; only Hello is multicast. The model's own code says so where it
   works around the absence (see §6). **VERIFIED** `[as.c]` `eigrp_message_send` (always
   `mcast = OPC_FALSE`), `eigrp_as_hello_send` (`mcast = OPC_TRUE`), `eigrp_as_update_process`.
3. **There is no stuck-in-active timer.** `Active Time` is a configurable attribute whose own help
   text says it does not affect simulation behaviour. A destination leaves the active state only when
   the last awaited reply arrives, or when the neighbour it is waiting for is declared down
   (hold-timer expiry / link failure / node failure). **VERIFIED** `[attr]` (`Active Time`, unit
   `Minutes`, default `Disabled`, marked as not affecting simulation behaviour), `[as.c]`
   (`eigrp_stuck_in_active_check` is called from `eigrp_down_neighbor_process_many` only).
4. **The topology table holds only feasible routes.** OPNET applies the feasibility condition on
   arrival and again when the feasible distance drops, and *deletes* infeasible routes instead of
   keeping them. "Does a feasible successor exist?" therefore degenerates to "is `route_count > 1`".
   **VERIFIED** `[as.c]` `eigrp_new_route_from_tlv_add`, `eigrp_feasibility_check`,
   `eigrp_down_route_process`.

Table of contents

1. Model hierarchy: what runs where
2. Constants, enumerations and architectural values
3. `eigrp` — root process state table
4. `eigrp_as` — per-AS process state table and event dispatch
5. Data model: interface table, topology table, route table
6. Neighbour discovery, hello/hold timers, and what OPNET does instead of RTP
7. The composite metric: K1..K5, scaling, the delay/bandwidth tables
8. DUAL as OPNET implements it
9. Queries, replies, the active/passive machine and SIA resolution
10. Variance, successors and unequal-cost load balancing
11. Split horizon, summarisation and the automatic class boundary
12. Redistribution and the external route fields
13. Failure and recovery
14. Packet formats, field by field
15. ICIs
16. Attributes and defaults
17. Statistics
18. Log messages, traces and ODB
19. Deliberate simplifications versus Cisco EIGRP / RFC 7868
20. How this plugs into the existing NetLab modules; missing `op_*` KPs
21. Acceptance tests
22. What I could not verify, and why

---

## 1. Model hierarchy: what runs where

| level | process model | multiplicity | what it owns |
|---|---|---|---|
| 0 | `eigrp` | exactly one per node, root process of the `eigrp` processor module | `EigrpT_Module_Sv` module memory, the process-registry record, the node-level and global statistics, IP discovery, the whole `EIGRP Parameters` attribute tree, the array of `EigrpT_AS_Params`, the simulation-efficiency stop timer, failure/recovery demultiplexing, and forwarding every received packet to the right child |
| 1 | `eigrp_as` | one dynamic child per address-family row of `EIGRP Parameters.Process Parameters` (one per AS / VRF) | one `EigrpT_AS_Params`: router id, K1..K5, variance, admin distances, the EIGRP interface table, the topology table, the route table, offset lists, redistribution, hello/hold timers, and all of DUAL |

**VERIFIED** `[root.c]`, `[as.c]`, `[eigrp.h]`.

Neither interfaces nor neighbours are processes:

- `EigrpT_Interface_Info_Table` is a dynamic array of `EigrpT_Interface_Info*` indexed by the **IP
  interface index** (the same index IP uses), so the EIGRP interface table and the IP interface table
  are index-parallel. **VERIFIED** `[eigrp.h]`, `[root.c]` `eigrp_interface_info_table_create`.
- `EigrpT_Interface_Info.neighbors_lptr` is a plain list of `EigrpT_Neighbor`, appended at the tail
  in discovery order. **VERIFIED** `[eigrp.h]`, `[as.c]` `eigrp_neighbor_add`.

### 1.1 Parent → child invocation

The root never passes events to the child through interrupt codes. It fills one static
`EigrpT_Event` and calls `op_pro_invoke`.

`EigrpT_Event` **VERIFIED** `[eigrp.h]`:

| field | type | meaning |
|---|---|---|
| `pkt_ptr` | `Packet*` | the received EIGRP packet, or nil for a failure/recovery event |
| `ici_ptr` | `Ici*` | the `ip_encap_ind_v4` ICI that came with the packet, or nil |
| `ev_type` | `EigrpT_Event_Type` | which of the six event kinds this is |
| `intf_index` | `int` | for a link failure/recovery, the interface index the root already resolved, so the child need not search again |

`EigrpT_Event_Type` **VERIFIED** `[eigrp.h]`, in declaration order (the numeric values matter because
the child switches on them): `EigrpC_Event_Msg_Rcvd` = 0, `EigrpC_Event_Node_Fail` = 1,
`EigrpC_Event_Node_Rec` = 2, `EigrpC_Event_Link_Fail` = 3, `EigrpC_Event_Link_Rec` = 4,
`EigrpC_Event_Redistr` = 5. `EigrpC_Event_Redistr` is declared but the root never sets it;
redistribution reaches the child as a direct process interrupt instead (§12). **VERIFIED**
`[root.c]`: no assignment of that value exists.

The child distinguishes the two invocation modes with `op_pro_invoker`:
`OPC_PROINV_INDIRECT` means "the parent invoked me, read `op_pro_argmem_access()`";
`OPC_PROINV_DIRECT` means "this is my own self interrupt or a process interrupt, read
`op_intrpt_type()` / `op_intrpt_code()`". **VERIFIED** `[as.c]` WAIT and INIT exit executives.

### 1.2 Child self-interrupt code space

The child owns one flat integer code space, sized by the number of interfaces
`N = eigrp_interface_table->num_interfaces`:

| code range | meaning |
|---|---|
| `EIGRPC_START` = −98 | start of all EIGRP activity for this AS |
| `EIGRPC_SHUTDOWN` = −99 | simulation-efficiency stop time reached (delivered to the **root**, not the child) |
| `0 … N−1` | hello timer for interface *i* fired |
| `N … 2N−1` | hold timer of some neighbour reached through interface *i* − `N` fired |

`EIGRPC_HOLD_TIMER_OFFSET` is literally `N`. **VERIFIED** `[eigrp.h]` for the two negative codes,
`[as.c]` for `EIGRPC_HOLD_TIMER_OFFSET`, `HELLO_CODE`, `HOLD_TIMER_CODE`.

The port's two optional timers need codes of their own, above anything the reference uses:
`100000 + slot` for a stuck-in-active timer (19.10) and `1 000 000 000 + 256 x interface +
neighbour` for an RTP retransmission (19.22). The SIA code's `slot` is the lowest free slot of the
*live* SIA timers, not the destination's id: ids count every destination ever created and are never
reused, so a code derived from one would eventually leave the SIA range and be dispatched as an RTP
retransmission, which drops it and leaves the destination stuck in active for good. The slot is
returned when the timer is disarmed, when it fires, and when its destination is deleted.

Consequence an implementer must copy: **the hold timer code identifies the interface, not the
neighbour.** When a hold-timer interrupt arrives, the child walks the whole neighbour list of that
interface and treats as failed every neighbour whose `Evhandle` is no longer pending, plus every
neighbour whose handle is scheduled for exactly the current time (it cancels those). **VERIFIED**
`[as.c]` `eigrp_as_neighbor_down_process`.

---

## 2. Constants, enumerations and architectural values

| name | value | meaning | source |
|---|---|---|---|
| `EIGRPC_START` | −98 | self-interrupt code, AS start | `[eigrp.h]` |
| `EIGRPC_SHUTDOWN` | −99 | self-interrupt code, stop time | `[eigrp.h]` |
| `EIGRPC_START_TIME_JITTER` | 1e−5 s | upper bound of the uniform jitter added to `Start Time` | `[eigrp.h]` |
| `EIGRP_PASSIVE_IFACE` | −1 | sentinel stored in `hello_period` to mark a passive interface | `[eigrp.h]` |
| `CONNECTION_CLASS_1` | 1 | `connection_class` the ICI carries for EIGRP control traffic (data uses 0) | `[eigrp.h]` |
| `EIGRPC_INFINITE_METRIC` | 0xFFFFFFFF = 4 294 967 295 | unreachable | `[met.h]` |
| `EIGRPC_METRIC_COEFFICIENT` | 256 | the EIGRP-over-IGRP scaling factor | `[met.h]` |
| `EIGRPC_BW_NORMALIZATION_FACTOR_KBPS` | 1.0e7 | numerator of the inverse-bandwidth term, with bandwidth in kbit/s | `[met.h]` |
| `EIGRPC_LOOPBACK_IFACE_DELAY` | 500 (units of 10 µs ⇒ 5 ms) | delay assumed for a loopback interface | `[met.h]` |
| `EIGRPC_LOOPBACK_IFACE_BANDWIDTH` | 8 000 000 | divisor used for a loopback's inverse bandwidth, giving 1.25 before flooring | `[met.h]` |
| `EIGRPC_CONNECTED_NETWORK_METRIC_UPDATE` | `OPC_FALSE` | compile-time switch; dynamic re-costing of a connected network is **not implemented** | `[met.h]`, `[met.c]` |
| `EIGRPC_MAX_DELAY` | 16 700 000 (= 167 s in units of 10 µs) | documented ceiling on delay | `[eigrp.h]` |
| `EIGRPC_MAX_LOAD` | 255 | | `[eigrp.h]` |
| `EIGRPC_MAX_RELIABILITY` | 255 | | `[eigrp.h]` |
| `EIGRPC_MAX_MTU` | 8192 | | `[eigrp.h]` |
| `EIGRPC_PACKET_HEADER_SIZE` | 160 bits | EIGRP common header | `[as.h]` `[msg.h]` |
| `EIGRPC_PARAMETERS_TLV_SIZE` | 96 bits | the one TLV a Hello carries | `[as.h]` `[msg.h]` |
| `EIGRPC_INTERNAL_ROUTE_TLV_SIZE` | 224 bits | every route TLV, internal or external | `[as.h]` `[msg.h]` |
| `EIGRPC_MAX_IP_HEADER_SIZE` | 32 bytes | reserved for the IP header when sizing a message against the interface MTU | `[as.h]` `[msg.h]` |
| `EIGRPC_TYPE_PARAMETERS` | 0x0001 | TLV type | `[as.h]` `[msg.h]` |
| `EIGRPC_TYPE_IP_INTERNAL_ROUTE` | 0x0102 | TLV type (used for external routes too — §12) | `[as.h]` `[msg.h]` |
| `EIGRPC_OPCODE_INVALID` | −1 | internal sentinel, never on the wire | `[msg.h]` |
| `EIGRPC_OPCODE_UPDATE` | 1 | | `[msg.h]` |
| `EIGRPC_OPCODE_QUERY` | 3 | | `[msg.h]` |
| `EIGRPC_OPCODE_REPLY` | 4 | | `[msg.h]` |
| `EIGRPC_OPCODE_HELLO` | 5 | | `[msg.h]` |
| `EIGRPC_OPCODE_IPXSAP` | 6 | defined, never produced or consumed | `[msg.h]` |
| `EIGRPC_INSTRM` / `EIGRPC_OUTSTRM` | 0 / 0 | the only stream to and from IP | `[msg.h]` |
| `EIGRPC_SUMMARY_ADMIN_WEIGHT` | 5 | administrative distance given to a summary route | `[sum.h]` |
| `EIGRPC_INVALID_INTF_INDEX` | −1 | "exclude no interface" when sending to all neighbours | `[as.c]` |
| `EIGRP_INVALID_AS` | −1 | packet arrived for an AS this node does not run | `[root.c]` |
| `EIGRPC_AS_ID_SAME_AS_PROCESS_ID` | −1 | sentinel in the `Autonomous System` attribute | `[root.c]` |
| `EIGRPC_INDEX_INVALID` | −2 | | `[eigrp.h]` |
| multicast group | `224.0.0.10` | the all-EIGRP-routers address, created once per simulation | `[root.c]` |
| higher-layer protocol | `IpC_Protocol_Eigrp`, registered under the label `"eigrp"` | how IP demultiplexes to this module | `[root.c]` |

**VERIFIED**, all rows, in the files named.

Enumerations **VERIFIED** `[eigrp.h]`:

- `EigrpT_Sim_Eff_Mode`: `EigrpC_Sim_Eff_Disabled` = 0, `EigrpC_Sim_Eff_Enabled` = 1.
- `EigrpT_Traffic_Share`: `EigrpC_Traffic_Share_Minimum` = 0, `EigrpC_Traffic_Share_Balanced` = 1.
- `EigrpT_Metric_Offset_Dir`: `EigrpC_Metric_Offset_In` = 0, `EigrpC_Metric_Offset_Out` = 1.
- `EigrpT_Summary`: `EigrpC_Summary_None` = 0, `EigrpC_Summary_Manual_Addr` = 1,
  `EigrpC_Summary_Auto_Addr` = 2, `EigrpC_Summarized_Addr` = 3.
- `EigrpT_Dest_Type`: `EigrpC_Dest_Type_Explicit` = 0, `EigrpC_Dest_Type_Summary` = 1,
  `EigrpC_Dest_Type_Any` = 2.
- `EigrpT_Ext_Protocol_ID`: `IGRP` = 1, `EIGRP` = 2, `Static_Route` = 3, `RIP` = 4, `Hello` = 5,
  `Ospf` = 6, `IS_IS` = 7, `EGP` = 8, `BGP` = 9, `Conn_Link` = 11 (10 is skipped),
  `UNDEF` = `OPC_INT_UNDEF`.

Two derived predicates the model keeps as macros, worth reproducing by name **VERIFIED** `[eigrp.h]`:
`eigrp_dest_is_explicit` is true for `Summary_None` **or** `Summarized_Addr`;
`eigrp_dest_is_manual_summary` / `eigrp_dest_is_auto_summary` test the single matching value.

---

## 3. `eigrp` — root process state table

Four states, all unforced (red); the root blocks after every state's enter executives.
**VERIFIED** `[root.c]` FSM block, read in full.

| # | state | kind | enter executives | exit executives |
|---|---|---|---|---|
| 0 | `INIT` | unforced, initial | `eigrp_sv_init_start()`; then **disable** `OPC_INTRPT_FAIL` and `OPC_INTRPT_RECOVER` | read `op_intrpt_type()`/`op_intrpt_code()`; on a stream interrupt, pull the packet off stream 0 and free it together with the ICI (`eigrp_msg_destroy`) |
| 1 | `WAIT` | unforced | — | read type and code |
| 2 | `SHUTDOWN` | unforced | — (all EIGRP activity has ended for the rest of the run) | if a stream interrupt arrives, destroy the packet |
| 3 | `IMPORT` | unforced | disable fail and recover interrupts | — |

Transition table **VERIFIED** `[root.c]` (condition order is the evaluation order; first true wins):

| from | condition macro | condition, in full | action | to |
|---|---|---|---|---|
| `INIT` | `IMPORT_TABLE` | remote interrupt **and** the simulation attribute `IP Routing Table Export/Import` is *Import* **and** code = `IP_IMPORT_TABLE` | — | `IMPORT` |
| `INIT` | `IP_NOTIF` | remote interrupt **and** import mode is not *Import* **and** code = 0 | `eigrp_ip_notif_process()` | `WAIT` |
| `INIT` | default | anything else | — | `INIT` |
| `WAIT` | `SHUTDOWN` | self interrupt **and** code = `EIGRPC_SHUTDOWN` | `eigrp_intrpt_disable()` | `SHUTDOWN` |
| `WAIT` | `PKT_RCVD` | stream interrupt | `eigrp_pkt_to_as_process_forward()` | `WAIT` |
| `WAIT` | `FAIL_REC` | `OPC_INTRPT_FAIL` or `OPC_INTRPT_RECOVER` | `eigrp_fail_rec_intrpt_process(type)` | `WAIT` |
| `SHUTDOWN` | single unconditional edge | — | — | `SHUTDOWN` |
| `IMPORT` | single unconditional edge | — | — | `IMPORT` |

`WAIT` has **no default transition**: an interrupt matching none of the three conditions leaves the
process in `WAIT` with nothing executed. **VERIFIED** `[root.c]`.

The root's **module interrupt attributes** matter as much as its state table, because they decide
what the kernel delivers at all: `failure intrpts` and `recovery intrpts` are both **network wide**,
not "local only", so the root is told about *every* failing object of the network and then decides
from `op_intrpt_source()` whether the object is a duplex link of its own or its own node (§3.4);
anything else is ignored. `begsim intrpt` is enabled, `endsim intrpt` and `intrpt interval` are
disabled, the priority is 0 and super priority is off. The child's own `.pr.m` has both failure
settings **disabled**, which is inert: `eigrp_as` is a child process of the root's module, and only
a module's root process is given these interrupts. **VERIFIED** `[attr]` (the module attribute
block of `eigrp.pr.m` and of `eigrp_as.pr.m`), read while implementing.

The last two rows are emitted as `FSM_TRANSIT_FORCE` only because each is its state's *only* edge;
both states are still unforced and still block after their enter executives. Do not read the macro
name as "forced state". **VERIFIED** `[root.c]` (`FSM_STATE_ENTER_UNFORCED` for states 2 and 3).

### 3.1 `eigrp_sv_init_start` (INIT enter)

**VERIFIED** `[root.c]`, in order:

1. `module_objid = op_id_self()`, `own_node_objid = op_topo_parent(module_objid)`.
2. Register in the process registry with `oms_pr_process_register(node, module, prohandle, <process
   model name>)` and set the registry attribute `protocol` = `"eigrp"`.
3. `Ip_Higher_Layer_Protocol_Register("eigrp", IpC_Protocol_Eigrp)`.
4. Read the compound attribute `EIGRP Parameters`, descend to its first generic child.
5. First pass over `Process Parameters`: for each process row read `Process ID`; for each
   address-family row under it read `VRF Name` (the string `None` means no VRF) and, inside
   `Address Family Parameters`' first child, the `Start Time` **distribution string**, loaded with
   `oms_dist_load_from_string` and sampled once with `oms_dist_outcome`. A sampled start time ≤ 0 is
   replaced by **5 s** and logged. The maximum start time over all ASes is remembered.
6. Second pass: copy the temporary list into `as_params_array`, one entry per AS.
7. Read the simulation attribute `IP Routing Table Export/Import`.
8. Create the multicast address `224.0.0.10` once per simulation (guarded by a static flag).

### 3.2 `eigrp_ip_notif_process` → `eigrp_sv_init_complete` (INIT exit, IP_NOTIF)

**VERIFIED** `[root.c]`, in order:

1. `eigrp_ip_discover()`: `oms_pr_process_discover` for a process in this node with
   `protocol = "ip"` and `gateway node = "gateway"`. More than one match ends the simulation with an
   error and a log entry; zero matches sets `gateway_status = OPC_FALSE` (the node is a host and
   EIGRP does nothing); one match fetches the registry pointer attribute `module data` into
   `module_memory.ip_module_data_ptr`.
2. `eigrp_notification_log_init()` — creates the four log handles and registers the two packet
   structure print procedures, once per simulation under a static flag (§18.1); then, also once per
   simulation under a global flag, `eigrp_metric_component_table_create()` — reads and sorts the
   data-rate → delay table out of the GDF file (§7.5). Both happen in `eigrp_ip_notif_process`
   *before* it calls `eigrp_sv_init_complete`. Then `module_memory.debug_mode = op_sim_debug()`.
3. Register the node-level and global statistics (§17).
4. `oms_routing_convergence_register(OmsC_Protocol_EIGRP, node, …)` with the two statistic-name sets
   `{"EIGRP.Router Convergence Duration", "EIGRP.Router Convergence Activity"}` and
   `{"EIGRP.Network Convergence Duration", "EIGRP.Network Convergence Activity"}`.
5. For each AS, in array order: read `Autonomous System` (sentinel −1 means "same as the process
   id"); register the per-AS statistics; read `Router ID` (`Auto Assigned` takes IP's router id,
   otherwise the string is parsed as an IPv4 address); read `Variance`,
   `Administrative Weight (Internal)`, `Administrative Weight (External)`, `K1`…`K5` from
   `Metric Parameters`' first child, `Route Filters`, `Offset Lists`, `Auto Summary`.
6. **K1..K5 are reduced modulo 256** — the model states Cisco accepts 0…65535 but stores the values
   modulo 256, and reproduces that with `K = K − 256·floor(K/256)`. **VERIFIED** `[root.c]`.
7. If the node is a gateway: build the unique route-process ids
   `IP_CMN_RTE_TABLE_UNIQUE_ROUTE_PROTO_ID(IPC_DYN_RTE_EIGRP, as_id)` and the same with
   `IPC_DYN_RTE_EXT_EIGRP` for external routes; create the three tables; parse per-prefix
   administrative weights; read `Traffic Share`; store the convergence handle in the route table;
   `op_pro_create("eigrp_as", as_params_ptr)`; register the route table with IP;
   `Ip_Cmn_Rte_Table_Install_Routing_Proc(...)`; `eigrp_redist_init`; `eigrp_tables_conn_ntwrk_init`;
   `eigrp_passive_ifaces_read`; `eigrp_auto_summary_init_start`; sort the topology and route tables
   by destination; enable `OPC_INTRPT_RECOVER`; `op_pro_modmem_install(&module_memory)`;
   `op_pro_tag_set(child, "AS Number: <id>")`; and finally `op_pro_invoke(child, OPC_NIL)` — the
   child's *first* invocation carries no argument memory.
8. `eigrp_summary_init_complete` per AS, then `eigrp_rte_table_to_ot_export(nil, 0)`.
9. Unless in import mode: determine the simulation-efficiency mode once (§16.3), store the stop time
   in module memory and, if enabled, **force the stop time to at least `latest_start_time + 125` s**
   (logging the change), write the "EIGRP will be silent after …" log entry, and schedule
   `op_intrpt_schedule_self(stop_time, EIGRPC_SHUTDOWN)`.
10. Enable `OPC_INTRPT_FAIL` and `OPC_INTRPT_RECOVER`.

### 3.3 `eigrp_pkt_to_as_process_forward` (WAIT, PKT_RCVD)

**VERIFIED** `[root.c]`:

```
pkt  = op_pk_get(0)
ici  = op_intrpt_ici()
as   = pkt["AS"]
if num_as > 1:  as_index = index of the AS row whose as_id == as, else EIGRP_INVALID_AS
else:           as_index = 0 if as == my_as_id else EIGRP_INVALID_AS

# node-level and global receive statistics are written for EVERY EIGRP packet,
# including one that is about to be discarded
write EIGRP.Traffic Received (bits/sec)        = total_size, then 0
write EIGRP.Traffic Received (packets/sec)     = 1,          then 0
write global EIGRP.Traffic Received (bits/sec) = total_size, then 0

if as_index == EIGRP_INVALID_AS:
    destroy packet; read ICI's interface_received; destroy ICI
    resolve the interface name; write the "packet from an unsupported AS" log; return

event_info = { pkt, ici, EigrpC_Event_Msg_Rcvd, - }
op_pro_invoke(child[as_index], &event_info)
```

### 3.4 `eigrp_fail_rec_intrpt_process` (WAIT, FAIL_REC)

**VERIFIED** `[root.c]`:

```
obj = op_intrpt_source()
if op_id_to_type(obj) == OPC_OBJTYPE_LKDUP:        # a duplex link
    for each AS:
        scan the AS's interface table for an entry whose conn_link_objid == obj;
        the scan skips the sub-interfaces of each interface it passes
        (i += ip_rte_num_subinterfaces_get(ip interface i))
        if found: event = { nil, nil, Link_Fail | Link_Rec, i }; op_pro_invoke(child)
elif obj == own_node_objid:
    event = { nil, nil, Node_Fail | Node_Rec, - }
    for each AS: op_pro_invoke(child)
else:
    ignore
```

Two details to copy: the `found` flag is **not** reset between ASes, so once one AS matches, every
later AS is invoked too — carrying whatever value `i` holds when *that* AS's own scan ends. For a
later AS that also has an interface on the link, `i` is that AS's correct index, because the scan
breaks on the match. For one that does not, the scan runs to completion and `event_info.intf_index`
is `num_interfaces` or more, i.e. **out of range** (an oddity, not a feature — test for it);
and a link event is delivered with the interface index already resolved, so the child never
re-searches. **VERIFIED** `[root.c]`.

`conn_link_objid` is the filter that decides whether a child sees a link event at all. It is
initialised to the invalid objid for every interface and is assigned **only** inside the
"EIGRP is enabled on this interface and this AS has a row for it" branch of §3.2 step 7 -- the same
branch that creates the interface's connected destination. So an interface that carries no EIGRP
routing-protocol bit, or whose `AS(es)` row names other ASes, can never match the failed link and
its AS's child is never invoked. **VERIFIED** `[root.c]` (the single assignment to
`conn_link_objid` and the `OPC_OBJTYPE_INVALID` initialisation).

*Port:* our root has no link objects to match -- a link event reaches us as an IP observer code
with the interface index already in it (§20.3) -- so the same filter is applied in the child, at
the top of `down_link_process`, by testing `eigrp_used` for the named interface. Without it the
missing connected destination below is reported as a fatal internal error, which ends the whole
simulation; the recovery twin (§13.4) has always had the test.

### 3.5 `eigrp_intrpt_disable` (WAIT → SHUTDOWN)

Disables only `OPC_INTRPT_FAIL` and `OPC_INTRPT_RECOVER`. Stream interrupts stay enabled **on
purpose**, so packets still in flight are received and destroyed rather than held by the kernel and
leaked. Process interrupts are not disabled because nothing is ever scheduled past the stop time.
**VERIFIED** `[root.c]`.

---

## 4. `eigrp_as` — per-AS process state table and event dispatch

Two states, both unforced; `INIT` is initial. **VERIFIED** `[as.c]` FSM block, read in full.

| # | state | enter executives |
|---|---|---|
| 1 | `INIT` | once (`perform_init`): `module_memory_ptr = op_pro_modmem_access()`; `my_as_params_ptr = op_pro_parmem_access()`; create the ICI `ip_encap_req_v4` and set `connection_class` = `CONNECTION_CLASS_1` on it; cache whether `EIGRP AS.Routing Table Size` is being collected; `op_intrpt_schedule_self(now + start_time + op_dist_uniform(EIGRPC_START_TIME_JITTER), EIGRPC_START)` |
| 0 | `WAIT` | — |

`INIT` exit executives: read type and code, clear `perform_init`, call `op_pro_invoker`; if the
invocation is indirect and carries a packet, destroy the packet and its ICI — anything arriving
before this AS starts is dropped. **VERIFIED** `[as.c]`.

`INIT` transitions **VERIFIED** `[as.c]`:

| condition | condition, in full | action | to |
|---|---|---|---|
| `EIGRP_START` | (direct invocation **and** self interrupt **and** code = `EIGRPC_START`) **or** (`OPC_INTRPT_RECOVER` **and** `op_sim_time() > start_time`) | `eigrp_as_first_hello_send()` | `WAIT` |
| `PKT_RCVD` | indirect invocation **and** type ≠ `OPC_INTRPT_RECOVER` | — | `INIT` |
| `EXT_ROUTE` | direct **and** `OPC_INTRPT_PROCESS` **and** code = `IPC_EXT_RTE_REMOTE_INTRPT_CODE` | `eigrp_as_redistribute()` | `INIT` |

There is no default transition out of `INIT`. **VERIFIED** `[as.c]`.

### 4.1 `WAIT` exit executives — the common receive path

Run before every transition test, so this is the model's real dispatcher. **VERIFIED** `[as.c]`:

```
debug_mode = op_sim_debug()
op_pro_invoker(my process handle, &inv_mode)
current_time = op_sim_time()

if inv_mode == OPC_PROINV_INDIRECT:
    ev   = op_pro_argmem_access()
    pkt  = ev->pkt_ptr
    ici  = ev->ici_ptr
    if pkt != nil:
        opcode             = pkt["Opcode"]
        src_addr           = ici["src_addr"]
        received_intf_addr = ici["interface_received"]
        (intf_info, intf_index) = the interface whose address == received_intf_addr

        if intf_info == nil:
            write the "interface/AS mismatch" log; opcode = INVALID; destroy packet
        elif intf_info->eigrp_used == false:
            opcode = INVALID; destroy packet                    # no log
        else:
            write EIGRP AS.Traffic Received (bits/sec)    = total_size, then 0
            write EIGRP AS.Traffic Received (packets/sec) = 1,          then 0
            neighbour = neighbour of intf_index whose address == src_addr

            if opcode != HELLO:
                if neighbour != nil: refresh that neighbour's hold timer
                else:                write the "message from an unknown neighbour" log
                                     # processing continues, but UPDATE/QUERY/REPLY all
                                     # require neighbour != nil in their transition
                                     # conditions, so the message dies on the default edge

            metric = eigrp_intf_metric_update(ici, intf_index)  # recompute this interface's metric
            eigrp_metric_connected_network_update(...)          # no-op in this release

            if opcode in {UPDATE, QUERY, REPLY}:
                tlv_lptr = pkt["Route TLVs"]      # takes ownership of the list
                op_pk_destroy(pkt)                # Hello is destroyed later, in its handler
                if the eigrp_msg trace is active: print the message contents
            destroy the ICI
else:
    intrpt_type = op_intrpt_type(); intrpt_code = op_intrpt_code()
```

Three things to copy exactly:

- the AS receive statistics are written **only** for a packet that passes both interface checks,
  while the root's node-level receive statistics were already written for every packet — so the node
  and AS counters legitimately disagree when a packet arrives on a non-EIGRP interface;
- the hold timer is refreshed **before** the message is parsed, for every opcode except Hello,
  because a Hello may carry a new hold time and is handled in its own function;
- the interface metric is recomputed on **every** received EIGRP packet (the model's own comment
  calls this a lazy method). The returned value is then discarded, because
  `eigrp_metric_connected_network_update` does nothing while
  `EIGRPC_CONNECTED_NETWORK_METRIC_UPDATE` is false — but the side effect on the file-scope
  `curr_metric_elements` (delay, inverse bandwidth, load, reliability and MTU of the receiving
  interface) is what every later metric computation in this invocation reads. **VERIFIED** `[as.c]`,
  `[met.c]`.

A fourth thing to *not* copy: `op_ici_destroy(intrpt_ici_ptr)` sits in the success branch only. On
both error paths (`received_intf_info_ptr == nil` and `eigrp_used == false`) the child calls
`eigrp_destroy_pkt`, which destroys the packet and, for an Update/Query/Reply, a copy of its TLV
list — but **never the ICI**. The `ip_encap_ind_v4` ICI that came with the packet is leaked.
**VERIFIED** `[as.c]`, `[msg.c]` (`eigrp_destroy_pkt` touches only the packet). Deviation 19.14.

### 4.2 `WAIT` transition table

All eleven transitions return to `WAIT`. Condition order is the evaluation order; first true wins.
**VERIFIED** `[as.c]`.

| # | condition | condition, in full | action |
|---|---|---|---|
| 0 | `EXT_ROUTE` | direct **and** `OPC_INTRPT_PROCESS` **and** code = `IPC_EXT_RTE_REMOTE_INTRPT_CODE` | `eigrp_as_redistribute()` |
| 1 | `NODE_FAIL` | indirect **and** `ev_type` = `Node_Fail` | `eigrp_as_down_node_process()` |
| 2 | `NODE_REC` | indirect **and** `ev_type` = `Node_Rec` | `eigrp_as_node_recover()` |
| 3 | `LINK_FAIL_REC` | indirect **and** `ev_type` ∈ {`Link_Fail`, `Link_Rec`} | `eigrp_as_link_fail_rec(ev_type, ev->intf_index)` |
| 4 | `REPLY_RECEIVED` | indirect **and** `Msg_Rcvd` **and** opcode = 4 **and** neighbour ≠ nil | `eigrp_as_reply_process(tlvs, intf_index, intf_info)` |
| 5 | `QUERY_RECEIVED` | indirect **and** `Msg_Rcvd` **and** opcode = 3 **and** neighbour ≠ nil | `eigrp_as_query_process(tlvs, intf_index, intf_info, src_addr, neighbour)` |
| 6 | `HELLO_RECEIVED` | indirect **and** `Msg_Rcvd` **and** opcode = 5 (**no** neighbour test) | `eigrp_as_hello_process(src_addr, intf_index, intf_info, neighbour, pkt)` |
| 7 | `SEND_HELLO` | direct **and** self interrupt **and** 0 ≤ code < N | `eigrp_as_hello_send(code, true)` |
| 8 | `HOLD_TIMEOUT` | direct **and** self interrupt **and** N ≤ code < 2N | `eigrp_as_neighbor_down_process(code, now)` |
| 9 | `UPDATE_RECEIVED` | indirect **and** `Msg_Rcvd` **and** opcode = 1 **and** neighbour ≠ nil | `eigrp_as_update_process(tlvs, intf_index, intf_info, neighbour)` |
| 10 | default | — | — |

A received UPDATE/QUERY/REPLY whose source is not a known neighbour falls to the default transition
with the TLV list already extracted from the destroyed packet: **the list and its TLVs leak** in
OPNET. Our implementation must free them; that is deviation 19.14.

---

## 5. Data model: interface table, topology table, route table

### 5.1 `EigrpT_Interface_Info` — one per IP interface index

**VERIFIED** `[eigrp.h]`:

| field | type | meaning |
|---|---|---|
| `eigrp_used` | `Boolean` | this interface runs EIGRP for this AS |
| `split_hor_flag` | `Boolean` | split horizon enabled on this interface |
| `mtu` | `int` | interface MTU in bytes; bounds the TLV count per message |
| `conn_link_objid` | `Objid` | the duplex link attached, used to match failure/recovery interrupts |
| `hello_period` | `double` | seconds; `EIGRP_PASSIVE_IFACE` (−1) marks a passive interface |
| `hold_time` | `double` | seconds this router asks its neighbours to wait for its next Hello |
| `delay` | `double` | interface delay in units of 10 µs |
| `intf_addr` | `IpT_Address` | the interface's own address; also the `next_hop` this router advertises |
| `intf_mask` | `IpT_Address` | subnet mask |
| `dest_net_addr` | `IpT_Address` | the connected network reached through it |
| `filter_ptr` | `IpT_Acl_Filter_Info*` | per-interface inbound and outbound route filters |
| `neighbors_lptr` | `List*` of `EigrpT_Neighbor` | discovered neighbours, tail-appended |
| `offset_table` | `EigrpT_Offset_Table*` | per-interface metric offset lists |

`EigrpT_Neighbor` **VERIFIED** `[eigrp.h]`: `address` (`IpT_Address`), `hold_time` (`double`, taken
from the neighbour's own Parameters TLV, **not** from local configuration), `hold_timer`
(`Evhandle`), `queue_plptr` (`List*`). `queue_plptr` is set to nil when a neighbour is created and
is never used again — it is the vestigial RTP transmit queue. **VERIFIED** `[as.c]`
`eigrp_neighbor_add`; `grep` finds no other reference.

### 5.2 Topology table

`EigrpT_Topology_Table` is `{ num_destinations, dest_lptr }` — a list of `EigrpT_Destination`,
kept **sorted by (destination address, mask)** so a binary search works. **VERIFIED** `[eigrp.h]`,
`[tbl.h]` (`eigrp_topology_table_binary_tree_search`, `eigrp_topology_table_sort_proc`).

`EigrpT_Destination` **VERIFIED** `[eigrp.h]`:

| field | type | meaning |
|---|---|---|
| `dest_net_mask` | `int` | prefix length, **not** a mask |
| `successor_count` | `int` | how many of the leading routes are successors (installed in the route table) |
| `route_count` | `int` | routes known to this destination |
| `query_count` | `int` | queries still unanswered while active |
| `summary_status` | `EigrpT_Summary` | none / manual summary / auto summary / summarised |
| `status` | `char` | `'P'` passive, `'A'` active |
| `fd` | `double` | feasible distance |
| `best_cost` | `double` | cost of the current best route; may differ from `fd` |
| `dest_net_addr` | `IpT_Address` | |
| `query_neighbor` | `IpT_Address` | address of the neighbour whose Query drove this destination active (so it knows whom to answer), or `IPC_ADDR_INVALID` |
| `route_lptr` | `List*` of `EigrpT_Route` | routes, **sorted by ascending `cost`** |

`EigrpT_Route` **VERIFIED** `[eigrp.h]`:

| field | type | meaning |
|---|---|---|
| `intf_index` | `int` | the interface this route was learned on |
| `hopcount` | `int` | hops to the destination |
| `connected` | `Boolean` | this node is directly attached to the destination network |
| `cost` | `double` | **this** router's composite metric over this route (the "computed distance") |
| `advertised_cost` | `double` | the successor's own cost (the "reported distance") |
| `delay` | `double` | accumulated delay, units of 10 µs |
| `bandwidth` | `double` | **inverse** bandwidth, `1e7 / kbit_per_s`, i.e. the minimum bandwidth is the maximum of this |
| `reliability` | `double` | minimum over the path, 0…255 |
| `load` | `double` | maximum over the path, 0…255 (256 means infinity) |
| `mtu` | `double` | minimum over the path |
| `successor_addr` | `IpT_Address` | next hop |
| `ext_data_ptr` | `EigrpT_External_Data*` | nil for an internal route; §12 |

The route list is **cost-ordered**, and the *first `successor_count` entries are the successors*.
Everything after them is a feasible successor. There is no separate structure for feasible
successors and no structure for infeasible routes at all. **VERIFIED** `[as.c]`
`eigrp_successors_update`, `eigrp_route_remove`, `eigrp_new_route_from_tlv_add`.

While a destination is **active** the list is re-purposed: element 0 is the stale route from the
moment DUAL started, and elements 1… are the replies received so far, themselves sorted by
ascending `cost`. **VERIFIED** `[as.c]` `eigrp_reply_process`, `eigrp_reply_from_tlv_update`,
`eigrp_dual_computation_complete`.

### 5.3 Route table

`EigrpT_Route_Table` **VERIFIED** `[eigrp.h]`: `admin`, `ext_admin`, `num_destinations`,
`traffic_share`, `routeproc_id`, `ext_routeproc_id`, `dest_lptr`, `convergence_handle`,
`ip_rte_table_ptr` (the IP common or VRF route table) and the per-prefix administrative-distance
array with its size.

`EigrpT_Route_Table_Destination` **VERIFIED** `[eigrp.h]`: `dest_net_mask` (prefix length),
`route_count`, `summary_status`, `dest_net_addr`, `route_lptr`, `out_ifaces_lptr` (only for a
summary or a summarised destination — the interface indices on which it may be advertised; nil
otherwise).

Critically, the route table's `dest_lptr` is kept **index-parallel to the topology table's
`dest_lptr`**: the model repeatedly does `op_prg_list_access(route_table->dest_lptr, topo_index)`
and treats a mismatch as a fatal internal error. Both lists are re-sorted with their own sort
procedures after any state that can insert a destination. **VERIFIED** `[as.c]`
(`eigrp_route_from_tlv_update`, `eigrp_dual_computation_complete` and others all index by
`topo_index` and call `eigrp_internal_error_write` on nil), `[as.c]` end of
`eigrp_as_query_process` (both lists sorted).

The route-table entries for a destination are the **same `EigrpT_Route` objects** as the first
`successor_count` entries of the topology entry, not copies. **VERIFIED** `[as.c]`
`eigrp_new_destination_from_tlv_add` (the one `route_ptr` is inserted into both lists).

Our port must not copy that aliasing: deviation 19.15 says to hold successors as indices into the
topology entry instead.

### 5.3.1 The exact sort order of both destination lists

`eigrp_topology_table_sort_proc` and `eigrp_route_table_sort_proc` are character-for-character the
same comparison on their respective structures. **VERIFIED** `[tbl.c]`, both read in full.

OPNET's convention for `op_prg_list_insert_sorted` / `op_prg_list_sort` is that a return of **+1**
means "this element belongs closer to the head". Decoding the comparison with that convention gives:

1. **ascending destination address** (a returns +1 when `a.addr < b.addr`);
2. within one address, **ascending prefix length** (a returns −1 when `a.mask > b.mask`);
3. within one (address, prefix length), by summary role: **auto summary first, then manual summary,
   then explicit** (`eigrp_dest_is_explicit` covers both `Summary_None` and `Summarized_Addr`, and
   the three same-category comparisons return 0, so ties are order-stable).

That third rule is what the rest of the model relies on: a summary's entry is always *above* every
entry it summarises, which is the invariant `eigrp_summary_init_complete` exploits to build the
component lists in one forward scan (§11.6). **VERIFIED** `[tbl.c]`, `[sum.c]`.

A port using an ordered container should therefore key on
`(address, prefix_length, summary_rank)` with `summary_rank` = 0 for auto summary, 1 for manual
summary, 2 for explicit.

That decoding is confirmed independently by `eigrp_topology_table_binary_tree_search`, which is a
plain binary search over the same list: it moves `low` up when the entry's address is *below* the
key and again when the entry's prefix length is *below* the key's, so the list is ascending in both;
and for `EigrpC_Dest_Type_Explicit` it moves `low` up once more when the entry it landed on turns out
to be a summary, i.e. it expects the explicit entry to sit *after* every summary sharing the same
(address, prefix length). **VERIFIED** `[tbl.c]`, read in full.

### 5.3.2 `eigrp_support_more_neighbors_exist`

The predicate that decides whether DUAL is worth starting. **VERIFIED** `[sup.c]`, read in full.

```
eigrp_support_more_neighbors_exist(as, module, intf_index, failed_neighbour_list) -> bool:
    num_sub = ip_rte_num_subinterfaces_get(ip interface[intf_index])
    for i in 0 .. num_interfaces-1:
        if failed_neighbour_list == nil and intf_index <= i <= intf_index + num_sub:
            continue                       # a link failed: ignore it and all its sub-interfaces
        n = len(interface_table[i]->neighbors_lptr)
        if i != intf_index and n != 0:                              return true
        if i == intf_index and len(failed_neighbour_list) != n:      return true
    return false
```

Two call shapes, both used **VERIFIED** `[as.c]`:

| caller | `failed_neighbour_list` | meaning |
|---|---|---|
| `eigrp_as_neighbor_down_process` | the sorted list of failed neighbour **positions** on that interface | "some neighbours on this interface died" |
| `eigrp_down_link_process` | `OPC_NIL` | "the whole interface, and all its sub-interfaces, are gone" |

### 5.4 Connected networks at initialisation

`eigrp_tables_conn_ntwrk_init` walks the IP interface table and, for each interface that runs EIGRP
for this AS, creates a topology destination and a route-table destination for the connected network
with one route whose `connected` flag is true, `successor_addr` the interface address,
`cost = fd = best_cost` equal to the interface metric (§7.4) and
**`advertised_cost = 0`, `hopcount = 0`** -- the model's own comment says a directly connected
network needs no next hop, so there is no distance to report. (An earlier revision of this section
claimed all four fields were equal; they are not.) That zero is also what keeps the connected route
out of `feasibility_check`'s reach once a cheaper learned route for the same prefix sorts above it.
Loopback interfaces
get `eigrp_used = false` and `delay = EIGRPC_LOOPBACK_IFACE_DELAY`. Secondary addresses of an
interface are handled as separate entries. **VERIFIED** `[root.c]` (`eigrp_tables_conn_ntwrk_init`,
`eigrp_intf_info_read`, `eigrp_addr_tables_add`), `[tbl.h]`, `[met.c]`.

---

## 6. Neighbour discovery, hello/hold timers, and what OPNET does instead of RTP

### 6.1 Starting up

`eigrp_as_first_hello_send` (the `INIT → WAIT` action) loops over the interface table in index order
and, for each interface with `eigrp_used == true` **and** `hello_period != EIGRP_PASSIVE_IFACE`,
calls `eigrp_as_hello_send(i, schedule_next = true)`. It then enables `OPC_INTRPT_FAIL` and
`OPC_INTRPT_RECOVER` on the child. **VERIFIED** `[as.c]`.

So the first Hello on every interface leaves at `start_time + U(0, 1e−5)`, all interfaces at the same
instant, and the periodic chain starts from there.

### 6.2 Sending a Hello

`eigrp_as_hello_send(intf_index, schedule_next)` **VERIFIED** `[as.c]`:

```
intf = interface_table[intf_index]
if intf->hello_period == EIGRP_PASSIVE_IFACE: return      # second, defensive check

pkt = eigrp_msg_hello_create(intf, as_id)
#   Opcode = 5, AS = as_id, "Parameters TLV" = { type 0x0001, length 96, value = intf->hold_time }
#   bulk size = EIGRPC_PARAMETERS_TLV_SIZE = 96 bits  ⇒ total size 160 + 96 = 256 bits = 32 bytes

if stop_time == +inf  or  (schedule_next and now + hello_period < stop_time):
    op_intrpt_schedule_self(now + hello_period, intf_index)

send pkt to 224.0.0.10, multicast_major_port = intf_index
```

Note the guard: with simulation efficiency enabled, the next Hello is **not** scheduled once it
would fall after the stop time, so the periodic chain simply stops. **VERIFIED** `[as.c]`.

A unicast Hello (`eigrp_unicast_hello_send`) is identical except it is addressed to one neighbour
with `out_intf_index` instead of `multicast_major_port`, and it never schedules anything.
**VERIFIED** `[as.c]`.

### 6.3 Receiving a Hello

`eigrp_as_hello_process` accepts the Hello only if all three hold **VERIFIED** `[as.c]`:

1. the receiving interface is not passive (`hello_period != EIGRP_PASSIVE_IFACE`);
2. the source address lies inside the receiving interface's configured address range
   (`ip_address_range_check` against `ip_rte_intf_addr_range_get`);
3. the source is not one of this node's own addresses (`ip_rte_is_local_address`).

Then, if the neighbour is already known, `eigrp_hello_process` refreshes it; otherwise
`eigrp_neighbor_add` creates it. Either way the Hello packet and the copied source address are
destroyed afterwards. **VERIFIED** `[as.c]`.

`eigrp_hello_process` (known neighbour) **VERIFIED** `[as.c]`:

```
neighbour->hold_time = Parameters TLV value        # the neighbour dictates its own hold time
if op_ev_valid(neighbour->hold_timer): op_ev_cancel(neighbour->hold_timer)
if stop_time == +inf  or  now + hold_time <= stop_time:
    neighbour->hold_timer = op_intrpt_schedule_self(now + hold_time,
                                                    EIGRPC_HOLD_TIMER_OFFSET + intf_index)
free the TLV
```

`eigrp_neighbor_add` (new neighbour) **VERIFIED** `[as.c]`, in order:

1. allocate the record; `address` = copy of the source; `hold_time` = the Parameters TLV value;
   `queue_plptr` = nil;
2. `hold_timer = op_intrpt_schedule_self(now + hold_time, EIGRPC_HOLD_TIMER_OFFSET + intf_index)`
   — note this one is **not** guarded against the stop time, unlike the refresh path;
3. append the neighbour at the tail of the interface's neighbour list;
4. free the TLV;
5. send a **unicast Hello back to that neighbour immediately** (so that a neighbour that just came up
   learns about us without waiting for our next periodic Hello);
6. send that neighbour a **full update**: `eigrp_message_send(neighbour, intf, intf_index, nil, nil,
   UPDATE, all_routes = true)`, i.e. every destination in our route table, filtered and split into
   MTU-sized messages;
7. `oms_routing_convergence_event_trigger(OmsC_Protocol_EIGRP, convergence_handle, now, nil)`.

There is no Init-flag handshake, no "pending" neighbour state and no adjacency state machine at all:
a neighbour exists from the first accepted Hello. **VERIFIED** `[as.c]`, `[eigrp.h]` (no state field
in `EigrpT_Neighbor`).

### 6.4 Hold timer expiry

See §4.1 for the code space. `eigrp_as_neighbor_down_process(code, now)` **VERIFIED** `[as.c]`:

```
intf_index = code - EIGRPC_HOLD_TIMER_OFFSET
intf       = interface_table[intf_index]
failed     = []                                   # sorted ascending by list position

for i, nbr in enumerate(intf->neighbors_lptr):
    if not op_ev_pending(nbr->hold_timer):        # this is the one that just fired
        failed.insert_sorted(i)
    elif op_ev_valid(nbr->hold_timer) and now == op_ev_time(nbr->hold_timer):
        op_ev_cancel(nbr->hold_timer)             # would fire at this very instant
        failed.insert_sorted(i)

if the eigrp / eigrp_all trace is active: print the failed-neighbour trace
neighbour_exists = eigrp_support_more_neighbors_exist(as, module, intf_index, failed)

for j from len(failed)-1 down to 0:               # descending, so earlier indices stay valid
    i   = failed[j]
    nbr = intf->neighbors_lptr[i]
    eigrp_down_neighbor_process_many(nbr, updated, dual_dests, replied, delete_dests,
                                     summary, neighbour_exists)
    eigrp_table_neighbor_remove(intf, i, trace_active)

if replied   is non-empty: eigrp_delayed_replies_send(replied)
eigrp_summary_update(summary, delete_dests)
eigrp_triggered_updates_and_queries_send(updated, dual_dests)
eigrp_dest_delete(topology_table, route_table, delete_dests)
if the route-table-size statistic is collected: write EIGRP AS.Routing Table Size
# the tables are NOT re-sorted: no destination was added
```

`eigrp_support_more_neighbors_exist` answers "after these failures, does this AS still have any
neighbour anywhere?" — it is what decides whether DUAL is worth starting at all. **VERIFIED**
`[sup.h]`, `[as.c]` (its single call site and the two branches of
`eigrp_down_route_process` that use the flag).

### 6.5 What replaces RTP

| Cisco EIGRP | OPNET 14.5 |
|---|---|
| Hello multicast to 224.0.0.10, unreliable | same (the only multicast) |
| Update/Query/Reply multicast where possible, with sequence number, ack and per-neighbour retransmission | one **unicast** datagram per neighbour, no sequence number, no ack, no retransmission |
| Sequence TLV + conditional receive for multicast flow control | absent |
| Ack packet (an Update with zero TLVs) | absent |
| retransmission timeout / 16 retries before resetting the adjacency | absent; a lost message is lost |
| Init flag on the first Update after adjacency | absent; the full table is simply unicast to the new neighbour |

**VERIFIED** `[as.c]` (`eigrp_message_send` is the only producer of Update/Query/Reply and always
passes `mcast = OPC_FALSE`; `eigrp_pk_send` only sets `multicast_major_port` when `mcast` is true),
`[pk]` (the header's `sequence` and `ack` fields exist only inside the opaque `header` field — see
§14, they are never read or written), `[msg.h]` (no ack opcode).

Because there is no reliability, the model has one explicit work-around, and an implementation must
copy it or diverge visibly: while a destination is **active**, an Update arriving from the *old
successor* (route 0 of the active list) would normally be ignored, since Cisco relies on the sender
retransmitting it after the reply. OPNET instead builds a route from that Update and inserts it into
the reply list in cost order **without** touching `query_count`, so the information survives until
DUAL completes. **VERIFIED** `[as.c]` `eigrp_as_update_process`, the active-destination branch.

---

## 7. The composite metric: K1..K5, scaling, the delay/bandwidth tables

### 7.1 `eigrp_metric_compute(delay, bandwidth, reliability, load, as)`

This is the one function that turns components into a metric. **VERIFIED** `[met.c]`, read in full.
`bandwidth` is the **inverse, normalised** bandwidth (§7.2), `delay` is in units of 10 µs,
`reliability` and `load` are 0…255 (`load == 256` is the infinity marker).

```
if delay, bandwidth, reliability and load are ALL IpC_Invalid_Metric:
    return IpC_Invalid_Metric

bandwidth = floor(bandwidth)                 # Cisco uses integer arithmetic

if load == 256:
    metric = EIGRPC_INFINITE_METRIC
elif K5 == 0:
    metric = K1*bandwidth + (K2*bandwidth)/(256 - load) + K3*delay
    if K2 == 0 and K3 == 0 and K4 == 0 and K5 == 0:
        return 1.0        # returns HERE, so K1 is NOT tested AND the x256 scaling and the
                          # clamp below are both skipped: the metric handed back is 1, not 256
elif reliability == 0:
    metric = EIGRPC_INFINITE_METRIC
else:
    metric = ( K1*bandwidth
             + (K2*bandwidth) / ((256 - load) + K3*delay) )
             * ( K5 / (reliability + K4) )

metric = floor(metric * EIGRPC_METRIC_COEFFICIENT)      # × 256
metric = min(metric, EIGRPC_INFINITE_METRIC)
return metric
```

Four facts about this code that an implementation must decide about explicitly:

- **The K5 ≠ 0 branch does not match the formula in the attribute help.** The help (and IGRP) say
  `[K1·BW + (K2·BW)/(256−load) + K3·delay] · [K5/(reliability+K4)]`; the code puts `K3·delay`
  **inside the denominator of the K2 term** instead, and drops it entirely when `K2 = 0`. With the
  default `K5 = 0` the branch is dead, which is why the discrepancy survives. **VERIFIED** `[met.c]`
  (the expression, parenthesised as written above), `[attr]` (the help text's formula).
  Deviation 19.1.
- **The "all Ks are zero ⇒ metric 1" special case omits K1 from its test, and returns before the
  scaling.** With the defaults `K1 = 1, K3 = 1` it is not reached; with `K1 = 1, K3 = 0` and
  everything else 0 it returns `1.0`, although the bandwidth term is non-zero. Because the return
  is taken from inside the `K5 == 0` branch, `floor(metric × 256)` and the clamp never run, so the
  value that reaches the route is **1**, not 256. **VERIFIED** `[met.c]`. Deviation 19.2.
- The early-out when every component is `IpC_Invalid_Metric` lets a redistributed route with no
  configured metric propagate as "invalid" rather than as a number. **VERIFIED** `[met.c]`, `[as.c]`
  `eigrp_redist_metrics_resolve`.
- `floor(metric·256)` and the `min` with 0xFFFFFFFF mean the metric is always an integer in
  0 … 4 294 967 295, and that a neighbour's infinite metric plus our delay still clamps to infinite
  rather than wrapping. **VERIFIED** `[met.c]` (the comment states exactly that intent).

With the defaults (`K1 = K3 = 1`, `K2 = K4 = K5 = 0`) the formula reduces to the familiar

```
metric = floor( (floor(1e7 / min_bandwidth_kbps) + total_delay_in_10us) * 256 )
```

**VERIFIED** by substitution into the code above.

### 7.2 Component accumulation along a path

`eigrp_metric_route_fields_fill(route, tlv, metric_elements)` **VERIFIED** `[met.c]`:

| component | rule | why |
|---|---|---|
| `delay` | `tlv.delay + receiving_interface.delay` | additive |
| `bandwidth` | `max(tlv.bandwidth, receiving_interface.bandwidth)` | stored inverted, so max of the inverse is min of the real bandwidth |
| `reliability` | `min(tlv.reliability, receiving_interface.reliability)` | worst link wins |
| `mtu` | `min(tlv.mtu, receiving_interface.mtu)` | |
| `load` | `max(tlv.load, receiving_interface.load)` | busiest link wins |

`receiving_interface.*` is the file-scope `curr_metric_elements` that §4.1 refreshed from the ICI.
Hop count is handled separately, always `tlv.hopcount + 1`. **VERIFIED** `[as.c]` (every call site:
`eigrp_new_destination_from_tlv_add`, `eigrp_new_route_from_tlv_add`, `eigrp_route_from_tlv_update`,
`eigrp_reply_from_tlv_update`, `eigrp_reply_process`).

### 7.3 Where the interface components come from

`eigrp_intf_metric_update(ici, intf_index)` **VERIFIED** `[as.c]`:

```
iface_speed = ici["iface_speed"]                                       # bits/s
curr.interface_delay     = interface_table[intf_index]->delay          # static, from config or the table
curr.interface_bandwidth = 1e7 / ip_interface[intf_index].user_metrics->bandwidth    # bandwidth in kbit/s
curr.interface_load        = floor( (ici["iface_load"] / iface_speed) * 255 )
curr.interface_reliability = ici["iface_reliability"] * 255
curr.interface_mtu         = ici["iface_mtu"]
return eigrp_metric_compute(curr.delay, curr.bandwidth, curr.reliability, curr.load, as)
```

So load is derived from IP's offered-load measurement scaled to 0…255, and reliability from IP's
0…1 reliability scaled to 0…255. Both only matter when K2 or K4/K5 are non-zero, which the defaults
are not. **VERIFIED** `[as.c]`, `[met.h]`.

### 7.4 The connected-interface metric

`eigrp_metric_intf_compute(ip_iface, route, intf_index, loopback, curr, as)` **VERIFIED** `[met.c]`:

```
curr.interface_delay = interface_table[intf_index]->delay
if not loopback:
    curr.interface_bandwidth   = 1e7 / ip_iface->user_metrics->bandwidth     # kbit/s in
    curr.interface_load        = ip_iface->user_metrics->load
    curr.interface_reliability = ip_iface->user_metrics->reliability
else:
    curr.interface_bandwidth   = 1e7 / EIGRPC_LOOPBACK_IFACE_BANDWIDTH       # = 1.25
    curr.interface_load        = 255
    curr.interface_reliability = 255

metric = eigrp_metric_compute(curr.delay, curr.bandwidth, curr.reliability, curr.load, as)
route.delay, route.bandwidth, route.reliability, route.load = curr.*
route.mtu = ip_iface->mtu
return metric
```

A loopback with `load = 255` and the default `K2 = 0` is harmless; with `K2 ≠ 0` the
`256 − load = 1` term would blow up. **UNVERIFIED** that this is intentional.

### 7.5 The delay table (`eigrp_metric_compute_support.gdf`)

When an interface's `delay` attribute is `Default`, the delay is looked up by link data rate in a
table read from a GDF file named by the simulation attribute
`EIGRP Metric Component Specification File` (default base name
`eigrp_metric_compute_support`). The shipped file contains, with the data rate in bit/s and the
delay in units of 10 µs **VERIFIED** `[gdf]`:

| data rate (bit/s) | delay (units of 10 µs) | delay |
|---|---|---|
| 100 000 000 | 10 | 100 µs |
| 16 000 000 | 63 | 630 µs |
| 10 000 000 | 100 | 1 ms |
| 1 544 000 | 2000 | 20 ms |
| 64 000 | 2000 | 20 ms |
| 56 000 | 2000 | 20 ms |
| 10 000 | 2000 | 20 ms |

The table is sorted by **descending** data rate on load (`eigrp_metric_component_compare_proc`), and
each row also gets a precomputed `bandwidth = (1/rate)·1e7·1000` which **nothing ever reads** —
`eigrp_metric_delay_bw_from_iface_speed_compute` returns only the delay, despite its name.
**VERIFIED** `[met.c]`.

Lookup (`eigrp_metric_delay_bw_from_iface_speed_compute(iface_speed)`) **VERIFIED** `[met.c]`:

```
if iface_speed >= table[0].media_speed:            return table[0].delay
if iface_speed <= table[last].media_speed:         return table[last].delay
for i in 1 .. size-2:                              # note: the last row is NOT visited here
    if iface_speed >= table[i].media_speed:        return table[i].delay
return -1                                          # unreachable with a sorted, non-degenerate table
```

If the file is missing or empty the simulation is ended with an error naming the attribute.
**VERIFIED** `[met.c]`.

### 7.6 Metric offset lists

`Offset Lists` can add a fixed integer to the metric of routes matching an access list, inbound or
outbound. `EigrpT_Offset` is `{ access_list_ptr, direction, offset }` and
`EigrpT_Offset_Table` is `{ num_offsets, offset_array }`; both a per-AS table and a per-interface
table exist, and `eigrp_offsets_apply(tlv, intf_info, direction)` is called on every inbound TLV (in
`eigrp_as_update_process`, `eigrp_as_query_process`, `eigrp_as_reply_process`, direction
`EigrpC_Metric_Offset_In`) and on every outbound TLV (in `eigrp_message_send`, direction
`EigrpC_Metric_Offset_Out`). **VERIFIED** `[eigrp.h]`, `[as.c]` (the four call sites),
`[root.c]` (`eigrp_offset_lists_read` reads `Access List`, `Direction`, `Offset` per row).
A trace macro `EIGRP_OFFSETS_TRACE_ACTIVE` for the label `eigrp_offsets` is defined in `[as.c]` but
is **never evaluated anywhere**, so nothing is ever printed under that label. **VERIFIED** `[as.c]`
(the `#define` has no use site).

`eigrp_offsets_apply(tlv, intf_info, direction)` **VERIFIED** `[as.c]`:

```
if tlv.cost == EIGRPC_INFINITE_METRIC: return        # never raise an already-infinite cost

for table in [ intf_info->offset_table, as_params->offset_tbl_ptr ]:   # interface first, then process
    for entry in table, in configured row order:
        if entry.offset == 0:              continue
        if entry.direction != direction:   continue
        if Ip_Acl_Apply_Route(entry.access_list, tlv.destination, mask) is TRUE:
            tlv.delay += entry.offset / EIGRPC_METRIC_COEFFICIENT       # offset/256, in 10 µs units
            tlv.cost  += entry.offset                                   # the scaled metric
            return                                                     # first match wins, overall
```

Three properties worth noting: the interface table takes precedence over the process table and the
search stops at the **first** matching row in either; the offset is added to the *scaled* cost but
to the delay only after dividing by 256, so that re-deriving the cost from the components reproduces
the same number; and an offset of 0 is skipped rather than applied. **VERIFIED** `[as.c]`.

### 7.7 IGRP: the shared part, and the five ways its metric differs

IGRP is a separate process model (`igrp`, one state machine, 599 lines of `.pr.m`, 6540 lines of
generated C) with its own packet format and its own periodic-update timers. What it shares with
EIGRP is the **five components and the accumulation rules**: `IgrpT_Rte_Update` carries
`dest_net_addr`, `delay`, `bandwidth`, `mtu`, `reliability`, `load` and `hopcount`, and the EIGRP
model's own comment says EIGRP computes "the IGRP metric" and multiplies by
`EIGRPC_METRIC_COEFFICIENT`. **VERIFIED** `[met.c]` (comment and code), `[igrp]`.

What it does **not** share is the expression. `igrp_metric_compute(delay, bandwidth, reliability,
load)` is its own function and differs from `eigrp_metric_compute` in five concrete ways — so the
earlier claim in this section that the two use "the same formula ... without the ×256 scaling", and
any implementation that divides EIGRP's answer by 256, are both wrong:

```
if delay, bandwidth, reliability and load are all IpC_Invalid_Metric: return IpC_Invalid_Metric
bandwidth = floor(bandwidth)
if load == 256:                      metric = IGRPC_METRIC_INFINITY     # 0x7FFFFFFF, not 0xFFFFFFFF
elif bandwidth >= IGRPC_METRIC_INFINITY: metric = IGRPC_METRIC_INFINITY # no EIGRP counterpart
elif K5 == 0:                        metric = K1*bw + (K2*bw)/(256-load) + K3*delay
elif reliability == 0:               metric = IGRPC_METRIC_INFINITY
else:                                metric = (K1*bw + (K2*bw)/(256-load) + K3*delay)
                                              * (K5 / (reliability + K4))
return metric                        # no floor(metric*256), no MIN clamp
```

1. its infinity is `IGRPC_METRIC_INFINITY = 0x7FFFFFFF = 2147483647`, not
   `EIGRPC_INFINITE_METRIC = 0xFFFFFFFF`;
2. it has the extra "inverse bandwidth at or above infinity ⇒ infinity" branch, which EIGRP lacks;
3. it has **no** "all Ks are zero ⇒ 1" special case, so deviation 19.2 has no IGRP counterpart;
4. its `K5 != 0` branch is parenthesised the way "An Introduction to IGRP" §6.3 states it —
   `K3*delay` is **not** inside the K2 denominator — so deviation 19.1 is an EIGRP-only defect and
   none of EIGRP's deviation switches applies to this function;
5. it applies neither `floor(metric*256)` nor the `MIN(..., infinity)` clamp, so it returns a raw
   double and a fractional result from a non-zero K2 or K5 survives.

**VERIFIED** `[igrp]` `igrp_metric_compute`, read in full, and `igrp.h` (`IGRPC_METRIC_INFINITY`).
*Port:* `igrp_metric_compute` is its own function mirroring the above and ignores `Deviations`.

IGRP's own update record and its timer ICI are given in §14.3 for completeness. Everything else
about IGRP (periodic updates, flash updates, holddown, poison reverse, the three timers) is **out of
scope for this document** and not needed by the EIGRP port. **UNVERIFIED** beyond the packet format.

---

## 8. DUAL as OPNET implements it

### 8.1 Vocabulary mapped onto the structures

| DUAL term | OPNET field | note |
|---|---|---|
| computed distance *D* over a route | `EigrpT_Route.cost` | our own metric via that next hop |
| reported distance *RD* of a neighbour | `EigrpT_Route.advertised_cost` | the cost the neighbour put in the TLV |
| feasible distance *FD* | `EigrpT_Destination.fd` | lowest `cost` ever seen while passive |
| current best metric | `EigrpT_Destination.best_cost` | can exceed `fd` after a successor's metric rises |
| successor set | the first `successor_count` entries of `route_lptr` | all installed in the route table and in IP's FIB |
| feasible successor set | entries `successor_count … route_count−1` | satisfy FC but are outside variance |
| infeasible route | **not stored** | deleted the moment FC fails |
| passive / active | `status` = `'P'` / `'A'` | |
| outstanding replies | `query_count` | |

**VERIFIED** `[eigrp.h]`, `[as.c]`.

### 8.2 The feasibility condition

OPNET tests the condition in two forms, and the asymmetry matters:

- **On accepting a new route** (`eigrp_new_route_from_tlv_add`) and **on an update to an existing
  route** (`eigrp_route_from_tlv_update`): the route is rejected / declared infeasible when
  `tlv.cost >= dest->fd`, i.e. accepted only when `RD < FD`. **VERIFIED** `[as.c]`.
- **When pruning after FD has dropped** (`eigrp_feasibility_check`, and the inner loop of
  `eigrp_new_route_from_tlv_add`): a route is removed when `advertised_cost >= fd` in
  `eigrp_feasibility_check` but when `advertised_cost > fd` in the inner loop of
  `eigrp_new_route_from_tlv_add` and in `eigrp_redist_new_best_route_from_redistr_add`.
  **VERIFIED** `[as.c]`, `[red.c]`.

So a route whose reported distance equals the new FD exactly is kept by one path and dropped by
another. Reproduce `>= fd` everywhere (that is the RFC's strict condition) and record it as
deviation 19.3; the ambiguity only bites on exact ties.

`eigrp_feasibility_check(dest, rte_dest)` **VERIFIED** `[as.c]`:

```
for i = 1; i < dest->route_count:            # route 0 is the successor, always kept
    if route[i].advertised_cost >= dest->fd:  eigrp_route_remove(dest, rte_dest, i)   # no i++
    else:                                     i++
```

### 8.3 Processing an Update

`eigrp_as_update_process(tlvs, intf_index, intf_info, neighbour)` **VERIFIED** `[as.c]`, read in
full. The outer loop pops TLVs from the head of the list:

```
updated  = []        # topology indices whose best cost changed → triggered UPDATE
dual     = []        # topology indices that just went active   → triggered QUERY

for each tlv (head first):
    if tlv.type != EIGRPC_TYPE_IP_INTERNAL_ROUTE: fatal internal error
    if an inbound route filter (interface, then process) rejects the prefix:
        log under the eigrp_acl trace; destroy the TLV; continue
    eigrp_offsets_apply(tlv, intf_info, In)
    dest, topo_index = eigrp_topo_dest_for_update_find(tlv.destination, tlv.prefix_length)

    # --- internal beats external, unconditionally ---
    has_external = any route of dest carries ext_data        # scanned from index 0 normally,
                                                             # from index 1 for a manual summary
                                                             # (auto summaries are skipped entirely)
    if has_external and tlv is internal:
        if tlv.cost == infinite: destroy TLV; continue
        delete the whole destination (it will be recreated below); dest = nil

    if dest == nil:
        if tlv.cost == infinite: destroy TLV; continue        # never create an unreachable dest
        summary_list = eigrp_new_destination_from_tlv_add(tlv, intf_index, &new_index)
        updated += new_index
        updated += summary_list                               # the summary entry changed too
    else:
        if dest is a manual or auto summary: destroy TLV; continue   # summaries are never updated
        if tlv.cost < infinite and tlv.cost >= dest->fd: destroy TLV; continue   # upstream, ignore
        if dest->status == 'P':
            route_index = index of the route whose successor_addr == tlv.next_hop, or none
            if none:  changed = eigrp_new_route_from_tlv_add(dest, tlv, intf_index, topo_index)
            else:     changed = eigrp_route_from_tlv_update(dest, route, tlv, intf_index,
                                                            route_index, &went_active, topo_index)
                      if went_active: dual += topo_index
            if changed:
                summary_list = eigrp_summary_dest_update(...)
                updated += topo_index; updated += summary_list
        else:                                                  # dest->status == 'A'
            if a reply from this next hop is already queued: eigrp_reply_from_tlv_update(...)
            if tlv.next_hop == route[0].successor_addr:         # the old successor
                build a route from the TLV and insert it into the reply list in cost order,
                WITHOUT touching query_count                    # the no-RTP work-around, §6.5
    destroy the TLV

# --- triggered messages ---
if updated is non-empty:
    if intf_info->split_hor_flag:  eigrp_messages_to_neighbors_send(intf_index, updated, UPDATE, nil)
    else:                          eigrp_messages_to_neighbors_send(-1,         updated, UPDATE, nil)
if dual is non-empty:
    q = eigrp_messages_to_neighbors_send(-1, dual, QUERY, neighbour)   # exclude the sender
    for each topo_index in dual: topology[topo_index].query_count = q

if the route-table-size statistic is collected: write EIGRP AS.Routing Table Size
```

Note that `eigrp_as_update_process` does **not** re-sort the two destination lists even though it can
insert destinations, whereas `eigrp_as_query_process` does. **VERIFIED** `[as.c]` (the sort calls
exist only at the end of the query handler). Our port should sort in both; deviation 19.4.

### 8.4 A new destination

`eigrp_new_destination_from_tlv_add(tlv, intf_index, &insert_index)` **VERIFIED** `[as.c]`:

```
proto, admin = internal EIGRP proc id, Administrative Weight (Internal)

route = new route
route.successor_addr  = tlv.next_hop
route.advertised_cost = tlv.cost
route.intf_index      = intf_index
route.hopcount        = tlv.hopcount + 1
eigrp_metric_route_fields_fill(route, tlv, curr_metric_elements)
route.cost      = eigrp_metric_compute(route.delay, route.bandwidth, route.reliability, route.load)
route.connected = false
if tlv carries ext_data:
    route.ext_data = copy of it
    proto, admin   = external EIGRP proc id, Administrative Weight (External)

dest = new topology destination
dest.dest_net_addr = tlv.destination ; dest.dest_net_mask = tlv.prefix_length
dest.successor_count = 1 ; dest.route_count = 1
dest.fd = dest.best_cost = route.cost
eigrp_topo_table_dest_insert_sorted(topology_table, dest, &insert_index)
#   an insert_index of OPC_INT_INVALID produces an ODB warning and nothing else

rte_dest = new route-table destination with the same address/mask and route_count = 1
insert rte_dest into route_table->dest_lptr AT insert_index ; num_destinations++
append route to BOTH dest.route_lptr and rte_dest.route_lptr     # the same object

summary_list = eigrp_summary_dest_update(as, module, dest, insert_index, new_dest = true)
Eigrp_Support_Cmn_Rte_Table_Entry_Add(ip table, rte_dest, prefix, route.successor_addr,
                                     port_info, route.cost, proto, admin, per-prefix array)
return summary_list
```

So the very first route to a destination sets `FD = best_cost = cost` with no feasibility test at
all — there is nothing to compare against. **VERIFIED** `[as.c]`.

### 8.5 A second route to a destination we already know

`eigrp_new_route_from_tlv_add(dest, tlv, intf_index, topo_index) -> bool` **VERIFIED** `[as.c]`,
read in full. Returns true when the best cost changed (⇒ the destination goes into `updated`).
This is the path a TLV takes when the destination exists but no stored route has the TLV's next hop.

```
if tlv.cost >= dest->fd:  return false                    # infeasible: not even stored

build route exactly as in §8.4 (cost, components, hop count, ext data)
rte_dest = route_table->dest_lptr[topo_index]             # nil ⇒ fatal internal error

if route.cost < dest->best_cost:
    # ---- the new route wins ----
    add it to IP's FIB (an Add, whether or not the old best was infinite)
    if traffic_share == Minimum and the old best cost was finite:
        delete from IP's FIB every leading route whose cost == the old best_cost
        (walk the route-table list from the head, stop at the first mismatch)
    dest->best_cost      = route.cost
    old_successor_count  = dest->successor_count + 1
    dest->successor_count = 1
    dest->route_count++   ; insert route at the HEAD of dest->route_lptr
    rte_dest->route_count++; insert route at the HEAD of rte_dest->route_lptr
    if dest->best_cost < dest->fd:  dest->fd = dest->best_cost

    for i = 1; i < dest->route_count:                     # re-apply FC and recount successors
        if route[i].advertised_cost > dest->fd:
            remove route[i] from the topology list; route_count--
            if i < old_successor_count:
                remove the same index from the route-table list; route_count--; old_successor_count--
                if traffic_share == Balanced: delete it from IP's FIB
            destroy the route                              # no i++
        else:
            if route[i].cost <= dest->best_cost * variance: dest->successor_count++
            i++

    for i = dest->successor_count; i < rte_dest->route_count:     # trim the route table
        remove route-table entry i; rte_dest->route_count--
        if traffic_share == Balanced: delete it from IP's FIB
    return true

else:
    # ---- the new route is not the best ----
    walk the list downwards from route_count-1 while route.cost < list[i].cost
    insert the new route at i+1 ; dest->route_count++
    if route.cost <= dest->best_cost * variance:
        dest->successor_count++ ; rte_dest->route_count++
        insert it into the route-table list at i+1
        if traffic_share == Balanced or route.cost == dest->best_cost:
            add it to IP's FIB
    return false
```

Two sharp edges to copy or to deviate from deliberately:

- the downward search `do { i--; } while (route.cost < list[i].cost)` has **no lower bound check**;
  it is only safe because the `route.cost < best_cost` case was handled above, so `list[0].cost <=
  route.cost` always holds. Keep the invariant or add the bound. **VERIFIED** `[as.c]`.
- the FC re-check uses `> fd`, not `>= fd` (§8.2).

### 8.6 An update to a route we already have

`eigrp_route_from_tlv_update(dest, route, tlv, intf_index, route_index, &went_active, topo_index)`
**VERIFIED** `[as.c]`, read in full:

```
went_active = false

if dest->fd == infinite and tlv.cost == infinite:  return false        # nothing to do

if tlv.cost >= dest->fd:
    # ---- the route became infeasible ----
    if dest->route_count == 1:
        dest->status = 'A' ; went_active = true
        update the route from the TLV (advertised_cost, hop count, components)
        route.cost = eigrp_metric_compute(...)   ;  dest->best_cost = route.cost
        Ip_Cmn_Rte_Table_Entry_Update(prefix, route.successor_addr, proto, port_info,
                                      (int) dest->best_cost, rte_dest)
        return false                              # an active destination is NOT advertised
    else:
        changed = eigrp_route_remove(dest, rte_dest, route_index)
        if traffic_share == Minimum and old successor_count != 1 and changed:
            add back to IP's FIB every leading route whose cost == the new best_cost
        return changed

else:
    # ---- still feasible: recompute our own cost ----
    update the route from the TLV ; old = route.cost
    route.cost = eigrp_metric_compute(...)
    if route.cost == old:                         return false
    if route.cost <  old:
        changed = eigrp_route_move_up(dest, rte_dest, route, route_index)
        if route.cost < dest->fd:
            dest->fd = route.cost ; eigrp_feasibility_check(dest, rte_dest)
        if old == infinite:  add the route to IP's FIB (the destination became reachable again)
        return changed
    else:
        return eigrp_route_move_down(dest, rte_dest, route, route_index)
```

Note that going active **does not reset** `fd`; `fd` keeps its old value and `best_cost` is set to
the newly computed (worse) cost. The FIB entry is *updated in place* to the infeasible successor and
metric rather than withdrawn, so traffic keeps using the old next hop while DUAL runs. **VERIFIED**
`[as.c]`. The port's own choice (withdraw or keep) is deviation 19.5; keeping it reproduces OPNET.

Three real bugs to know about in this one function:

- in the `route_count == 1` branch, `port_info` is passed to `Ip_Cmn_Rte_Table_Entry_Update`
  **uninitialised** — it is never assigned on that path. **VERIFIED** `[as.c]` (no assignment to
  `port_info` before the call). Our port must compute it; deviation 19.6.
- in the `route_count > 1` branch, the Minimum-traffic-share re-add loop decides the protocol id and
  the administrative distance from `route_ptr->ext_data_ptr` — but `route_ptr` is the route that
  `eigrp_route_remove` has just removed *and destroyed* (`eigrp_route_destroy` frees the external
  data and then the record). That is a **use-after-free**, and the value it reads decides whether the
  re-added entries go in as internal or external EIGRP routes. **VERIFIED** `[as.c]`, `[tbl.c]`
  (`eigrp_route_destroy`). Deviation 19.29.
- on the `old_cost == infinite` re-add path (a destination that became reachable again), the FIB add
  is made with `eigrp_unique_proc_id` and `admin_distance` **unconditionally**, so an *external*
  route is reinstalled as an internal one with distance 90 instead of 170. Every other add site in
  the model picks the external ids when `ext_data_ptr` is set. **VERIFIED** `[as.c]`.
  Deviation 19.29.

### 8.7 `eigrp_route_move_up` — a route's cost fell

**VERIFIED** `[as.c]`, read in full. Returns true when the *best* cost changed.

```
if route_index == 0:
    eigrp_successors_update(dest, rte_dest) ; return true

new_index = route_index
while new_index > 0 and route.cost < list[new_index-1].cost:  new_index--

if new_index == route_index:                       # position unchanged
    if route_index == dest->successor_count and route.cost <= best_cost * variance:
        dest->successor_count++ ; insert into the route table at route_index
        if traffic_share == Balanced or route.cost == best_cost:  add to IP's FIB
    return false

move the route from route_index to new_index in the topology list
if route_index < dest->successor_count:
    move it the same way in the route-table list
elif new_index < dest->successor_count
     or (new_index == dest->successor_count and route.cost <= best_cost * variance):
    dest->successor_count++ ; insert into the route-table list at new_index
    if traffic_share == Balanced:
        add to IP's FIB
    elif route.cost <= dest->best_cost:
        add to IP's FIB
        # and then delete from IP's FIB every later route whose cost > best_cost,
        # walking from index 1 and stopping at the first route whose cost <= best_cost
if new_index == 0:
    eigrp_successors_update(dest, rte_dest) ; return true
return false
```

### 8.8 `eigrp_route_move_down` — a route's cost rose

**VERIFIED** `[as.c]`, read in full.

```
new_index = route_index
while new_index + 1 < dest->route_count and route.cost > list[new_index+1].cost:  new_index++

if new_index != route_index:
    move the route from route_index to new_index in the topology list
    if route_index < dest->successor_count:
        if new_index < dest->successor_count:  move it the same way in the route-table list
        else:
            dest->successor_count-- ; remove it from the route-table list
            if traffic_share == Balanced or route.cost <= dest->best_cost:
                delete it from IP's FIB
elif route_index + 1 == dest->successor_count and route_index != 0:
    if route.cost > dest->best_cost * variance:
        dest->successor_count-- ; remove it from the route-table list
        if traffic_share == Balanced or route.cost <= dest->best_cost:
            delete it from IP's FIB

if route_index == 0:
    eigrp_successors_update(dest, rte_dest) ; return true
return false
```

### 8.9 `eigrp_successors_update` — recompute the successor set

Called whenever route 0's cost changed. **VERIFIED** `[as.c]`, read in full.

```
route = list[0] ; old_cost = dest->best_cost ; dest->best_cost = route.cost

if traffic_share == Balanced:
    Ip_Cmn_Rte_Table_Entry_Update(prefix, route.successor_addr, proto, port_info,
                                  (int) dest->best_cost, rte_dest)
    #  port_info is UNINITIALISED here too — the same defect as §8.6

if dest->successor_count == 0:
    dest->successor_count = 1 ; append list[0] to the route-table list
    add it to IP's FIB

new_count = 1
while new_count < dest->route_count:
    r = list[new_count]
    if r.cost <= dest->best_cost * variance:
        new_count++
        if new_count > dest->successor_count:
            dest->successor_count++ ; append r to the route-table list
            if traffic_share == Balanced or r.cost == dest->best_cost:  add r to IP's FIB
    else:
        break                                     # the list is cost-ordered

while dest->successor_count > new_count:
    r = remove the TAIL of the route-table list ; dest->successor_count--
    if traffic_share == Balanced or old_cost <= r.cost:  delete r from IP's FIB
```

`port_info` is again read uninitialised on the Balanced path. **VERIFIED** `[as.c]`. Deviation 19.6
covers both sites.

### 8.10 `eigrp_route_remove` — drop one route

**VERIFIED** `[as.c]`, read in full. Returns true when the best cost changed.

```
if route_index < dest->successor_count:
    remove the entry from the route-table list ; rte_dest->route_count-- ; successor_count--
    if (traffic_share == Balanced or route.cost == dest->best_cost)
       and route.successor_addr != IpI_Default_Addr:
        delete it from IP's FIB
        # the delete names ext_eigrp_unique_proc_id when route.ext_data != nil and
        # eigrp_unique_proc_id otherwise — every delete site in the model makes that choice
remove the entry from the topology list ; dest->route_count-- ; destroy the route

if route_index == 0 and dest->route_count > 0:
    if list[0].cost != dest->best_cost:
        eigrp_successors_update(dest, rte_dest) ; return true

if dest->route_count == 0:
    dest->fd = dest->best_cost = EIGRPC_INFINITE_METRIC ; return true

return false
```

The `successor_addr != IpI_Default_Addr` guard is how the model recognises a route that came from
redistribution rather than from a neighbour; such a route was never installed by EIGRP and must not
be withdrawn by EIGRP. **VERIFIED** `[as.c]` (the same guard appears in
`eigrp_dual_computation_complete` and `eigrp_down_route_process`, there spelled as
`update_ip_table`).

---

## 9. Queries, replies, the active/passive machine and SIA resolution

### 9.1 The active/passive state machine

Only two states exist per destination, held in `EigrpT_Destination.status`.

| from | event | guard | action | to |
|---|---|---|---|---|
| `'P'` | an Update/Query from the current sole route reports `RD >= FD` | `route_count == 1` | set `best_cost` to the recomputed (worse) cost, update the FIB entry in place, add the destination to the DUAL list | `'A'` |
| `'P'` | the successor is declared down (hold timer / link / node) | `route_count == 1` **and** at least one other neighbour exists anywhere | `fd = best_cost = infinite`; the route's `cost`, `advertised_cost` and `delay` all set to infinite; FIB entry updated in place | `'A'` |
| `'P'` | the successor is declared down | `route_count == 1` **and** no other neighbour exists | run `eigrp_dual_computation_complete` immediately (there is nobody to query) | `'P'` |
| `'P'` | anything else | — | local computation only (§8.5–8.10) | `'P'` |
| `'A'` | a Reply arrives for this destination | `query_count > 1` after decrement | insert the reply into the cost-ordered reply list | `'A'` |
| `'A'` | a Reply arrives | `query_count` reaches 0 | `eigrp_dual_computation_complete` | `'P'` |
| `'A'` | an Update or Query arrives from a neighbour that already replied | — | `eigrp_reply_from_tlv_update` rewrites and re-sorts that reply; `query_count` unchanged | `'A'` |
| `'A'` | an Update arrives from the *old successor* (route 0) | — | the no-RTP work-around: build a route and insert it into the reply list, `query_count` unchanged | `'A'` |
| `'A'` | a Query arrives for this destination | — | reply immediately with our current (stale) information; the destination does **not** go active again | `'A'` |
| `'A'` | a neighbour we are waiting for is declared down | that neighbour had not replied | `query_count--`, synthesise an infinite-metric reply from it; if `query_count` hits 0, complete DUAL | `'A'` or `'P'` |
| `'A'` | a neighbour that had already replied is declared down | — | rewrite its reply to infinite and move it to the tail; `query_count` unchanged | `'A'` |

**VERIFIED** `[as.c]`: `eigrp_route_from_tlv_update`, `eigrp_down_route_process`,
`eigrp_reply_process`, `eigrp_dual_computation_complete`, `eigrp_as_query_process`,
`eigrp_as_update_process`, `eigrp_stuck_in_active_check`.

### 9.2 Sending queries

Queries are produced only by `eigrp_messages_to_neighbors_send(excluded_intf, dests, QUERY, excl_nbr)`
and `query_count` is set to that function's **return value**, which is the number of
*(interface, neighbour)* pairs it sent to — **not** the number of messages, despite the local
variable's name (the accumulation line that would have summed the per-neighbour message counts is
commented out in the source and replaced by a plain `++`). **VERIFIED** `[as.c]`.

```
eigrp_messages_to_neighbors_send(excluded_intf_index, dests, type, exc_neighbour):
    oms_routing_convergence_event_trigger(EIGRP, convergence_handle, now, nil)
    count = 0
    for i in 0 .. num_interfaces-1:
        if i == excluded_intf_index: continue
        for each neighbour of interface i, in list order:
            if exc_neighbour != nil and neighbour.address == exc_neighbour.address: continue
            eigrp_message_send(neighbour, interface i, i, dests, nil, type, all_routes = false)
            count++                               # one per neighbour, regardless of how many
                                                  # packets eigrp_message_send actually emitted
    return count
```

So a query is sent to **every** neighbour on every interface except the excluded ones, including
neighbours that are the destination's own feasible successors — OPNET does not restrict queries by
split horizon. **VERIFIED** `[as.c]`.

The exclusions actually used **VERIFIED** `[as.c]`:

| trigger | `excluded_intf_index` | `exc_neighbour` |
|---|---|---|
| update processing drove a destination active | −1 (none) | the neighbour whose update did it |
| query processing drove a destination active | −1 (none) | the neighbour whose query did it |
| neighbour/link/node failure drove it active | −1 (none) | nil (the failed neighbour is already gone) |

Note that a query triggered by another query excludes only the *sender*, not its whole interface,
even though the comment in the source says it never queries back over the receiving interface.
**VERIFIED** `[as.c]` (the call passes `EIGRPC_INVALID_INTF_INDEX`). Deviation 19.7.

If `query_count` comes out as 0 (we had no other neighbour at all), the query handler calls
`eigrp_dual_computation_complete` straight away. **VERIFIED** `[as.c]`.

### 9.3 Processing a Query

`eigrp_as_query_process(tlvs, intf_index, intf_info, src_addr, neighbour)` **VERIFIED** `[as.c]`,
read in full. The handler sorts its outcomes into three lists, which the model's own comment names
as three cases:

```
replied = []   # answer the query now
updated = []   # our best cost changed too → also tell everyone else
dual    = []   # we went active → query everyone else
unreach = []   # TLVs for prefixes we have never heard of → reply with infinity

for each tlv (head first):
    if tlv.type != IP_INTERNAL_ROUTE: destroy TLV; break        # silently stops the loop
    if an inbound filter rejects the prefix: log; destroy TLV; continue
    eigrp_offsets_apply(tlv, intf_info, In)
    dest, topo_index = eigrp_topology_table_binary_tree_search(tlv.destination,
                                                               tlv.prefix_length, Dest_Type_Any)
    if dest == nil:
        unreach += tlv                                           # note: the TLV is NOT destroyed
        continue
    # PORT (19.37): a summary entry is answered from its own information and never enters DUAL.
    # The reference has no such guard and is protected only by the summary route list's element
    # type; folding the two lists into one (19.15) removes that protection.
    if dest is a summary: replied += topo_index ; continue

    if dest->status != 'A':
        route_index = index of the route whose successor_addr == tlv.next_hop, else "new"
        if found:  changed = eigrp_route_from_tlv_update(dest, route, tlv, intf_index,
                                                         route_index, &went_active, topo_index)
        else:      changed = false ; went_active = false         # a query from a non-successor
                                                                 # changes nothing
    else:
        if a queued reply from tlv.next_hop exists: eigrp_reply_from_tlv_update(...)
        changed = false ; went_active = false                    # already active: just answer

    if went_active:  dual    += topo_index
    else:            replied += topo_index
                     if changed: updated += topo_index
    destroy the TLV

if dual is non-empty:
    q = eigrp_messages_to_neighbors_send(-1, dual, QUERY, neighbour)
    for each topo_index in dual:
        dest.query_count    = q
        dest.query_neighbor = copy of src_addr        # remember whom to answer when DUAL ends
        if q == 0: eigrp_dual_computation_complete(dest, replied, updated, delete_dests, topo_index)

if replied or unreach is non-empty:
    eigrp_reply_to_query_send(src_addr, intf_info, intf_index, replied, unreach)

eigrp_summary_update(updated, delete_dests)
if updated is non-empty: eigrp_messages_to_neighbors_send(-1, updated, UPDATE, nil)
eigrp_dest_delete(topology_table, route_table, delete_dests)
if the route-table-size statistic is collected: write EIGRP AS.Routing Table Size
sort topology_table->dest_lptr and route_table->dest_lptr
```

Three consequences:

- a query for an unknown prefix is answered with an explicit infinite-metric reply TLV, built by
  `eigrp_msg_reply_unreach_dest_tlv_add` (§14.2). The incoming TLV is consumed there.
  **VERIFIED** `[as.c]`, `[msg.c]`.
- a query about a destination that is already active is answered immediately with our stale
  information, which is what keeps OPNET from ever deadlocking on mutual queries. **VERIFIED**
  `[as.c]`.
- a malformed TLV type aborts the loop with `break`, leaving the remaining TLVs in the list; the
  caller then writes a fatal internal error. **VERIFIED** `[as.c]` (the check after the loop).

### 9.4 Replying

`eigrp_reply_to_query_send(src_addr, intf_info, intf_index, replied, unreach)` searches the
receiving interface's neighbour list for `src_addr` and, if found, calls `eigrp_message_send(...,
REPLY, all_routes = false)`. If the neighbour has meanwhile disappeared, nothing is sent.
**VERIFIED** `[as.c]`.

`eigrp_delayed_replies_send(replied)` is the path used when a destination becomes passive *later*
(after the last reply arrived, or after a failure resolved an SIA). **VERIFIED** `[as.c]`, read in
full:

```
group = []
while replied is non-empty:
    id   = remove the HEAD of replied
    dest = topology_table->dest_lptr[id]
    append id to group

    # find the neighbour this destination owes a reply to: interfaces in index order,
    # then that interface's neighbours in list order; the FIRST address match wins
    found = false
    for i in 0 .. num_interfaces-1:
        for j, nbr in enumerate(interface_table[i]->neighbors_lptr):
            if nbr.address == dest->query_neighbor:
                found = true
                dest->query_neighbor = IPC_ADDR_INVALID
                # sweep the rest of `replied` for destinations owed to the SAME neighbour,
                # in their existing order, and move them into this message
                for k over the remaining elements of replied:
                    if topology[replied[k]]->query_neighbor == nbr.address:
                        move replied[k] into group ; clear that dest's query_neighbor
                    else: k++
                break
        if found: break

    if found:
        eigrp_message_send(nbr, interface_table[i], i, group, nil, REPLY, all_routes = false)
    # if not found the querying neighbour has gone down in the meantime: nothing is sent and
    # that destination's query_neighbor is left pointing at the dead neighbour
    free the elements of group and reuse it
```

So: one Reply per neighbour; destinations inside one Reply keep the order they had in `replied`;
interface and neighbour iteration are both in index/list order, hence deterministic; and
`query_neighbor` is cleared exactly for the destinations that actually make it into a message.

### 9.5 Processing a Reply

`eigrp_as_reply_process(tlvs, intf_index, intf_info)` **VERIFIED** `[as.c]`, read in full:

```
for each tlv (head first):
    if tlv.type != IP_INTERNAL_ROUTE: destroy TLV; break
    dest, topo_index = binary search for (tlv.destination, tlv.prefix_length), Dest_Type_Explicit
    if dest == nil or dest->query_count == 0:
        destroy TLV; continue                    # a late reply from a neighbour we gave up on
    if an inbound filter rejects the prefix:
        dest->query_count--                      # DUAL still needs the count to reach zero
        log; destroy TLV; continue
    eigrp_offsets_apply(tlv, intf_info, In)
    eigrp_reply_process(dest, tlv, intf_index, replied, updated, delete_dests, topo_index)
    destroy TLV

if replied is non-empty: eigrp_delayed_replies_send(replied)
eigrp_summary_update(updated, delete_dests)
if updated is non-empty: eigrp_messages_to_neighbors_send(-1, updated, UPDATE, nil)
eigrp_dest_delete(topology_table, route_table, delete_dests)
if the route-table-size statistic is collected: write EIGRP AS.Routing Table Size
# no re-sort: no destination was added
```

`eigrp_reply_process(dest, tlv, intf_index, …)` **VERIFIED** `[as.c]`:

```
build a route from the TLV exactly as in §8.4 (cost, components, hop count, ext data)
insert it into dest->route_lptr at the first index i >= 1 where route.cost <= list[i].cost,
    or at dest->route_count if none                      # element 0 is the stale pre-DUAL route
dest->route_count++
dest->query_count--
if dest->query_count == 0:
    eigrp_dual_computation_complete(dest, replied, updated, delete_dests, topo_index)
```

Note a reply is **not** feasibility-tested on arrival; every reply is stored and the condition is
applied once, at the end, against the new FD. **VERIFIED** `[as.c]`.

### 9.6 Completing DUAL

`eigrp_dual_computation_complete(dest, replied, updated, deleted, topo_index)` **VERIFIED**
`[as.c]`, read in full. This is the single most important function to get right.

```
rte_dest = route_table->dest_lptr[topo_index]            # nil ⇒ fatal internal error

old = remove the HEAD of dest->route_lptr                # the stale pre-DUAL route
update_ip_table = (old.successor_addr != IpI_Default_Addr)   # false ⇒ came from redistribution
dest->route_count--
remove the HEAD of rte_dest->route_lptr ; rte_dest->route_count--

for j = 0; j < dest->route_count; j++:                   # drop every infinite reply
    if list[j].cost == EIGRPC_INFINITE_METRIC:
        remove list[j] ; j-- ; dest->route_count--
        # NOTE: the removed route object is NOT destroyed here — it leaks in OPNET

if dest->route_count == 0:
    if update_ip_table: Ip_Cmn_Rte_Table_Route_Delete(prefix, proto)
    dest->fd = EIGRPC_INFINITE_METRIC ; dest->status = 'P'
    updated += topo_index                                # tell the neighbours we have nothing
    destroy old
    deleted += topo_index                                # the destination will be removed
    if dest->query_neighbor != IPC_ADDR_INVALID: replied += topo_index
    return

if update_ip_table:
    Ip_Cmn_Rte_Table_Entry_Delete(prefix, old.successor_addr, proto)
destroy old

best = list[0]
insert best at the HEAD of rte_dest->route_lptr ; rte_dest->route_count++
if update_ip_table:
    Eigrp_Support_Cmn_Rte_Table_Entry_Add(prefix, best.successor_addr, port_info, best.cost,
                                          proto, admin, per-prefix array)

dest->fd = best.cost                                     # the new feasible distance
eigrp_feasibility_check(dest, rte_dest)                  # drop replies that fail FC against it
eigrp_successors_update(dest, rte_dest)                  # choose the successor set under variance
dest->status = 'P'
updated += topo_index
if dest->query_neighbor != IPC_ADDR_INVALID: replied += topo_index

if dest->fd == EIGRPC_INFINITE_METRIC:
    if update_ip_table: Ip_Cmn_Rte_Table_Route_Delete(prefix, proto)
    deleted += topo_index
```

Note `successor_count` is **not** reset before `eigrp_successors_update` runs, and
`eigrp_successors_update` only grows it from the value left over from before DUAL started; the
leading `if successor_count == 0` branch covers the common case. An implementation should set
`successor_count = 1` before calling it so the result cannot depend on pre-DUAL history.
Deviation 19.8. **VERIFIED** `[as.c]` (no reset).

`query_neighbor` *is* cleared when the delayed reply actually goes out —
`eigrp_delayed_replies_send` sets it to `IPC_ADDR_INVALID` for every destination it puts into the
message — and `eigrp_stuck_in_active_check` clears it for a failed awaited neighbour. It is left
**stale** only when `eigrp_delayed_replies_send` can no longer find the querying neighbour (it went
down while DUAL ran): then no reply is sent and the field keeps the dead neighbour's address, so the
next DUAL on that destination will queue a reply for a neighbour that no longer exists (and
`eigrp_delayed_replies_send` will again find nothing and send nothing). **VERIFIED** `[as.c]`, both
functions read in full. Deviation 19.9.

One more thing about the tail of the function: the final `if dest->fd == EIGRPC_INFINITE_METRIC`
block is **unreachable**. `fd` was just set to the surviving head route's cost, every
infinite-cost reply was removed above, and neither `eigrp_feasibility_check` (which starts at index
1 and therefore always leaves route 0) nor `eigrp_successors_update` touches `fd`. Treat it as
defensive code and do not port it as live logic. **VERIFIED** `[as.c]` by inspection of every
assignment to `fd` on this path.

### 9.7 Stuck-in-active resolution

There is no timer (fact 3 at the top of this document). The only resolution path is
`eigrp_stuck_in_active_check(dest, neighbour, replied, updated, delete_dests, topo_index)`, called
from `eigrp_down_neighbor_process_many` for every destination that is already `'A'` when a
neighbour is declared down. **VERIFIED** `[as.c]`:

```
for i = 1; i < dest->route_count; i++:                   # the replies received so far
    if list[i].successor_addr == neighbour.address:
        # it HAD replied; rewrite the reply as infinite and move it to the tail
        list[i].advertised_cost = list[i].cost = list[i].delay = EIGRPC_INFINITE_METRIC
        move list[i] to the TAIL of dest->route_lptr
        return                                            # query_count is NOT touched

# it had not replied: we will never get one
dest->query_count--
synth = new route { successor_addr = neighbour.address,
                    advertised_cost = cost = delay = EIGRPC_INFINITE_METRIC }
append synth at the TAIL ; dest->route_count++
if dest->query_neighbor == neighbour.address: dest->query_neighbor = IPC_ADDR_INVALID
if dest->query_count == 0:
    eigrp_dual_computation_complete(dest, replied, updated, delete_dests, topo_index)
```

A node whose queried neighbour never answers and never goes down therefore stays active for the rest
of the simulation, with the FIB still pointing at the infeasible successor. That is the behaviour to
reproduce and to test for (acceptance test 21.14).

An implementation that wants a real SIA timer should add it as an opt-in switch, not as the default;
deviation 19.10.

---

## 10. Variance, successors and unequal-cost load balancing

### 10.1 Variance

`Variance` is an **integer** attribute, default 1, offered as the symbols 1, 2 and 3.
**VERIFIED** `[attr]` (the attribute's default is the string `1`, and its symbol map holds exactly
`1`, `2`, `3`), `[eigrp.h]` (`int variance`).

The rule is applied in exactly one form, at every site that recounts successors:

```
route i (i >= 1) is a successor  ⟺  route[i].cost <= dest->best_cost * variance
```

**VERIFIED** `[as.c]` (`eigrp_new_route_from_tlv_add`, `eigrp_successors_update`,
`eigrp_route_move_up`, `eigrp_route_move_down`, `eigrp_down_route_process`), `[red.c]`.

Because the route list is cost-ordered, the successor set is always a **prefix** of the list, and the
scan stops at the first route that fails the test. **VERIFIED** `[as.c]`
`eigrp_successors_update` (the `break`).

Note what variance does **not** do here: there is no second condition on the reported distance. Cisco
requires a route to be a feasible successor (`RD < FD`) *and* within variance; OPNET gets the first
half for free because infeasible routes are never stored. The effect is the same. **UNVERIFIED** that
the two are equivalent in every corner case.

There is no cap on how many successors a destination may have. The attribute
`Multipath Routes Threshold` exists (default `Unlimited`) but its own help text says it does not
affect simulation behaviour. **VERIFIED** `[attr]`.

### 10.2 Traffic share and what reaches IP's FIB

`Traffic Share` is per AS, read into `route_table->traffic_share`, default `Balanced`.
**VERIFIED** `[attr]`, `[root.c]`.

| mode | which successors are installed in IP's common route table |
|---|---|
| `EigrpC_Traffic_Share_Balanced` | **all** successors, each with its own metric |
| `EigrpC_Traffic_Share_Minimum` | only those whose `cost == dest->best_cost` |

**VERIFIED** `[as.c]`: every `Eigrp_Support_Cmn_Rte_Table_Entry_Add` call site is guarded by
`traffic_share == Balanced || route.cost == dest->best_cost` (or `<= best_cost` on a couple of
paths), and every `Ip_Cmn_Rte_Table_Entry_Delete` call site by the matching condition.

The EIGRP route table itself always holds the whole successor set in both modes; only the FIB
differs. **VERIFIED** `[as.c]`.

How traffic is then split between equal-cost or unequal-cost next hops is **IP's** job, not EIGRP's:
EIGRP hands IP one FIB entry per successor with that successor's metric, and IP's multipath logic
chooses. In NetLab that is `Fib`'s "next hop chosen with probability proportional to 1/metric"
(`sim/docs/ip.md`), which is exactly the Cisco traffic-share-balanced semantics. **VERIFIED**
`[as.c]` (EIGRP only ever adds/deletes entries), `sim/docs/ip.md` for our side. **UNVERIFIED** that
OPNET's own IP uses the same 1/metric weighting for EIGRP routes specifically.

### 10.3 Administrative distance

| attribute | default | stored in | used for |
|---|---|---|---|
| `Administrative Weight (Internal)` | **90** | `as_params->admin_distance` | internal EIGRP routes |
| `Administrative Weight (External)` | **170** | `as_params->ext_admin_distance` | routes carrying `ext_data` |
| `Administrative Weight (Prefix)` | `None` (empty table) | per-prefix override array | one weight per row of prefixes, overriding both |
| `EIGRPC_SUMMARY_ADMIN_WEIGHT` = 5 | — | compile-time constant | summary routes, which go into the FIB with a Null0 next hop and metric 0 (§11.5) |

The two defaults are **VERIFIED** `[attr]`: the attribute records at byte offsets 66878 and 67687
carry the default strings `90` and `170`, which are Cisco's internal and external EIGRP distances.
Lower wins in IP's common route table.

plus a per-prefix override array parsed by `ip_rte_support_per_prefix_admin_weights_parse` and
passed to every FIB add. A row of that array covers every prefix inside it, the rows are taken in
configured order and the last match wins, which is the rule §16.1 decodes from the attribute
itself; `AsConfig::admin_for` implements exactly that. Internal and external routes are installed under **different protocol
ids** (`IPC_DYN_RTE_EIGRP` vs `IPC_DYN_RTE_EXT_EIGRP`, each combined with the AS number), so IP sees
them as two protocols. **VERIFIED** `[root.c]`, `[as.c]`, `[sum.h]`.

---

## 11. Split horizon, summarisation and the automatic class boundary

### 11.1 Split horizon

Per interface, per AS, attribute `Split Horizon`, default **Enabled**, stored in
`EigrpT_Interface_Info.split_hor_flag`. **VERIFIED** `[attr]`, `[eigrp.h]`, `[root.c]`.

It is consulted in exactly **one** place: the triggered-update send at the end of
`eigrp_as_update_process`. If the receiving interface has split horizon enabled, that interface is
passed as `excluded_intf_index`, so no neighbour on it gets the update; otherwise `−1` is passed and
every neighbour does. **VERIFIED** `[as.c]`.

Consequences to copy or deviate from deliberately:

- **Queries ignore split horizon**: every DUAL query goes out on every interface (§9.2).
- **Replies ignore split horizon**: a reply is unicast to the querier regardless.
- **Updates triggered by anything other than a received update ignore split horizon**: the failure,
  recovery, redistribution and DUAL-completion paths all call
  `eigrp_messages_to_neighbors_send(−1, …)`. **VERIFIED** `[as.c]`
  (`eigrp_triggered_updates_and_queries_send`, `eigrp_as_reply_process`, `eigrp_as_query_process`,
  `eigrp_new_redistr_route_msg_to_neighbors_send`).
- There is no poison reverse at all: a withdrawn route is advertised as an infinite-metric TLV only
  when the destination has no routes left (§9.6) or when a reply must carry infinity (§9.3).

That is deviation 19.11; reproducing OPNET means applying split horizon only on the
update-triggered-by-update path.

### 11.2 The three summary roles

`EigrpT_Summary` tags each destination with one of four values (§2). The resulting rules
**VERIFIED** `[sum.c]` `eigrp_summary_dest_advertise`, read in full:

```
eigrp_summary_dest_advertise(as, module, rte_dest, intf_addr) -> bool:
    if not as->manual_summary_status and not module->auto_summary_status:  return true
    if rte_dest == nil:                                                    return false
    if rte_dest->summary_status == Summary_None:                           return true

    if rte_dest->summary_status == Summary_Manual_Addr and rte_dest->route_count == 1:
        return false          # a manual summary that summarises nothing is not advertised

    intf_index = index of the interface whose address == intf_addr

    if summary_status in {Summary_Auto_Addr, Summary_Manual_Addr}:
        # a SUMMARY is advertised only ON the interfaces in its list
        return rte_dest->route_count > 0 and intf_index in rte_dest->out_ifaces_lptr

    if summary_status == Summarized_Addr:
        # a SUMMARISED component is advertised only on interfaces NOT in its list
        return intf_index not in rte_dest->out_ifaces_lptr

    return true
```

So `out_ifaces_lptr` means opposite things for the two roles: for a summary it is a whitelist, for a
summarised component it is a blacklist. `eigrp_summary_dest_advertise` is called from
`eigrp_message_send` **only when the message type is UPDATE**, so queries and replies are never
suppressed by summarisation. **VERIFIED** `[as.c]`, `[sum.c]`.

Note also that the fast path at the top returns true immediately when neither manual nor automatic
summarisation is in use anywhere on the node, which is why the per-TLV cost of this check is
negligible in the common case. **VERIFIED** `[sum.c]`.

### 11.3 Which interfaces go into the list

`eigrp_summary_auto_ifaces_list_set(as, new_summary_rte_dest)` **VERIFIED** `[sum.c]`:

```
for each destination d in route_table->dest_lptr, in index order:
    if d is itself a manual or auto summary: continue
    subnet = d.dest_net_addr masked to new_summary.dest_net_mask
    if subnet != new_summary.dest_net_addr:          # d is OUTSIDE the summary's range
        append d's best route's intf_index to new_summary.out_ifaces_lptr
```

In other words: the summary is advertised on every interface through which some *other* network
(outside the summary range) is reached — which is exactly the set of interfaces facing "away" from
the summarised block. Duplicate indices are appended without de-duplication. **VERIFIED** `[sum.c]`
(plain `eigrp_integer_list_insert` at the tail, no containment test).

### 11.4 The automatic class boundary

`eigrp_summary_auto_addr_find(as)` decides whether automatic summarisation happens at all and
returns the list of summary addresses. **VERIFIED** `[sum.c]`, read in full:

```
if topology_table->num_destinations < 2:  return nil     # nothing to summarise

subnets           = []
other_network_found = false

for each topology destination d:
    if d.summary_status == Summary_Manual_Addr: continue      # never auto-summarise a manual one

    class_mask     = ip_default_smask_create(d.dest_net_addr)   # /8, /16 or /24 by first octet
    class_mask_len = number of 1 bits in it

    if class_mask_len == d.dest_net_mask:
        other_network_found = true                              # d is already classful
        continue

    subnet = d.dest_net_addr masked with class_mask
    if subnet not in subnets: append it

if len(subnets) < 2 and not other_network_found:
    return nil                                                  # only one class present ⇒ no boundary
return subnets
```

Read that the way the model means it: automatic summarisation is performed **only when the node sits
on a boundary**, i.e. when it knows subnets of at least two different classful networks, or knows
subnets of one classful network *and* at least one already-classful network. A router whose every
destination is a subnet of a single class A/B/C network does not summarise. **VERIFIED** `[sum.c]`.

The classful mask itself comes from IP's `ip_default_smask_create`, i.e. the historical class A/B/C
boundaries at /8, /16, /24. **UNVERIFIED** in detail — I did not read `ip_addr_v4`'s implementation;
the name and the way the length is counted make the intent unambiguous.

`Auto Summary` is a per-AS attribute, default **Enabled**, but it is stored in the **module-wide**
`EigrpT_Module_Sv.auto_summary_status`, so with several ASes on one node the last AS read wins.
**VERIFIED** `[root.c]` (the assignment target is `module_memory.auto_summary_status` inside the
per-AS loop). Deviation 19.12 — our port should keep it per AS.

### 11.5 Manual summaries

`Interface Information → Summary Addresses` is a table of `{ AS, Address, Mask }` rows read by
`eigrp_manual_summary_addr_tables_add` per interface. Each row creates a topology destination and a
route-table destination tagged `EigrpC_Summary_Manual_Addr`, and inserts the configuring interface's
index at the **head** of that destination's `out_ifaces_lptr` (the whitelist of §11.2); a second
interface configuring the same summary adds its index to the existing destination instead of making
a new one. `as_params->manual_summary_status` records that at least one manual summary exists,
purely so the advertise check can be skipped when none do. **VERIFIED** `[root.c]`, `[sum.h]`,
`[eigrp.h]`.

**Both kinds of summary are installed into IP's FIB as a discard route.** The FIB entry a summary
creates has next hop `IpI_Null0_Next_Hop_Addr`, port info
`ip_rte_port_info_create(IPC_INTF_TBL_INDEX_NULL0, ip_null0_intf_name)`, metric **0**, the
**internal** EIGRP protocol id, and administrative distance `EIGRPC_SUMMARY_ADMIN_WEIGHT` = 5 — i.e.
the same Null0 summary route Cisco installs, so that traffic to a covered-but-absent subnet is
dropped locally rather than following a less specific route elsewhere. This is the only place in the
model that uses a Null0 next hop. **VERIFIED** `[root.c]` (manual summaries) and `[tbl.c]`
(auto summaries) — the only two uses of `EIGRPC_SUMMARY_ADMIN_WEIGHT` in the suite.

### 11.6 Keeping summaries in step with their components

A summary destination's `route_lptr` does not hold `EigrpT_Route` but `EigrpT_Summary_Route`
(`{ route_ptr, dest_net_mask, dest_net_addr }`), where element 0 is the summary's own chosen best and
elements 1… are one entry per summarised component. **VERIFIED** `[eigrp.h]`, `[sum.c]`.

`eigrp_summary_init_complete(as, module)` builds those lists once, after the connected and manual
entries exist. It exploits the sorted order: a summary's entry always precedes the entries it
summarises, so it scans forward from each summary until it meets an address outside the range, and
then resumes either just after the last examined destination or at the first intervening summary.
**VERIFIED** `[sum.c]`, read in full. It returns immediately if neither manual nor automatic
summarisation is in use.

`eigrp_summary_dest_route_update_dest_deleted(...)` removes a component's entry and, if the removed
component was the summary's current best, re-selects the minimum-cost component (scanning from index
1 upward and calling `eigrp_summary_topo_dest_update` each time a better one is found) and reports
that the summary changed. If only the summary's own entry remains, the summary's route is reset.
**VERIFIED** `[sum.c]`, read in full.

Two different functions update a summary when a component's **best route changes**, and which one
runs depends on the caller:

- `eigrp_summary_dest_route_replace(...)`, reached from `eigrp_summary_dest_update(..., new_dest =
  false)`, which is what the **update handler** (§8.3) and the redistribution and recovery paths
  call. It takes the component's route only when `summary->cost > component->cost`, i.e. only when
  the component got **cheaper**; there is no branch for a component that got more expensive, so the
  aggregate keeps advertising a distance it can no longer deliver. **VERIFIED** `[sum.c]`, read in
  full.
- `eigrp_summary_dest_route_update_entry_updated(...)`, reached only from `eigrp_summary_update`,
  i.e. from the **query, reply, hold-timeout and link-failure** handlers. It has the improving
  branch *and* a trailing block that, when the updated component is the summary's current best,
  re-scans the component list for the new minimum. **VERIFIED** `[sum.c]`, read in full.

*Port:* one helper (`summary_best_reselect`) does the upward re-selection and both call sites use
it; `eigrp_summary_update`'s path always does, and the update path does unless
`opnet_summary_replace_no_upward` asks for the reference's behaviour. Deviation 19.36.

`eigrp_summary_update(updated, deleted)` appends every summary index it touches to its **first**
argument, and its own comments say why: "Summary route has been updated. It needs to be advertised
to the neighbors" (`[as.c]` `:5553`, `:5594`, and the header block at `:5510`). It has exactly
**four** callers, and only two of them pass the list that is actually advertised. The query
(`:727`) and reply (`:418`) handlers pass `updated_routes_lptr`, so there the aggregate goes out
with its components. The hold-timeout (`:1416`) and link-failure (`:1515`) handlers pass a scratch
`summary_lptr` and free it (`:1436`, `:1553`) without it ever reaching
`eigrp_triggered_updates_and_queries_send`, so there the aggregate is recomputed and thrown away.
The update handler and the redistribution handler never call the wrapper at all; they merge
`eigrp_summary_dest_update`'s result directly. The header block at `:5493` names
`Node_Failure_Recovery` among the callers, and `eigrp_as_down_node_process` does not call it.

An earlier version of this paragraph said the wrapper is what "every handler calls" and that it
merges into `updated` "so they are advertised together with the components", and marked that
**VERIFIED**. Both halves were wrong and the mark was unearned: the sentence described the
wrapper's body, which had been read, but asserted a property of its call sites, which had not.
The reply handler's `list_size = op_prg_list_size (updated_routes_lptr)` at `:415`, taken under
the comment "Record the number of updated routes (without summary routes)" and then never read
again, is the clearest sign the reference's author knew that list grows with summaries.
**VERIFIED** `[as.c]` -- all four call sites, both frees and the dead store read by hand on
2026-12-19.

The model's stated intent is that a summary is always advertised **as an internal EIGRP route**,
even when every component it summarises is external — and that is what the comment in
`eigrp_internal_route_tlv_create` says. The code does **not** do that. The condition it actually
tests is `route->ext_data_ptr != nil && dest->summary_status != EigrpC_Summary_Manual_Addr`, so
external data is suppressed for a **manual** summary and **kept** for an **auto** summary. Since the
TLV for a summary destination is built from the chosen component's own `EigrpT_Route`, an auto
summary whose best component is external goes out as an *external* route, with the originating
router, the external protocol id and the external metric attached. **VERIFIED** `[msg.c]` (the exact
condition), `[as.c]` `eigrp_message_send` (summary destinations use
`summary_route_ptr->route_ptr`). Deviation 19.28.

---

## 12. Redistribution and the external route fields

### 12.1 How a redistributed route arrives

IP's common route table notifies every other routing process in the node whenever a protocol
installs, changes or withdraws an entry. The notification is a **process interrupt** with code
`IPC_EXT_RTE_REMOTE_INTRPT_CODE` carrying an ICI whose `redist info` attribute is an
`IpT_Redist_Ici_Info` holding the route-table entry pointer and the redistribution type.
**VERIFIED** `[as.c]` `eigrp_as_redistribute`, and the `EXT_ROUTE` condition in both FSMs.

`eigrp_as_redistribute()` then **VERIFIED** `[as.c]`, read in part:

```
ici        = op_intrpt_ici()
redist     = ici["redist info"]
ip_route   = redist->rte_table_entry
redist_type= redist->redist_type
dest, mask, mask_length = from the IP route-table entry

dest_ptr, dest_index = binary search the topology table (Dest_Type_Explicit)

if dest_ptr != nil:
    current_index, current_route = the first route of dest whose successor_addr == IpI_Default_Addr
    #  a next hop of 0.0.0.0 is how the model marks "this route came from redistribution"

best = eigrp_redist_get_best_route(redist_type, ip_route, &ext_src_proto)
#   applies the per-protocol route map and route filter; returns nil for a withdrawal
#   or when nothing passes

if dest_ptr == nil:
    if best == nil: nothing to do
    else:
        create a topology destination with status 'P', successor_count 1, route_count 1,
            fd = best_cost = best->cost          #  the CONFIGURED redistribution metric,
                                                 #  not the external protocol's metric
        insert it at the HEAD of the topology list (index 0) and export it to the route table
        with eigrp_from_topo_table_to_rte_table_export, which also inserts at the head
else:
    … eigrp_new_route_from_redistr_add / _update / removal, then
      eigrp_redist_new_best_route_from_redistr_add when it becomes the best
…
eigrp_new_redistr_route_msg_to_neighbors_send(updated)     # unbounded: excluded_intf = -1
```

Two structural facts matter more than the details:

- **a redistributed route is recognised by `successor_addr == IpI_Default_Addr`** (0.0.0.0), and
  every FIB-touching site is guarded by `!= IpI_Default_Addr` (spelled `update_ip_table` in
  `eigrp_dual_computation_complete` and `eigrp_down_route_process`) so EIGRP never withdraws an entry
  that the *other* protocol owns. **VERIFIED** `[as.c]`, §8.10 and §9.6.
- the new destination is inserted at the **head** of both lists, which breaks the sorted invariant
  until the next sort; the redistribution path does not sort. **VERIFIED** `[as.c]`. Deviation 19.13.

`eigrp_redist_new_best_route_from_redistr_add(dest, rte_dest, new_best, variance)` is the same
"promote to best, re-apply FC, recount successors under variance" body as §8.5, minus every FIB
operation (the FIB is handled by the caller). It uses `advertised_cost > fd` for the FC prune.
**VERIFIED** `[red.c]`, read in full.

### 12.2 External route data on the wire

`EigrpT_External_Data` **VERIFIED** `[eigrp.h]`:

| field | type | meaning |
|---|---|---|
| `orig_router` | `IpT_Address` | the router that originated the route into EIGRP |
| `ext_prot_metric` | `double` | the external protocol's own metric; the header notes that the only source that actually uses it is IGRP redistribution |
| `ext_prot_id` | `EigrpT_Ext_Protocol_ID` | which protocol it came from (§2) |

The TLV carries a pointer to this structure when the route is external and nil when it is internal
(`EIGRP_NO_EXT_DATA` is `OPC_NIL`). **VERIFIED** `[red.h]`, `[eigrp.h]`.

Important: OPNET does **not** use a separate external-route TLV type. Both internal and external
routes travel as `EIGRPC_TYPE_IP_INTERNAL_ROUTE` (0x0102) with the same 224-bit length; the
external-ness is carried by the attached structure, which contributes **nothing** to the packet size.
Real EIGRP uses type 0x0103 with a longer TLV (originating router, originating AS, arbitrary tag,
external protocol metric, external protocol id, flags). **VERIFIED** `[msg.c]`
(`eigrp_internal_route_tlv_create` sets type 0x0102 and length 224 unconditionally), `[as.h]` (no
other TLV constant exists). Deviation 19.16: our wire format must either add the real 0x0103 TLV or
keep OPNET's size, and the acceptance tests pin OPNET's size.

The summary case is the opposite way round from what the source comment claims (§11.6):
`eigrp_internal_route_tlv_create` attaches the external data when
`summary_status != EigrpC_Summary_Manual_Addr`, so a **manual** summary of an external route is
advertised with the external data stripped (and therefore as internal), while an **auto** summary
whose chosen component is external keeps it and is advertised as external. **VERIFIED** `[msg.c]`
(the exact condition). Deviation 19.28.

### 12.3 Internal always beats external

On receiving an update for a destination that currently has **any** external route, an internal route
for the same prefix wins unconditionally — the whole destination is deleted and recreated from the
internal TLV, regardless of metrics, and regardless of the feasible distance. The only exception is
an internal TLV with an infinite cost, which is discarded. **VERIFIED** `[as.c]`
`eigrp_as_update_process`.

The scan that looks for an external route starts at index 0 normally, but at index **1** for a manual
summary (its element 0 is the summary's own route, not a component) and is skipped entirely for an
auto summary. **VERIFIED** `[as.c]`.

### 12.4 Resolving the redistribution metric

`eigrp_redist_metrics_resolve(route, redist_set)` **VERIFIED** `[as.c]`, read in full. It returns
either an "absolute metric" to use directly or −1 meaning "compute from the components it has just
filled in".

```
if delay == bandwidth == reliability == load == mtu == 256:
    return 256               # the static-route case: the redistribution API filled all five
                             # components with 256, which the model reads as "skip the formula,
                             # the metric is simply 256"

if all five are IpC_Invalid_Metric:
    copy IpC_Invalid_Metric into all five route fields
    return IpC_Invalid_Metric            # route-map metric must supply them instead

if none of the five is IpC_Use_Interface_Info_Metric:
    route.delay       = redist_set.delay
    route.bandwidth   = 1e7 / redist_set.bandwidth       # normalise, bandwidth in kbit/s
    route.reliability = 255                              # NOTE: the configured value is ignored
    route.mtu         = redist_set.mtu
    route.load        = redist_set.load
    return -1

# at least one component says "use the interface" (or is unconfigured): take ALL of them
# from the interface the route points at, falling back to the per-media defaults
ip_iface = ip interface[route.intf_index]
(dci_mtu, dci_delay, dci_bw) = ip_rte_support_dci_iface_info_get(ip_iface)     # defaults: 1500, -1, -1

route.delay       = ip_iface.user_metrics.delay if set (!= -1.0) else dci_delay / 10
route.bandwidth   = 1e7 / ip_iface.user_metrics.bandwidth if set else 1e7 / dci_bw
route.load        = ip_iface.user_metrics.load        if 0 <= it <= 255 else 255
route.reliability = ip_iface.user_metrics.reliability if 0 <= it <= 255 else 255
route.mtu         = ip_iface.mtu if ip_iface.mtu > 20 else dci_mtu
return -1
```

Note that the explicitly-configured branch **hard-codes reliability to 255** and ignores
`redist_set.reliability`, while the interface branch honours the interface's value. With the default
`K4 = K5 = 0` this is invisible. **VERIFIED** `[as.c]`. Deviation 19.17.

### 12.5 Redistribution attributes

Under `Address Family Parameters → Redistribution` **VERIFIED** `[root.c]`, `[attr]`:

| attribute | default | note |
|---|---|---|
| `Default Metric` | `Not Configured` | compound with `Bandwidth`, `Delay`, `Reliability`, `MTU`, `Load`, each also `Not Configured` |
| `Routing Protocols` | one child per source protocol | |
| … `Redistribution` | `Disabled` | per source protocol |
| … `Process Tag` | — | for OSPF / IS-IS sources: which process's routes to take |
| … `AS Number` | — | for an EIGRP source: which AS's routes to take |
| … `Metric` | compound, all five `Not Configured` | overrides `Default Metric` for this source |
| … `Redistribution Type` | — | BGP only |
| … `Route Map / Route Policy` | — | |
| … `Route Filter` | — | |

The help text states that if `Default Metric` is `Not Configured` **and** an individual protocol's
metric is set to use the default metric, redistribution does not happen for that protocol.
**VERIFIED** `[attr]`.

---

## 13. Failure and recovery

### 13.1 Node failure — `eigrp_as_down_node_process`

**VERIFIED** `[as.c]`, read in full:

```
if the eigrp_failure_recovery trace is active: print a major ODB message

num_summary = 0
while topology_table->num_destinations > num_summary:
    dest = remove topology_table->dest_lptr[num_summary]
    if dest is a manual or auto summary:
        put it back at the same index
        rte_dest = route_table->dest_lptr[num_summary]
        eigrp_summary_node_down_topo_routes_reset(dest)      # drop its component routes
        eigrp_summary_node_down_rte_routes_reset(rte_dest)
        num_summary++ ; continue

    rte_dest = remove route_table->dest_lptr[num_summary]
    route    = head of rte_dest->route_lptr
    Ip_Cmn_Rte_Table_Route_Delete(prefix, internal or external proc id depending on route)
    destroy dest ; destroy rte_dest
    topology_table->num_destinations-- ; route_table->num_destinations--

for each interface i, for each neighbour (removed from the TAIL):
    cancel its hold timer if valid ; destroy its address ; free it

if the route-table-size statistic is collected: write EIGRP AS.Routing Table Size
```

So a failed node keeps **only** its summary destinations (with empty route lists) and loses every
other destination, including its own connected networks, plus every neighbour. No message is sent.
**VERIFIED** `[as.c]`.

### 13.2 Node recovery — `eigrp_as_node_recover`

**VERIFIED** `[as.c]`, read in full:

```
if the eigrp_failure_recovery trace is active: print a major ODB message

for each interface i:
    ip_iface = ip interface[i]
    if eigrp_used:
        eigrp_intf_init(as, ip_iface, i, curr_metric_elements, ip table, primary address range)
        for each secondary address range: eigrp_intf_init(... that range)
    elif ip_iface is a loopback:
        build the interface-name → attribute-row lookup table once
            (ip_rte_proto_intf_attr_objid_table_build over the EIGRP Parameters subtree, which
             covers Interface Information, Loopback Interfaces and Tunnel Interfaces)
        if the IP interface's routing-protocol set contains IpC_Rte_Eigrp:
            row = lookup(ip_iface)
            if row is invalid or eigrp_intf_as_is_supported(as_id, row):
                eigrp_intf_init(... primary range)       # an invalid row means "use defaults"
    if eigrp_used:
        eigrp_as_hello_send(i, schedule_next = true)     # restart the periodic chain

eigrp_summary_init_complete(as, module)                  # rebuild the summary component lists
sort topology_table->dest_lptr and route_table->dest_lptr
if the route-table-size statistic is collected: write EIGRP AS.Routing Table Size
```

Note that a loopback has `eigrp_used == false` precisely so that no Hello is ever sent on it, which
is why it needs this separate re-initialisation path. **VERIFIED** `[as.c]` (the comment states that
intent and the code matches it).

Also note the `INIT` state's `EIGRP_START` condition has a second disjunct, `OPC_INTRPT_RECOVER &&
op_sim_time() > start_time`: a node that failed before its start time and recovers afterwards starts
EIGRP from the recovery interrupt instead of from the (never delivered) start interrupt. **VERIFIED**
`[as.c]`.

### 13.3 Link failure — `eigrp_down_link_process`

**VERIFIED** `[as.c]`, read in full:

```
if the eigrp_failure_recovery trace is active: print a major ODB message naming the interface
more_neighbors = eigrp_support_more_neighbors_exist(as, module, intf_index, nil)
                 #  nil means "treat the whole interface as gone"

for i in 0 .. ip_rte_num_subinterfaces_get(ip interface[intf_index]):
    eigrp_down_interface_process(intf_index + i, updated, dual, replied, delete, summary,
                                 more_neighbors)

if dual is non-empty:
    eigrp_support_active_destinations_exclude(updated, topology_table)
    #  a destination that went active while another neighbour was being processed must NOT
    #  appear in the triggered UPDATE; it will be advertised when DUAL completes
sort updated with eigrp_int_ptr_sort_proc
```

`eigrp_down_interface_process(intf_index, …)` **VERIFIED** `[as.c]`, read in full:

```
for each neighbour of this interface (removed from the HEAD until empty):
    eigrp_down_neighbor_process_many(neighbour, <updated or a temp list>, dual, replied,
                                     delete, summary, more_neighbors)
    #  the temp list is used once `updated` is non-empty and then merged into it with
    #  eigrp_integer_lists_merge, which drops duplicates
    cancel the neighbour's hold timer if valid

dest, topo_index = binary search for (intf_info->dest_net_addr, length(intf_info->intf_mask))
if dest == nil: fatal internal error
#  PORT: unreachable here, because down_link_process returns at once for an interface whose
#  eigrp_used is false -- the filter the reference applies in the root through conn_link_objid
#  (§3.4). It is kept for the genuinely inconsistent case: an EIGRP interface with no
#  connected destination.

if more_neighbors:
    dest->status = 'A'
    dest->fd = dest->best_cost = EIGRPC_INFINITE_METRIC
    route = head of dest->route_lptr
    route->advertised_cost = route->cost = route->delay = EIGRPC_INFINITE_METRIC
    Ip_Cmn_Rte_Table_Entry_Update(prefix, route->successor_addr, proto, port_info,
                                  (int) dest->best_cost, rte_dest)     # port_info UNINITIALISED
    dual += topo_index ; sort dual
else:
    route = head of dest->route_lptr ; route->cost = EIGRPC_INFINITE_METRIC
    eigrp_dual_computation_complete(dest, replied, updated, delete, topo_index)
```

So the **connected network** behind a failed link is itself put into DUAL when other neighbours
exist, on the reasoning that a LAN may still be reachable through another router. **VERIFIED**
`[as.c]` (the comment says exactly that).

`eigrp_down_neighbor_process_many(neighbour, …)` **VERIFIED** `[as.c]`, read in full:

```
for i over every topology destination:
    if dest is a manual or auto summary:                     continue   # handled by the summary pass
    if dest->fd == infinite and dest->status == 'P':         continue   # already unreachable
    if dest->status == 'A':
        eigrp_stuck_in_active_check(dest, neighbour, replied, updated, delete, i)   # §9.7
        continue
    rte_dest = route_table->dest_lptr[i]
    eigrp_down_route_process(dest, rte_dest, neighbour->address, &i, updated, dual,
                             replied, delete, summary, neighbour_exists)
```

`eigrp_down_route_process` is the per-destination worker. Its shape **VERIFIED** `[as.c]`, read in
full:

```
find the single route j whose successor_addr == neighbour address (there can be at most one)

if dest->route_count == 1 and neighbour_exists:
    dual += dest_index ; dest->status = 'A'
    dest->fd = dest->best_cost = infinite
    route.advertised_cost = route.cost = route.delay = infinite
    if route.successor_addr != IpI_Default_Addr:
        resolve port_info with ip_rte_addr_local_network(route.successor_addr, …)
        Ip_Cmn_Rte_Table_Entry_Update(prefix, route.successor_addr, proto, port_info,
                                      (int) best_cost, rte_dest)
elif dest->route_count == 1 and not neighbour_exists:
    eigrp_dual_computation_complete(dest, replied, updated, delete, *dest_index)
    (*dest_index)--                    # DUAL removed the destination; keep the caller's loop sane
else:
    remove route j from the topology list ; route_count--
    if j < successor_count:
        remove it from the route-table list ; route_count-- ; successor_count--
        if (traffic_share == Balanced or best_cost == route.cost)
           and route.successor_addr != IpI_Default_Addr:
            delete it from IP's FIB
        if j == 0:
            old_least_cost = route.cost ; best_route_removed = true
            summary += dest_index
    destroy the route

if best_route_removed:
    route = head of the topology list
    if successor_count > 0:
        least_cost_changed = (route.cost != old_least_cost)
    elif traffic_share == Balanced:
        successor_count++ ; insert route at the HEAD of the route-table list ; route_count++
        add it to IP's FIB (unless it is a redistributed route)
        least_cost_changed = true        # variance >= 1, so one successor means the cost moved
    else:                                # Minimum mode with no successors left
        least_cost_changed = true

    if least_cost_changed:
        updated += dest_index
        dest->best_cost = route.cost
        first = successor_count if traffic_share == Balanced else 0
        old_successor_count = successor_count
        for k = first .. route_count-1:
            r = topology list[k]
            if r.cost <= best_cost * variance:
                if k >= old_successor_count: append r to the route-table list ; route_count++
                if traffic_share == Balanced or r.cost <= best_cost:
                    successor_count++
                    add r to IP's FIB (unless redistributed)
```

Note this re-selection loop **does not break** when a route fails the variance test, unlike
`eigrp_successors_update`; it keeps scanning. Since the list is cost-ordered the outcome is the same,
only slower. **VERIFIED** `[as.c]`.

### 13.4 Link recovery — `eigrp_link_recovery_process`

**VERIFIED** `[as.c]`, read in full:

```
if the eigrp_failure_recovery trace is active: print a major ODB message
for i in 0 .. ip_rte_num_subinterfaces_get(ip interface[intf_index]), advancing intf_index:
    eigrp_network_recovery_process(intf_index, primary address range, updated)
    for each secondary address range:
        eigrp_network_recovery_process(intf_index, that range, updated)
```

and the caller (`eigrp_as_link_fail_rec`) then sends **one immediate Hello** on the recovered
interface with `schedule_next = false`, because the periodic chain was never interrupted.
**VERIFIED** `[as.c]`.

`eigrp_network_recovery_process(intf_index, addr_range, updated)` recreates the route to the
connected network: it recomputes the interface metric, **assigns it to `dest->fd` and
`dest->best_cost` unconditionally**, builds a route with `cost` = that metric and
`advertised_cost = 0`, inserts it at the **head** of the topology list and (when the destination is
not active) at the head of the route-table list, calls `eigrp_feasibility_check` if the destination
previously had a finite metric, adds an FIB entry for the route it just built and appends the
destination index — plus any summary index it changed — to `updated`. **VERIFIED** `[as.c]`, read
in full.

The head insert and the unconditional `best_cost`/`fd` assignment contradict the ascending-cost
invariant of §5.2 that every other DUAL step assumes: with a per-interface `Delay` or `Bandwidth`
override the recovered route can be far more expensive than a route DUAL found while the link was
down, and the destination is then left with an unordered route list, a `best_cost` that is not its
head route's cost, a `best_cost` above its own FD while passive, and a `successor_count` the FIB
does not match. *Port:* while the destination is **passive**, insert in cost order, lower `fd`
only if the recovered metric is lower, let `successors_update` recompute `best_cost` and the
successor set when the route lands at the head, and install the FIB entry only when the route is a
successor. While the destination is **active**, keep the head insert: route 0 of an active
destination is the stale pre-DUAL route by definition and DUAL completion drops it, which is what
the reference's own comment describes. `opnet_recovery_head_insert` restores the reference's
behaviour everywhere. Deviation 19.38.

One oddity: the FIB add on this path passes a **metric of 0**, not the recomputed cost. **VERIFIED**
`[as.c]` (the literal `0` in the `Eigrp_Support_Cmn_Rte_Table_Entry_Add` call). Deviation 19.18.

`eigrp_as_link_fail_rec` re-sorts both destination lists only on the recovery branch, because only
recovery inserts destinations. **VERIFIED** `[as.c]`.

### 13.5 Summary of what each failure event does

| event | neighbours | connected network | other destinations | messages sent |
|---|---|---|---|---|
| hold timer expiry on interface *i* | every stale neighbour of *i* removed | untouched | re-successor or go active | delayed replies, triggered updates, queries |
| link failure on interface *i* | **all** neighbours of *i* and of its sub-interfaces removed | goes active (or DUAL completes immediately if no other neighbour) | re-successor or go active | delayed replies, triggered updates, queries |
| link recovery on interface *i* | none added (a Hello is sent) | reinstalled with a fresh metric | untouched | one Hello, then triggered updates |
| node failure | all removed everywhere | deleted | deleted; summaries kept but emptied | none |
| node recovery | none (Hellos sent on every EIGRP interface) | reinstalled | start from empty | Hellos only; peers' Hellos then trigger full updates |

**VERIFIED** `[as.c]`, all rows, from the functions above.

---

## 14. Packet formats, field by field

### 14.1 `eigrp_message` — the one and only EIGRP packet format

Five fields, in this order. Sizes are what the format file declares; the two `structure` fields are
declared as **0 bits** and the real payload size is carried by the packet's *bulk size* instead.
**VERIFIED** `[pk]` (`eigrp/eigrp_message.pk.m`, decoded field by field with `strings -t d` and
`xxd`).

| # | field name | type | size (bits) | set on | contents |
|---|---|---|---|---|---|
| 1 | `Opcode` | integer, signed, big endian | **8** | every message | 1 Update, 3 Query, 4 Reply, 5 Hello |
| 2 | `AS` | integer, signed, big endian | **32** | every message | the AS number of the sending process |
| 3 | `header` | information, signed, big endian | **120** | never read or written | stands in for the EIGRP header fields the model does not simulate: flags (32), sequence (32), ack (32), version (8), checksum (16) = 120 bits exactly |
| 4 | `Parameters TLV` | structure | **0** | Hello only | one `EigrpT_Parameters_Tlv`; the packet's bulk size is set to 96 |
| 5 | `Route TLVs` | structure | **0** | Update / Query / Reply | a `List*` of `EigrpT_Route_Tlv`; the bulk size is set to `tlv_count × 224` |

Header total = 8 + 32 + 120 = **160 bits = 20 bytes** = `EIGRPC_PACKET_HEADER_SIZE`, which matches
the real EIGRP header length. **VERIFIED** `[pk]` + `[as.h]`.

Resulting packet sizes **VERIFIED** `[msg.c]`, `[as.c]`:

| message | total size |
|---|---|
| Hello | 160 + 96 = **256 bits = 32 bytes** |
| Update / Query / Reply with *n* route TLVs | 160 + 224·*n* bits = 20 + 28·*n* bytes |

An IP header of up to `EIGRPC_MAX_IP_HEADER_SIZE` = 32 bytes is assumed on top when the sender
decides how many TLVs fit (§14.4).

Only the **two structure fields** get print procedures, and they are registered at log-init time:
`op_pk_format_print_proc_set("eigrp_message", "Parameters TLV", eigrp_pkt_parameter_tlv_print)` and
the same for `"Route TLVs"` with `eigrp_pkt_route_tlvs_print`. A third function,
`eigrp_pkt_field_opcode_print`, which would render 1/3/4/5 as `Update` / `Query` / `Reply` /
`Hello`, is declared in `[log.c]`'s header and defined in `[log.c]` but is **never registered and
never called** — the `Opcode` field prints as a plain integer. **VERIFIED** `[log.c]`,
`eigrp_notif_log_support.h`, and a `grep` over the whole suite finding only the declaration and the
definition; the `.pk.m` field record names no print procedure either.

### 14.2 The TLVs

`EigrpT_Parameters_Tlv` — type `0x0001`, declared length **96 bits**. **VERIFIED** `[eigrp.h]`,
`[msg.c]`:

| field | type | meaning |
|---|---|---|
| `type` | `int` | always 0x0001 |
| `length` | `int` | always 96 |
| `value` | `double` | the sending interface's `hold_time`, in seconds |

That is the whole TLV: **K1..K5 are not carried**, because the model treats them as a global
per-process configuration rather than a negotiated parameter, so there is no K-value mismatch check
and two routers with different K values will happily peer and compute different metrics. The model
says so in the header comment. **VERIFIED** `[eigrp.h]`, `[msg.c]`. Deviation 19.19.

`EigrpT_Route_Tlv` — type `0x0102`, declared length **224 bits** (28 bytes), used for internal *and*
external routes. **VERIFIED** `[eigrp.h]`, `[msg.c]`:

| field | type | on the wire? | meaning |
|---|---|---|---|
| `type` | `int` | yes | always 0x0102 |
| `length` | `int` | yes | always 224 |
| `hopcount` | `int` | yes | hops to the destination from the sender |
| `prefix_length` | `int` | yes | the destination's prefix length, **not** a mask |
| `delay` | `double` | yes | accumulated delay, units of 10 µs |
| `bandwidth` | `double` | yes | **inverse** normalised bandwidth (`1e7 / kbit_per_s`), see §7 |
| `mtu` | `double` | yes | minimum MTU along the path |
| `reliability` | `double` | yes | minimum reliability, 0…255 |
| `load` | `double` | yes | maximum load, 0…255 (256 = infinite) |
| `next_hop` | `IpT_Address` | yes | **the sending interface's own address** (never 0.0.0.0) |
| `destination` | `IpT_Address` | yes | the destination network |
| `cost` | `double` | **no** (modelling shortcut) | the sender's own composite metric, so the receiver need not recompute it; the header is explicit that the real TLV has no such field and that carrying it leaves the declared TLV size alone |
| `ext_data_ptr` | `EigrpT_External_Data*` | **no** (modelling shortcut) | nil for an internal route; §12.2 |

`eigrp_internal_route_tlv_create(rte_dest, route, intf_address)` fills it **VERIFIED** `[msg.c]`:
`next_hop` = the outgoing interface's address; `delay`, `bandwidth`, `mtu`, `hopcount`,
`reliability`, `load` copied straight from the route; `prefix_length` and `destination` from the
route-table destination; `cost` = the route's own `cost`; `ext_data` attached only when the route has
it **and** the destination is not a manual summary.

The infinite-metric reply TLV, built by `eigrp_msg_reply_unreach_dest_tlv_add`, which pops the
query's unreachable-TLV list from its **tail** and appends each answer at the tail of the outgoing
list — so the unreachable answers appear in a Reply in the **reverse** of the order the Query listed
them in, after all the answers for prefixes we do know. **VERIFIED** `[msg.c]`, read in full:

| field | value |
|---|---|
| `type` / `length` | 0x0102 / 224 |
| `next_hop` | the replying interface's address |
| `delay`, `bandwidth`, `mtu`, `reliability` | 0.0 |
| `hopcount` | 0 |
| `load` | **256.0** (the infinity marker, §7.1) |
| `prefix_length`, `destination` | copied from the query's TLV |
| `cost` | `EIGRPC_INFINITE_METRIC` |
| `ext_data_ptr` | nil |

The same shape is used for the "route withdrawn" TLV produced inside `eigrp_message_send` when a
destination has an empty route list and the message is an Update or a Reply, except that it is built
from a temporary `EigrpT_Route` with `successor_addr = IPC_ADDR_INVALID`,
`cost = advertised_cost = EIGRPC_INFINITE_METRIC`, `load = 256`, `reliability = 0` and
`connected = false`. **VERIFIED** `[as.c]`.

TLV lifetime: `op_pk_nfd_set(pkt, "Route TLVs", list, eigrp_tlvs_lptr_copy_create,
eigrp_tlvs_lptr_destroy, size)` installs the list with a deep copy constructor and a destructor, so
each packet carries its own copy of every TLV. The TLVs themselves come from a pool-memory
allocator (`op_prg_pmo_define("EIGRP TLV", sizeof(EigrpT_Route_Tlv), 50)`). **VERIFIED** `[msg.c]`.

### 14.3 `igrp_message` (for completeness)

Three fields. **VERIFIED** `[igrp]` (`igrp/igrp_message.pk.m`, decoded the same way):

| # | field | type | size (bits) | contents |
|---|---|---|---|---|
| 1 | `command` | integer, signed, big endian | **4** | update / request opcode |
| 2 | `header` | information | **92** | the IGRP header fields not modelled |
| 3 | `routing information` | structure | **0** | a list of `IgrpT_Rte_Update` |

Total header = 4 + 92 = **96 bits = 12 bytes**, which is the real IGRP header length.
`IgrpT_Rte_Update` carries `dest_net_addr`, `delay`, `bandwidth`, `mtu`, `reliability`, `load`,
`hopcount` — the same five metric components plus hop count, with the same accumulation semantics as
EIGRP's TLV and **no** ×256 scaling. **VERIFIED** `[igrp]`, `[met.c]`.

### 14.4 Message assembly and fragmentation across MTU

`eigrp_message_send(neighbour, intf_info, intf_index, dests, unreach_tlvs, type, all_routes)`
**VERIFIED** `[as.c]`, read in full:

```
pkt = new "eigrp_message" ; pkt["Opcode"] = type ; pkt["AS"] = as_id
tlvs = [] ; tlv_count = 0
available = intf_info->mtu*8 - EIGRPC_MAX_IP_HEADER_SIZE*8 - EIGRPC_PACKET_HEADER_SIZE
#          = mtu*8 - 256 - 160 bits

i = 0 ; j = 0 ; size = len(dests) if dests else 0
while i < route_table->num_destinations and (j < size or all_routes):
    if all_routes:
        if i >= len(route_table->dest_lptr): i++ ; continue
        dest = route_table->dest_lptr[i] ; i++
    else:
        dest = route_table->dest_lptr[ dests[j] ] ; j++        # note: i is NOT advanced here

    if an OUTBOUND filter (interface pre_filter_out, then process pre_filter_out) rejects it:
        log under eigrp_acl ; continue
    if type == UPDATE and not eigrp_summary_dest_advertise(as, module, dest, intf_info->intf_addr):
        continue
    if dests was given and dest has no routes and type in {REPLY, UPDATE}:
        send_infinite_route = true

    pick the route: the HEAD of dest->route_lptr, which is an EigrpT_Route for a
        Summary_None / Summarized_Addr destination and an EigrpT_Summary_Route otherwise
        (then its .route_ptr is used)
    tlv = eigrp_internal_route_tlv_create(dest, route, intf_info->intf_addr)
    eigrp_offsets_apply(tlv, intf_info, Out)
    append tlv to tlvs ; tlv_count++ ; available -= 224

    if available - 224 < 0:                 # no room for one more TLV
        pkt["Route TLVs"] = tlvs ; op_pk_bulk_size_set(pkt, tlv_count*224)
        send pkt unicast to neighbour->address out of intf_index ; num_msg_sent++
        if more destinations remain: start a new pkt and a new tlvs list
        else:                              pkt = nil
        tlv_count = 0 ; available = mtu*8 - 256 - 160

if unreach_tlvs given:
    eigrp_msg_reply_unreach_dest_tlv_add(unreach_tlvs, tlvs, intf_info->intf_addr)
    tlv_count += len(unreach_tlvs)

if tlv_count != 0:
    pkt["Route TLVs"] = tlvs ; op_pk_bulk_size_set(pkt, tlv_count*224)
    send pkt unicast ; num_msg_sent++
elif pkt != nil:
    destroy pkt
return num_msg_sent
```

Two bugs an implementation should not copy:

- in the `dests`-driven branch the loop counter `i` is never advanced, so the `while` condition
  depends on `j` alone. That is harmless only because `j` always advances. **VERIFIED** `[as.c]`.
  Deviation 19.20.
- when a continuation packet is **not** created (the last destination exactly filled a packet), the
  trailing `unreach_tlvs` block can append TLVs to a freshly-created-but-unassigned `tlvs` list and
  then set them on a nil packet. **VERIFIED** `[as.c]` by inspection of the two branches.
  Deviation 19.21. In practice `unreach_tlvs` is only passed on the reply path, which carries few
  TLVs.

With the usual Ethernet MTU of 1500 bytes the per-packet TLV capacity is
`floor((1500·8 − 256 − 160) / 224) = floor(11584 / 224) = 51` TLVs — and because the test is
"is there room for one *more*", a message is emitted as soon as the 51st TLV has been added.
**VERIFIED** by arithmetic on the verified constants.

### 14.5 Sending — `eigrp_pk_send`

**VERIFIED** `[as.c]`:

```
pk_size = op_pk_total_size_get(pkt)
write EIGRP AS.Traffic Sent (bits/sec)    = pk_size, then 0        (if the handle is valid)
write EIGRP AS.Traffic Sent (packets/sec) = 1,       then 0        (if the handle is valid)
write EIGRP.Traffic Sent (bits/sec)       = pk_size, then 0        (always)
write EIGRP.Traffic Sent (packets/sec)    = 1,       then 0        (always)
write global EIGRP.Traffic Sent (bits/sec)= pk_size, then 0        (always)

net_ici["dest_addr"] = rem_addr
if multicast: net_ici["multicast_major_port"] = intf_index
else:         net_ici["out_intf_index"]       = intf_index
op_ici_install(net_ici)
op_pk_send_forced(pkt, EIGRPC_OUTSTRM = 0)
net_ici["multicast_major_port"] = IPC_INTF_INDEX_INVALID
net_ici["out_intf_index"]       = IPC_INTF_INDEX_INVALID
```

Note `op_pk_send_forced`: EIGRP hands the packet to IP **synchronously**, within the same event, and
the single ICI is reused for every packet, which is why the two interface fields are reset after each
send. **VERIFIED** `[as.c]`.

---

## 15. ICIs

EIGRP defines **no ICI format of its own**: `find ~/opnet_std/std -name 'eigrp*.ic.m'` returns
nothing. It uses two of IP's and one of the common route table's. **VERIFIED** directory listing of
`~/opnet_std/std/eigrp/`, `[as.c]`, `[root.c]`.

### 15.1 `ip_encap_req_v4` — EIGRP → IP (created once in `INIT`, reused)

Fields EIGRP sets **VERIFIED** `[as.c]`; the full field list is **VERIFIED** `ip/ip_encap_req_v4.ic.m`.
The table below groups the two interface-index attributes together for reading; the file's own order
is `connection_class`, `dest_addr`, `multicast_major_port`, `Type of Service`, `src_addr`,
`RSVP Packet Route Info`, `multicast_minor_port`, `TTL`, `ECN`, `out_intf_index`, `version`,
`src_mac_addr`, `vrf_index`. The order is what a declaration of this ICI must follow (§15.2's table
is already in the file's order); getting it wrong is what sim/docs/validation.md section 24
measured.

| field | type | default | EIGRP sets it to |
|---|---|---|---|
| `connection_class` | integer | 0 | `CONNECTION_CLASS_1` = 1, once, in `INIT` |
| `dest_addr` | integer | — | `224.0.0.10` for a Hello, the neighbour's address otherwise |
| `multicast_major_port` | integer | — | the outgoing interface index, **multicast only**; reset to `IPC_INTF_INDEX_INVALID` after each send |
| `out_intf_index` | integer | −50 | the outgoing interface index, **unicast only**; reset to `IPC_INTF_INDEX_INVALID` after each send |
| `Type of Service` | integer | 0 | not set |
| `src_addr` | integer | −16843010 | not set |
| `RSVP Packet Route Info` | structure | `OPC_NIL` | not set |
| `multicast_minor_port` | integer | 0 | not set |
| `TTL` | integer | 32 | not set |
| `ECN` | integer | 0 | not set |
| `version` | integer | 4 | not set |
| `src_mac_addr` | integer | −1 | not set |
| `vrf_index` | integer | −1 | not set |

### 15.2 `ip_encap_ind_v4` — IP → EIGRP (arrives with every received packet)

Full field list **VERIFIED** `ip/ip_encap_ind_v4.ic.m`; the ones EIGRP reads are marked.

| field | type | default | EIGRP reads it? |
|---|---|---|---|
| `src_addr` | integer | — | **yes** — the neighbour's address |
| `interface_received` | integer | — | **yes** — resolved to the EIGRP interface index |
| `iface_mtu` | integer | — | **yes** — into `curr_metric_elements.interface_mtu` |
| `iface_reliability` | double | — | **yes** — ×255 into `curr_metric_elements.interface_reliability` |
| `iface_load` | double | — | **yes** — `floor(load/iface_speed × 255)` into `curr_metric_elements.interface_load` |
| `iface_speed` | double | — | **yes** — the divisor for the load scaling |
| `Type of Service` | integer | 0 | no |
| `dest_addr` | integer | — | no |
| `major_port_received` | integer | — | no |
| `minor_port_received` | integer | — | no |
| `congestion_experienced` | integer | 0 | no |
| `incoming_intf_index` | integer | −50 | no |
| `vrf_index` | integer | −1 | no |

The ICI is destroyed by the child after the metric update. The root destroys it on its own discard
path (a packet for an unsupported AS). The child's two discard paths — the receiving interface is
not in this AS's table, or it is but does not run EIGRP — destroy the packet with
`eigrp_destroy_pkt` and **leak the ICI** (§4.1). **VERIFIED** `[as.c]`, `[root.c]`, `[msg.c]`.

### 15.3 The redistribution ICI

A process interrupt with code `IPC_EXT_RTE_REMOTE_INTRPT_CODE` carries an ICI with one attribute
EIGRP reads, `redist info`, a pointer to an `IpT_Redist_Ici_Info` holding the common-route-table
entry and the redistribution type. The ICI format itself belongs to IP (`ip/ip_ext_route.ic.m`).
**VERIFIED** `[as.c]`; **UNVERIFIED** the exact field list of `ip_ext_route.ic.m`, which I did not
decode.

### 15.4 `igrp_timer` (for completeness)

IGRP's only ICI, two integer fields, both defaulting to −1: `dest_index`, `route_index`.
**VERIFIED** `[igrp]` (`igrp/igrp_timer.ic.m` is small enough to read as plain text).

---

## 16. Attributes and defaults

### 16.1 The attribute tree

The `eigrp` module carries one compound attribute, promoted into the node model as
`IP Routing Protocols → EIGRP Parameters`. Structure **VERIFIED** `[attr]`, `[root.c]`:

```
EIGRP Parameters
├── Process Parameters                      (table, one row per EIGRP process)
│   ├── Process ID                          default 1
│   └── Process Parameters                  (table, one row per address family)
│       ├── Address Family                  default "IPv4 - Any"; also "IPv4 - Unicast"
│       ├── VRF Name                        default "None"
│       └── Address Family Parameters       (one row)
│           ├── Network Information         default "None"   (table; does NOT affect simulation)
│           │   └── Network                 "<addr> <mask>", mask optional
│           ├── Router ID                   default "Auto Assigned"
│           ├── Start Time                  default "constant (5)" secs
│           ├── Autonomous System           default "Same as Process ID"  (sentinel −1)
│           ├── Auto Summary                default "Enabled"
│           ├── Active Time                 default "Disabled", unit Minutes (does NOT affect sim)
│           ├── Variance                    default 1; symbols 1, 2, 3
│           ├── Traffic Share               default "Balanced"; also "Minimum"
│           ├── Passive Interfaces           default "None"   (table of Interface Name)
│           ├── Multipath Routes Threshold  default "Unlimited" (does NOT affect sim)
│           ├── Metric Parameters           default "Default"  (one row)
│           │   ├── Holddown                default "Disabled" (does NOT affect sim)
│           │   ├── Maximum Hops            (does NOT affect sim)
│           │   ├── Type of Service         (does NOT affect sim; Cisco requires 0)
│           │   ├── K1                      default 1
│           │   ├── K2                      default 0
│           │   ├── K3                      default 1
│           │   ├── K4                      default 0
│           │   └── K5                      default 0
│           ├── Neighbors                   default "None"   (table; does NOT affect sim)
│           │   ├── IP Address              default "Specify..."
│           │   ├── Interface               default "Specify..."
│           │   └── Stub                    default "Enabled"  (does NOT affect sim)
│           ├── Stub                        default "Disabled" (does NOT affect sim; §19.25)
│           ├── Default Information         default "Not Configured" (not read by any code)
│           ├── Redistribution              default "Disabled"  (§12.5)
│           ├── Administrative Weight (Internal)  default 90
│           ├── Administrative Weight (External)  default 170
│           ├── Administrative Weight (Prefix)    default "None"
│           ├── Route Filters               default "None"
│           └── Offset Lists                default "None"
│               └── per row: Access List, Direction, Offset
├── Interface Information                   (table, one row per interface)
│   ├── Name                                read-only (does NOT affect sim)
│   ├── Status                              read-only, default "Disabled"; set from IP's
│   │                                        per-interface routing-protocol list
│   ├── Hello Interval                      per-AS table; default 5.0 s
│   ├── Hold Time                           per-AS table; default "3 Hello Times" (sentinel −1)
│   ├── Bandwidth Percent                   per-AS table (does NOT affect sim)
│   ├── Split Horizon                       per-AS table; default "Enabled"
│   ├── Summary Addresses                   default "None"; per row AS, Address, Mask
│   │                                        (Mask symbols 255.255.255.0 / 255.255.0.0 / 255.0.0.0)
│   ├── Authentication                      per-AS table, default "Disabled" (does NOT affect sim)
│   │   ├── Mode                            default "None"; only "MD5" otherwise
│   │   └── Key Chain                       default "None"
│   ├── AS(es)                              which ASes send updates on this interface
│   ├── Route Filters                       default "None" (Send Filter / Receive Filter)
│   ├── Offset Lists                        default "None"
│   ├── Next Hop Self                       per-AS table, default "Enabled" (does NOT affect sim)
│   ├── Subinterface Information            default "None" (same shape as this row)
│   └── Aggregate Interfaces                default "None" (same shape, with its own
│                                            Subinterface Information)
├── Loopback Interfaces                     (same shape as Interface Information)
└── Tunnel Interfaces                       (same shape as Interface Information)
```

The names the code actually reads are exactly these 51, and nothing else — **VERIFIED** by
extracting every string literal from every `op_ima_obj_attr_get*` call in `[root.c]` and `[as.c]`:
`process model`, `EIGRP Parameters`, `Process Parameters`, `Process ID`,
`Address Family Parameters`, `VRF Name`, `Start Time`, `Autonomous System`, `Router ID`, `Variance`,
`Administrative Weight (Internal)`, `Administrative Weight (External)`, `Metric Parameters`,
`K1`…`K5`, `Route Filters`, `Route Filter`, `Offset Lists`, `Access List`, `Direction`, `Offset`,
`Auto Summary`, `Traffic Share`, `Passive Interfaces`, `Interface Name`, `Interface Information`,
`Name`, `Hello Interval`, `Hold Time`, `Split Horizon`, `Summary Addresses`, `Address`, `Mask`,
`AS`, `AS(es)`, `AS Number`, `Redistribution`, `Redistribution Type`, `Default Metric`, `Metric`,
`Bandwidth`, `Delay`, `Reliability`, `Load`, `MTU`, `Process Tag`,
`Route Map / Route Policy`, `Routing Protocols`.

Everything else in the tree is configuration the model stores nowhere: `Address Family`,
`Network Information`, `Active Time`, `Multipath Routes Threshold`, `Holddown`, `Maximum Hops`,
`Type of Service`, `Neighbors` (and its `IP Address`, `Interface`, `Stub`), the process-level `Stub`,
`Default Information`, `Bandwidth Percent`, `Authentication` (and its `Mode` and `Key Chain`),
`Next Hop Self`, `Status`, and the `Subinterface Information` / `Aggregate Interfaces` tables.
`Administrative Weight (Prefix)` is read indirectly, by
`ip_rte_support_per_prefix_admin_weights_parse`, which is handed the address-family objid. Its two
columns are an address and a **wildcard mask**, i.e. a row names a set of prefixes rather than one
prefix, and its documentation asks for the rows to be ordered by increasing specificity, because
where two rows overlap the later one takes effect. So the matching rule is containment in
configured order, last match wins -- not an exact match, and not longest-prefix-first.
**VERIFIED** `[attr]` (the row's column names and the ordering note are in the attribute's own
records). *Port:* containment in configured order over a list of
`(prefix, weight)`; the non-contiguous wildcard form is not modelled (§10.3).

Every default above is **VERIFIED** `[attr]`: the string defaults are readable with `strings`, and
`Hello Interval`'s numeric default was decoded by hand as the IEEE-754 big-endian double
`0x4014000000000000` = 5.0 alongside its display string `5.0`. The "does NOT affect simulation
behaviour" notes are the attributes' own help text, also **VERIFIED** `[attr]`.

### 16.2 How the per-AS interface attributes are resolved

`Hello Interval`, `Hold Time`, `Bandwidth Percent` and `Split Horizon` are each a *table indexed by
AS number*, so one interface can serve several ASes with different timers.
`eigrp_row_for_as_get(compound, as_id)` finds the row whose `AS` matches. **VERIFIED** `[root.c]`.

Fallbacks, in `eigrp_intf_info_read` **VERIFIED** `[root.c]`:

| situation | result |
|---|---|
| the whole `Interface Information` row is missing (`OPC_OBJID_INVALID`) | `hello_period` = 5, `hold_time` = 15, `split_hor_flag` = true, empty filter and offset tables, and the "interface table attribute" log is written |
| the row exists but has no sub-row for this AS (`Hello Interval`) | `hello_period` = 5, and the "no configuration for this AS" log is written with `EigrpC_Attr_Hello_Int` |
| the row exists but has no sub-row for this AS (`Hold Time`) | `hold_time` = 3 × `hello_period`, and the same log is written — **also with `EigrpC_Attr_Hello_Int`, not `EigrpC_Attr_Hold_Time`** (a copy-paste defect; `EigrpC_Attr_Hold_Time` is never used) |
| `Hold Time` is the symbol `3 Hello Times` (value −1) | `hold_time` = 3 × `hello_period` |
| `hello_period >= hold_time` | the "hello interval is not smaller than the hold time" log is written; **the values are not corrected** |
| the row exists but has no sub-row for this AS (`Split Horizon`) | `split_hor_flag` = true, and the "no configuration for this AS" log is written with `EigrpC_Attr_Split_Hor` |
| a loopback interface | `eigrp_used` = false and `delay` = `EIGRPC_LOOPBACK_IFACE_DELAY` = 500, before any of the above |

**VERIFIED** `[root.c]`, `[log.c]` (the enum `EigrpT_Attr` has all three values but only two are
ever passed).

Two consequences an implementer must keep: the three lookups are **independent** -- an AS can have
a `Hello Interval` row and no `Hold Time` row, and then only the hold time falls back and only its
log entry is written -- and the `hello_period >= hold_time` comparison is made **after** both
fallbacks, so a fallback value that violates it is reported too. `AS(es)` is a different attribute
(which ASes send updates on this interface, used for `eigrp_used`) and takes no part in resolving
these three. *Port:* `IfaceConfig` carries the three tables as `(AS number, value)` lists, each
resolved on its own in `resolve_iface`; an empty list means the row's single value applies to every
AS of the interface.

Interface **delay** is not an EIGRP attribute at all: it is read from the IP interface's
`user_metrics->delay`, and when that is `-1.0` ("Default") it comes from the delay table of §7.5.
**VERIFIED** `[root.c]`.

Passive interfaces: `eigrp_passive_ifaces_read` walks `Passive Interfaces` and, for each named
interface it can resolve, sets `hello_period = EIGRP_PASSIVE_IFACE`. An unresolvable name produces
the "invalid passive interface name" log with the row number. **VERIFIED** `[root.c]`, `[log.c]`.

### 16.3 Simulation attributes

**VERIFIED** `[root.c]`, `[met.c]`, `[log.c]`:

| simulation attribute | type | default when absent | effect |
|---|---|---|---|
| `EIGRP Sim Efficiency` | integer | **1 (enabled)** | 0 disables it and sets the stop time to `+inf`; anything else enables it |
| `EIGRP Stop Time` | double | **365 s** | when efficiency is enabled, all EIGRP activity ceases at this time; forced up to `latest_start_time + 125` if lower, with a log entry |
| `EIGRP Metric Component Specification File` | string | `eigrp_metric_compute_support` | the GDF file of §7.5 |
| `EIGRP Configuration Log Message Limit` | integer | 64 | cap on configuration-category log entries |
| `EIGRP Protocol Log Message Limit` | integer | 128 | read but never used for a handle |
| `EIGRP Results Log Message Limit` | integer | 128 | cap on results-category log entries |
| `EIGRP Low-Level Log Message Limit` | integer | 32 | read but never used for a handle |
| `IP Routing Table Export/Import` | — (IP's) | — | `Import` sends the root to the `IMPORT` state |

Two defects in the limit handling, **VERIFIED** `[log.c]`: each of the four limits is guarded by an
`op_ima_sim_attr_exists` call on its own attribute name, but the `op_ima_sim_attr_get` for the
*results* and the *low-level* limits reads `EIGRPC_CONF_LOG_LIMIT` instead of its own name — so
setting `EIGRP Results Log Message Limit` enables the read but the value that lands in the results
handle comes from `EIGRP Configuration Log Message Limit`; and the protocol and low-level limits,
whose reads are otherwise correct and incorrect respectively, are never passed to any log handle at
all.

**The single most important default for anyone comparing against OPNET**: with simulation efficiency
left at its default, **EIGRP goes completely silent at t = 365 s** (or at `latest_start_time + 125`,
whichever is later). A run longer than that has no EIGRP traffic after that point and no reaction to
any later failure. Our port must expose the same switch and the same default, or every traffic
statistic will diverge. **VERIFIED** `[root.c]`.

---

## 17. Statistics

All names are **VERIFIED** `[root.c]` (six `op_stat_reg` calls) and `[root.c]`
`eigrp_as_stat_register` (five more). Rate statistics are written as a sample followed by a zero at
the same simulation time, which is OPNET's convention for a rate collector.

### 17.1 Node-level and global (registered by the root)

| name | scope | units | written when |
|---|---|---|---|
| `EIGRP.Traffic Sent (bits/sec)` | local (per node) | bits | every packet the node sends, in `eigrp_pk_send` |
| `EIGRP.Traffic Sent (packets/sec)` | local | packets | same |
| `EIGRP.Traffic Sent (bits/sec)` | **global** | bits | same |
| `EIGRP.Traffic Received (bits/sec)` | local | bits | every EIGRP packet the node receives, in `eigrp_pkt_to_as_process_forward`, **including packets for an unsupported AS** |
| `EIGRP.Traffic Received (packets/sec)` | local | packets | same |
| `EIGRP.Traffic Received (bits/sec)` | **global** | bits | same |

### 17.2 Per-AS (registered by the root, written by the child)

Each is registered with the AS's array index as the statistic index, and renamed with
`op_stat_rename` to the *bare* statistic name plus the AS id, **without** the `EIGRP AS.` group
prefix — e.g. a handle registered as `EIGRP AS.Traffic Sent (bits/sec)` is renamed
`Traffic Sent (bits/sec) [AS 100]`, and the routing-table-size handle becomes
`Routing Table Size [AS 100]`. **VERIFIED** `[root.c]` (the five `sprintf` format strings). Registration is skipped when the index is outside the
statistic's declared dimension size (queried with `op_stat_dim_size_get`), which is why every write
is guarded by `op_stat_valid`.

| name | index | units | written when |
|---|---|---|---|
| `EIGRP AS.Traffic Sent (bits/sec)` | AS index | bits | every packet this AS sends |
| `EIGRP AS.Traffic Sent (packets/sec)` | AS index | packets | same |
| `EIGRP AS.Traffic Received (bits/sec)` | AS index | bits | every packet accepted on an EIGRP interface of this AS |
| `EIGRP AS.Traffic Received (packets/sec)` | AS index | packets | same |
| `EIGRP AS.Routing Table Size` | AS index | routes | at the end of `eigrp_as_update_process`, `_query_process`, `_reply_process`, `_neighbor_down_process`, `_link_fail_rec`, `_node_recover`, `_down_node_process` — **only if the statistic is being collected**, because `eigrp_route_table_size_get` is expensive |

Note the AS receive dimension is queried twice from the *bits* statistic
(`op_stat_dim_size_get("EIGRP AS.Traffic Received (bits/sec)")` is used for both the bits and the
packets handle). **VERIFIED** `[root.c]`. Harmless unless the two dimensions differ.

`eigrp_route_table_size_get(route_table)` counts **routes, not destinations**, and makes two
exclusions its own comments state, **VERIFIED** `[tbl.c]`, read in full:

```
size = 0
for each route-table destination:
    if summary_status is Summary_Manual_Addr or Summary_Auto_Addr: continue   # "If there is a
                                                                             #  summary entry, it
                                                                             #  is not counted"
    for j in 0 .. dest->route_count:                       # the installed successors
        if route[j]->cost != EIGRPC_INFINITE_METRIC: size += 1
return size
```

Both exclusions bite under the defaults: every summary entry carries one route of
`EIGRPC_INFINITE_METRIC` (§11.4, §11.5) and `Auto Summary` is enabled, so on a class-boundary
router the statistic would otherwise be too high by the number of summary entries; and a
destination driven active by a failure keeps route 0 installed with an infinite cost (19.5), which
is not a route to anywhere.

### 17.3 Convergence statistics

Registered through `oms_routing_convergence_register(OmsC_Protocol_EIGRP, node, …)` with two name
sets **VERIFIED** `[root.c]`:

| name | scope |
|---|---|
| `EIGRP.Router Convergence Duration` | per node |
| `EIGRP.Router Convergence Activity` | per node |
| `EIGRP.Network Convergence Duration` | parent / network-wide |
| `EIGRP.Network Convergence Activity` | parent / network-wide |

`oms_routing_convergence_event_trigger(OmsC_Protocol_EIGRP, handle, now, nil)` is called from exactly
two places, both of which mean "the route table is about to change": `eigrp_neighbor_add` (a new
neighbour was discovered) and `eigrp_messages_to_neighbors_send` (we are about to send triggered
updates or queries, which only happens after a table change). EIGRP passes no convergence *reason*.
**VERIFIED** `[as.c]`.

That the trigger sits inside `eigrp_messages_to_neighbors_send` means a **query** burst also counts
as convergence activity, and a change that produces no message at all does not. Reproduce the call
sites exactly or the convergence curves will not match. **VERIFIED** `[as.c]`.

*Port:* the two call sites are reproduced and the four names are registered directly, because the
shared `oms_routing_convergence` module does not exist here. A Duration sample is the *length* of a
convergence interval, and nothing in this port delimits one, so the two Duration series are
registered and never written — deliberately empty rather than carrying a number no reader could
use. The two Activity series carry the trigger itself (1.0 per event), and
`ModuleMemory::convergence_events` counts them.

### 17.4 Simulation-report (OT) export

`eigrp_ot_rte_table_export(route_table, iprmd, node_name, code, as_number)` writes the EIGRP route
table into the simulation report when that is configured, and `eigrp_rte_table_to_ot_export` schedules
the calls. The route-table print functions (`eigrp_route_table_print`,
`eigrp_route_table_entry_print`, `eigrp_topology_table_print`, `eigrp_neighbors_print`) exist for ODB
and for the report. **VERIFIED** `[ot.h]`, `[tbl.h]`, `[root.c]`. **UNVERIFIED** in detail — this is
a reporting feature our port replaces with its own results files.

---

## 18. Log messages, traces and ODB

### 18.1 Log handles

`eigrp_notification_log_init()` creates four handles, once per simulation. **VERIFIED** `[log.c]`:

| handle | category | class | subclass | limit |
|---|---|---|---|---|
| `eigrp_attr_setting_log_handle` | Configuration | `EIGRP` | `Attribute Settings` | `EIGRP Configuration Log Message Limit`, default 64 |
| `eigrp_conf_log_handle` | Configuration | `EIGRP` | `Neighbor Modules` | same |
| `eigrp_results_log_handle` | Results | `EIGRP` | `Performance` | `EIGRP Results Log Message Limit`, default 128 |
| `eigrp_route_import_log_handle` | Configuration | `EIGRP` | `Routing Table` | configuration limit |

The same function registers the **two** packet structure print procedures (§14.1). **VERIFIED**
`[log.c]`.

There is a **fifth** log, and it is not one of these four and not created here:
`eigrp_as_intf_mismatch_log_write` lives in `[as.c]`, not in `[log.c]`, and lazily creates its own
`OmsT_Log_Handle` (an `oms` log with a header, a footer, and one appended row per occurrence giving
the node that received the packet, the interface it arrived on, and the AS number the packet
carried). **VERIFIED** `[as.c]`.

### 18.2 The log writers

Only **two** of them are `static`-guarded by a `log_displayed` flag and therefore appear at most
once per simulation: `eigrp_sim_eff_log_write` and
`eigrp_msg_rcvd_from_unknown_neighbor_log_write`. Every other writer in `[log.c]` writes an entry
on **every** call, and is capped only by its handle's message limit (§16.3).
`eigrp_as_intf_mismatch_log_write` is different again: it appends one row to its own `oms` log per
occurrence. **VERIFIED** `[log.c]` (`grep` finds exactly three `static Boolean`s: the two guards and
`eigrp_notif_log_initialized`), `[as.c]`.

| writer | handle | what it reports |
|---|---|---|
| `eigrp_sim_eff_log_write(stop_time)` | results | EIGRP will be silent after the stop time; names the `EIGRP Sim Efficiency` and `EIGRP Stop Time` attributes |
| `eigrp_stop_time_change_log_write(start, old, new)` | attribute settings | the configured stop time was too early and has been moved to `start + 125` |
| `eigrp_ip_conf_err_log_write()` | neighbour modules | more than one IP process was found in this node (followed by `op_sim_end`) |
| `eigrp_intf_table_attr_log_write()` | attribute settings | an interface has no row under `EIGRP Parameters → Interface Information`, so defaults were used |
| `eigrp_no_conf_for_as_log_write(attr, intf, as)` | attribute settings | an interface row has no sub-row for this AS; `attr` names which attribute |
| `eigrp_hello_greater_than_hold_int_log_write(hello, hold, intf)` | attribute settings | the hello interval is not smaller than the hold time |
| `eigrp_invalid_passive_interface_name_log_write(name, row)` | attribute settings | a `Passive Interfaces` row names an interface that does not exist |
| `eigrp_neg_start_time_log_write(bad)` | attribute settings | the sampled start time was ≤ 0 and has been replaced by 5 s |
| `eigrp_pkt_from_unsupp_as_rcvd(intf, as, objid)` | attribute settings | a packet arrived for an AS this node does not run |
| `eigrp_as_intf_mismatch_log_write(addr, as, node, iprmd)` | **its own `oms` log handle, created lazily in `[as.c]`** | a packet arrived on an interface that is not in this AS's interface table; one appended row per occurrence |
| `eigrp_msg_rcvd_from_unknown_neighbor_log_write(type, intf, src)` | results | an Update / Query / Reply arrived from a node with which no adjacency exists, most likely because a Hello was lost; names the opcode as `an Update` / `a Query` / `a Reply` / `an Unknown` |
| `eigrp_route_table_import_line_error_log_write(line, entry, column)` | routing table | a malformed line in an imported route table |
| `eigrp_route_table_import_diff_ntwrk_log_write()` | routing table | the imported table belongs to a different network |
| `eigrp_internal_error_write(msg1, msg2)` | — | a model invariant broke; ends the simulation |
| `eigrp_error_write(msg)` | — | a model error |

**VERIFIED** `[log.c]`, `[eigrp_notif_log_support.h]`.

### 18.3 ODB trace labels

`grep` over the whole suite finds **eleven** distinct labels, of which nine are EIGRP-named.
**VERIFIED** `[as.c]`, `[root.c]`, `[tbl.c]`.

Four of them go through a trace macro that *also* requires `op_sim_debug()` and the module's
`debug_mode`, and each of those macros accepts `eigrp_all` as an alias:

| label | macro | what it prints |
|---|---|---|
| `eigrp` | `EIGRP_TRACE_ACTIVE` | one site only: the failed-neighbour list on a hold-timer expiry |
| `eigrp_hello` | `EIGRP_HELLO_TRACE_ACTIVE` | each Hello sent (multicast and unicast), each Hello that refreshes a neighbour, each first-time neighbour |
| `eigrp_failure_recovery` | `EIGRP_FAILURE_RECOVERY_TRACE_ACTIVE` | node failure, node recovery, link failure, link recovery, neighbour removal, first-time neighbours |
| `eigrp_msg` | `EIGRP_MSG_TRACE_ACTIVE` | the contents of every Update / Query / Reply, sent and received, via `eigrp_pkt_print_debug` |
| `eigrp_all` | all four macros | everything above |

`eigrp_offsets` has a macro (`EIGRP_OFFSETS_TRACE_ACTIVE`) and **no use site at all**, so the label
exists and prints nothing (§7.6).

Four more labels are tested directly, without the `debug_mode` gate:

| label | what it prints |
|---|---|
| `eigrp_acl` | every route dropped by an inbound or outbound filter, with the prefix — five sites |
| `eigrp_ot` | the simulation-report route-table export (§17.4) — three sites in `[root.c]` |
| `eigrp_debug` | one `printf` of the address of every route record as it is freed, in `eigrp_route_destroy` |
| `per_prefix_distance` | the parsing of per-prefix administrative weights |

and one label belongs to IP's redistribution family rather than EIGRP's:

| label | what it prints |
|---|---|
| `ip_redist` | the four redistribution sites in `[as.c]`: a route added from redistribution, and three sites inside `eigrp_as_redistribute` |

`eigrp_pkt_print_debug(tlvs, msg_type)` prints a header naming the message type followed by one line
per TLV. **VERIFIED** `[log.c]`.

---

## 19. Deliberate simplifications versus Cisco EIGRP / RFC 7868

Numbered so tests and code comments can cite them. Each says what OPNET does, what the protocol
says, and what our port should do.

**19.1 The K5 ≠ 0 metric branch is mis-parenthesised.** OPNET: `K3·delay` sits in the denominator of
the K2 term. RFC/Cisco: it is a separate additive term. Dead code under the defaults.
*Port:* implement the correct formula and keep OPNET's expression behind a switch
(`opnet_k5_formula`, default off), because no shipped scenario reaches it. **VERIFIED** `[met.c]`.
IGRP's own `igrp_metric_compute` is parenthesised correctly, so this is an EIGRP-only defect and
the switch does not reach the IGRP metric (§7.7).

**19.2 The "all Ks zero ⇒ metric 1" test omits K1.** OPNET returns 1.0 whenever
`K2 = K3 = K4 = K5 = 0`, even with `K1 = 1`. *Port:* include K1 in the test. **VERIFIED** `[met.c]`.
IGRP has no such case at all (§7.7).

**19.3 The feasibility condition is inconsistent on exact ties.** Acceptance uses `RD >= FD` ⇒
reject; two pruning sites use `RD > FD` ⇒ keep. *Port:* use `RD >= FD` everywhere (the RFC's strict
condition). **VERIFIED** `[as.c]`, `[red.c]`.

**19.4 The update handler does not re-sort the destination lists** although it can insert
destinations; the query handler does. *Port:* sort in both, or keep an ordered container.
**VERIFIED** `[as.c]`.

**19.5 Going active keeps the infeasible successor installed in the FIB** (the entry is *updated* to
the new, worse metric rather than withdrawn) and does not reset FD. The RFC leaves this to the
implementation; Cisco also keeps forwarding. *Port:* keep OPNET's behaviour; it is the better one.
**VERIFIED** `[as.c]`.

**19.6 `port_info` is used uninitialised** on three FIB-update paths
(`eigrp_route_from_tlv_update`'s go-active branch, `eigrp_successors_update`'s Balanced branch,
`eigrp_down_interface_process`'s go-active branch). *Port:* resolve it with the equivalent of
`eigrp_ip_port_info_get(next_hop)` before every call. **VERIFIED** `[as.c]`.

**19.7 A query triggered by another query excludes only the sender, not the sender's interface**,
despite the source comment claiming the opposite. *Port:* match the code (exclude the neighbour),
and note it in the test. **VERIFIED** `[as.c]`.

**19.8 `successor_count` is not reset before `eigrp_successors_update` runs at DUAL completion**, so
the result can depend on the pre-DUAL successor count. *Port:* set it to 1 first.
**VERIFIED** `[as.c]`.

**19.9 `query_neighbor` is left stale when the querying neighbour disappears.** It *is* cleared on
the normal path (`eigrp_delayed_replies_send` clears it for every destination it puts into a Reply)
and by `eigrp_stuck_in_active_check` for a failed awaited neighbour. But when the querier itself has
gone down before DUAL finished, `eigrp_delayed_replies_send` finds no matching neighbour, sends
nothing and leaves the field pointing at the dead address — so the destination will queue a reply to
a non-existent neighbour on every later DUAL completion. *Port:* clear it whenever the reply is
resolved, delivered or not. **VERIFIED** `[as.c]`, both functions read in full.

**19.10 There is no stuck-in-active timer.** `Active Time` is inert. A neighbour that neither replies
nor fails leaves the destination active forever. *Port:* reproduce by default; offer a real SIA timer
as an opt-in switch (`sia_timer`, default off) so tests can exercise both.
**VERIFIED** `[attr]`, `[as.c]`.

**19.11 Split horizon is applied on one path only** — the update triggered by a received update.
Queries, replies, and updates triggered by failure, recovery, redistribution or DUAL completion all
go out on every interface. Cisco applies split horizon to updates *and* queries. *Port:* reproduce
OPNET; document the switch. **VERIFIED** `[as.c]`.

**19.12 `Auto Summary` is a per-AS attribute stored in module-wide memory**, so with several ASes the
last one read wins. *Port:* store it per AS. **VERIFIED** `[root.c]`.

**19.13 A redistributed destination is inserted at the head of both lists**, breaking the sorted
invariant that every binary search depends on, and the redistribution path does not sort.
*Port:* insert in sorted position. **VERIFIED** `[as.c]`.

**19.14 Four leaks.** (a) The TLV list leaks when an Update/Query/Reply arrives from an unknown
neighbour: the list is extracted from the packet, the packet is destroyed, and the FSM then takes the
default edge with nobody owning the list. (b) Infinite-metric replies dropped in
`eigrp_dual_computation_complete` are removed from the route list but never destroyed. (c) The
`ip_encap_ind_v4` ICI leaks on both of the child's packet-discard paths, because `eigrp_destroy_pkt`
touches only the packet (§4.1). (d) `eigrp_redist_new_best_route_from_redistr_add` prunes infeasible
routes out of both lists and discards the pointers without freeing them. *Port:* owning containers,
no leaks. **VERIFIED** `[as.c]`, `[msg.c]`, `[red.c]`.

**19.15 Route-table entries alias the topology-table route objects.** *Port:* hold successors as
indices into the topology entry. **VERIFIED** `[as.c]`.

**19.16 There is no external-route TLV.** External routes travel as type `0x0102` with the standard
224-bit length and the external data attached out of band, contributing nothing to the packet size.
Real EIGRP uses type `0x0103` with a longer TLV carrying the originating router, originating AS,
arbitrary tag, external metric, external protocol id and flags. *Port:* keep OPNET's sizes so the
traffic statistics match, and expose the real TLV behind a switch. **VERIFIED** `[msg.c]`, `[as.h]`.

**19.17 Redistribution with explicitly configured metrics hard-codes reliability to 255** and ignores
the configured value. Invisible under the default K values. *Port:* honour the configured value.
**VERIFIED** `[as.c]`.

**19.18 Network recovery installs the FIB entry with metric 0** instead of the recomputed cost.
*Port:* install the real cost. **VERIFIED** `[as.c]`.

**19.19 The Parameters TLV carries only the hold time.** K1..K5 are not exchanged, so there is no
K-value mismatch check and two routers configured differently will peer and compute different
metrics. Real EIGRP refuses the adjacency. *Port:* reproduce by default; log a warning when a
neighbour's computed metric is inconsistent is **not** possible without the K values, so the check
simply does not exist. **VERIFIED** `[eigrp.h]`, `[msg.c]`.

**19.20 `eigrp_message_send`'s destination-list branch never advances `i`,** so the loop guard rests
on `j` alone. Harmless but confusing. *Port:* one clean loop. **VERIFIED** `[as.c]`.

**19.21 `unreach_tlvs` can be appended to a list belonging to no packet** when the preceding
destinations exactly filled the last message. *Port:* build the unreachable TLVs first, or allocate a
packet for them. **VERIFIED** `[as.c]`.

**19.22 No RTP at all** (§6.5): no sequence numbers, no acks, no retransmissions, no multicast for
Update/Query/Reply, no Init flag, no conditional receive. One unicast datagram per neighbour. This is
the single largest behavioural difference and it changes the packet counts, the traffic volume and
the convergence time. *Port:* reproduce OPNET as the default so comparison runs match, and keep a
`reliable_transport` switch for a future RFC-faithful mode. **VERIFIED** `[as.c]`, `[msg.h]`, `[pk]`.

In that switched-on mode the sequence and acknowledgement numbers travel in the 120-bit `header`
field, which §14.1 shows already reserves 32 bits for each, so a reliable Update is exactly the size
of an unreliable one. They are deliberately *not* put in a Parameters TLV (Hello-only in this
format) nor in a Sequence TLV (RFC 7868's Sequence TLV carries the conditional-receive address list
of the multicast flow-control rule, which this model has no multicast to gate), because either
would inflate every traffic statistic by bits the real format does not spend. An acknowledgement
with nothing to carry is a unicast Hello with a non-zero ack field and no sequence number of its
own, so it is never itself acknowledged (RFC 7868 §5.3.3).

**19.23 No per-interface bandwidth limit on EIGRP traffic.** `Bandwidth Percent` is inert.
**VERIFIED** `[attr]`.

**19.24 No holddown, no maximum hop count, no maximum-paths limit, no working authentication, no
graceful restart, no route tag, no IPv6, no IPX/AppleTalk.** `Holddown`, `Maximum Hops`,
`Multipath Routes Threshold`, `Type of Service`, `Bandwidth Percent`, `Active Time`,
`Network Information`, `Neighbors`, `Next Hop Self`, `Authentication` and `Stub` are all attributes
whose own help text says they do not affect simulation behaviour; `Default Information` and
`Address Family` have no such marker but are read by no code either; the rest have no attribute at
all.

Authentication deserves its own sentence, because it is **configurable and inert, not absent**:
`Interface Information → Authentication` is a per-AS table (default `Disabled`) with `Mode`
(default `None`, the only other symbol being `MD5`, with the help text stating that only MD5 is
supported) and `Key Chain` (default `None`), carrying the CLI mappings
`ip authentication mode eigrp` and `ip authentication key-chain eigrp` — and the table's own help
text ends with the model's standard marker that it does not affect simulation behaviour. The same
table is repeated under `Subinterface Information`, `Aggregate Interfaces`, `Loopback Interfaces`
and `Tunnel Interfaces`. A `grep` of `~/opnet_std/std/eigrp/*.c` and
`~/opnet_std/std/include/eigrp*.h` for `authent`, `md5` and `key chain` returns **zero** hits, so no
code reads any of it; there is no authentication TLV and the only TLV type constants that exist are
`0x0001` and `0x0102` (§14.2). **VERIFIED** `[attr]` (byte offsets 78228 and 90542 and their help
text) and that `grep`. *Port:* store the attributes so a configuration round-trips, leave them
inert; `Stub` is deviation 19.25 below.

**19.25 Stub routing is configurable but completely inert.** Two attributes exist, and both say so in
their own help text:

- `Address Family Parameters → Stub`, default **Disabled**, with the symbols `Disabled` /
  `disabled`, `Default` and `connected, summary`, and help text naming the four Cisco modes
  (`receive-only`, `connected`, `static`, `summary`), the rule that `receive-only` excludes the
  other three and that the other three combine freely, and the CLI mapping `eigrp stub`. The help
  ends with the model's standard marker that the attribute does not affect simulation behaviour.
- `Address Family Parameters → Neighbors → Stub`, default **Enabled** (`Enabled` / `Disabled`),
  described in its help text as recording that the listed neighbour is a stub router, CLI mapping
  `neighbor`. The whole `Neighbors` table is itself marked as not affecting simulation behaviour.

There is **no** stub flag anywhere in the code: no stub field in `EigrpT_AS_Params`, no stub TLV, no
query suppression towards a stub neighbour, and no route filtering by stub mode. A `grep` of
`~/opnet_std/std/eigrp/*.c`, `*.h` and `~/opnet_std/std/include/eigrp*.h` for `stub` returns
**zero** hits; the only occurrences in the whole suite are the two attribute records inside
`eigrp.pr.m`. **VERIFIED** `[attr]` (byte offsets 14478 and 14732 and their help text) and that
`grep`.

*Port:* read and store both attributes so a configuration round-trips, and leave them inert by
default so runs match OPNET. If real stub behaviour is wanted later it must be designed from
RFC 7868 §5.6 — the Stub TLV (type `0x0005`) carrying the
connected/static/summary/redistributed/receive-only flags, and the rule that a stub neighbour is
never sent a Query — and it will not be comparable against OPNET.

**19.26 Dynamic re-costing of a connected network is not implemented.**
`EIGRPC_CONNECTED_NETWORK_METRIC_UPDATE` is a compile-time `OPC_FALSE` and
`eigrp_metric_connected_network_update` is an empty shell whose own comment says it marks where the
feature would go. The interface metric is still recomputed on every received packet, and the result
is discarded. *Port:* keep the metric static; the recomputation side effect on
`curr_metric_elements` must still happen because the per-TLV accumulation reads it.
**VERIFIED** `[met.h]`, `[met.c]`.

**19.27 EIGRP goes silent at `EIGRP Stop Time` by default** (365 s, raised to
`latest_start_time + 125` if lower). See §16.3. *Port:* same switch, same default.
**VERIFIED** `[root.c]`.

**19.28 The summary external-data test is inverted relative to its own comment.** The comment in
`eigrp_internal_route_tlv_create` says an auto summary is always advertised as internal even when it
summarises only external routes; the condition tests
`summary_status != EigrpC_Summary_Manual_Addr`, so it is the **manual** summary that loses its
external data and the **auto** summary that keeps it. *Port:* implement what Cisco does and the
comment intends — a summary is advertised as internal, whatever its components are — and record the
divergence in the test (§11.6, §12.2). **VERIFIED** `[msg.c]`, `[as.c]`.

**19.29 Two defects in `eigrp_route_from_tlv_update`'s infeasible-route branch.** The
Minimum-traffic-share re-add loop reads `route_ptr->ext_data_ptr` after `eigrp_route_remove` has
already destroyed `route_ptr` (use-after-free), and the "destination became reachable again" re-add
installs the entry with the *internal* protocol id and the *internal* administrative distance even
for an external route. *Port:* capture the external-ness before the removal, and pick the ids from
the route actually being installed. **VERIFIED** `[as.c]` (§8.6).

**19.30 Three print and trace hooks are dead.** `eigrp_pkt_field_opcode_print` is defined and never
registered, so `Opcode` prints as a bare integer; `EIGRP_OFFSETS_TRACE_ACTIVE` is defined and never
evaluated, so the `eigrp_offsets` label prints nothing; and `EigrpC_Attr_Hold_Time` is defined and
never passed, so the hold-time configuration log claims to be about the hello interval (§16.2).
*Port:* wire all three up correctly; none of them changes protocol behaviour.
**VERIFIED** `[log.c]`, `[as.c]`, `[root.c]`.

**19.31 Log limits are mostly ignored and most log messages are not deduplicated.** Only the
configuration limit is read from its own attribute; the results and low-level limits read the
configuration attribute's value and the protocol and low-level limits are never applied to a handle.
Only two of the fifteen writers are guarded to fire once per simulation. *Port:* one limit per
category, honoured, and an explicit once-per-simulation flag where the message is advisory.
**VERIFIED** `[log.c]` (§16.3, §18.2).

**19.32 The summary route-replace path writes a mask into an address field.** When a component's
best route improves, `eigrp_summary_dest_route_replace` records which component the summary's own
route came from by copying the component's address and mask into the summary route's two fields --
and the second assignment writes the component's **mask** into the summary route's **address**
field, overwriting the address the line before it had just copied. The address is what the function
then compares against on its next visit, so after the first improvement the summary route no longer
identifies its own best component. *Port:* record the component's prefix, which is what the two
fields are for. **VERIFIED** `[sum.c]` `eigrp_summary_dest_route_replace` (the two consecutive
assignments to `dest_net_addr`).

**19.33 The handlers pass topology-table indices that go stale on an insertion.** Every handler
collects destinations into `updated`, `dual`, `replied` and `delete_dests` as *indices* into the
topology table, and the same loop can insert a new destination into the sorted list, which shifts
every index at or after the insertion point. The reference neither re-bases the collected indices
nor re-finds them, so a triggered update or a deletion can name the wrong destination; the same
hazard is why `eigrp_dest_delete` has to walk its index list backwards (§22 item 7) and why
`eigrp_down_route_process` decrements its caller's loop variable by hand. *Port:* give every
destination a stable id and pass ids, resolving an id to an index only where one is needed. The
ordering the lists carry (and therefore the order destinations appear in a message) is unchanged.
**VERIFIED** `[as.c]` (`eigrp_as_update_process` inserts through
`eigrp_new_destination_from_tlv_add` while holding indices collected earlier in the same loop).

**19.34 An Update that reports a finite distance at or above FD never drives DUAL.** §8.3's
per-TLV guard discards such an update before the destination is examined, so the only Update that
can drive a destination active is one reporting an **infinite** cost from the sole successor; a
Query has no such guard and does drive it active (§9.3). The two rows of §9.1 that say
"an Update/Query ... reports `RD >= FD`" are therefore only reachable from a Query or from an
infinite Update. *Port:* reproduce the guard; it is what keeps a router from reacting to its own
advertisement coming back. **VERIFIED** `[as.c]` `eigrp_as_update_process` (the `continue` before
the passive/active branch).

**19.35 The update handler sets `query_count` without the query handler's zero check.** When
update processing drives a destination active, `eigrp_as_update_process` stores the return value of
`eigrp_messages_to_neighbors_send` and does nothing else; the query handler, by contrast, completes
DUAL at once when that count is zero (§9.2). A destination driven active by an Update from its only
neighbour therefore stays active for the rest of the run with no query outstanding that can ever be
answered -- the same end state as the absent SIA timer of 19.10 reaches, by a different route.
*Port:* reproduce it, and reach it in a test. **VERIFIED** `[as.c]` (the assignment at the end of
`eigrp_as_update_process`, with no `if (query_count == 0)` arm).

**19.38 Link recovery breaks the cost ordering of the route list.** `eigrp_network_recovery_
process` inserts the recovered connected route at the head of a list the whole engine treats as
ascending by cost, and assigns the recovered metric to `best_cost` and `fd` whatever the other
routes cost (§13.4). Reached with a per-interface `Delay`/`Bandwidth` override and a single-ended
link failure, the destination ends up with an out-of-order list, `best_cost` above its own FD while
passive, and `successor_count` disagreeing with the FIB; every later `cost_insert_position`,
`route_move_down` and `successors_update` on that destination then works on a corrupted list.
*Port:* ordered insert while passive, head insert while active, FIB entry only for a route that is
a successor (`opnet_recovery_head_insert` reproduces the reference). **VERIFIED** `[as.c]`
(`OPC_LISTPOS_HEAD` and the two assignments before the active test).

**19.36 A summary's metric never follows its best component upward on the update path.** The
update handler reaches `eigrp_summary_dest_route_replace`, which updates the aggregate's own route
only when a component got **cheaper** (§11.6); the upward re-selection lives in the separate
`eigrp_summary_dest_route_update_entry_updated`, which only `eigrp_summary_update` -- the query,
reply, hold-timeout and link-failure wrapper -- calls. An Update that makes the summary's own best
component more expensive therefore leaves the aggregate advertising a metric it cannot deliver, for
the rest of the run, and downstream routers derive their feasible distances from it. Our port also
made this worse than the reference by routing `eigrp_summary_update` through the `_replace`
function, so neither path re-selected. *Port:* re-select upward in both places by default
(`opnet_summary_replace_no_upward` reproduces the reference's update path; the
`eigrp_summary_update` path is not switchable, because re-selecting is what the reference does
there). **VERIFIED** `[sum.c]` (the two functions and their distinct callers), `[as.c]`
(`eigrp_summary_update`).

**19.37 A Query resolves to a summary entry and then runs DUAL on it.** §9.3's lookup is
`Dest_Type_Any`, which deliberately returns the **summary** entry when one exists for the key, and
the handler has none of the "summaries are never updated from the wire" guard that §8.3's update
handler has. In the reference the following next-hop scan cannot match, because a summary
destination's route list holds `EigrpT_Summary_Route` records while the scan casts them to
`EigrpT_Route` -- the reference's own comment on `eigrp_summary_dest_route_insert` says the two
entry kinds "have different data types". Folding both into one cost-ordered `routes` vector
(19.15) removes that accidental protection: `routes[0]` of a summary is a wholesale copy of its
cheapest component's route, so its `successor_addr` is the neighbour that component was learned
from and the scan matches reliably. The aggregate would then go active on an ordinary Query, have
its feasible distance rewritten from the querier's TLV, lose its Null0 discard route to a
forwarding entry pointing back at the querier and -- with the querier excluded, so `q == 0` -- be
deleted outright by the immediate `eigrp_dual_computation_complete`, while every component stayed
suppressed by the summary's interface list for the rest of the run. *Port:* give §9.3 the same
aggregate guard §8.3 has and answer the Query from the summary's current information, which is
what a Reply for it must carry. **VERIFIED** `[as.c]` (`eigrp_as_query_process`'s
`EigrpC_Dest_Type_Any` search and its unguarded route scan), `[sum.c]` (the summary route list's
element type).

---

## 20. How this plugs into the existing NetLab modules

### 20.1 Where the module sits

A new module `sim/modules/eigrp/`, library `netlab_eigrp`, namespace `netlab::eigrp`, tests
`netlab_eigrp_tests`, plus `sim/docs/eigrp.md` describing the code. It depends on the public headers
of `core`, `netaddr`, `packet`, `process`, `netmodel` and `ip` — and on nothing else.

Two process models, registered by `netlab::eigrp::register_models(Network&)`:

| model name | class | spec |
|---|---|---|
| `eigrp` | `Eigrp` | §3 |
| `eigrp_as` | `EigrpAs` | §4 |

plus the packet format `eigrp_message` (§14.1). No ICI format of our own: we reuse IP's
`ip_encap_req_v4` and `ip_encap_ind_v4` (§15).

### 20.2 Node layout (`sim/docs/ip.md`)

The node carries the usual transport / `ip_encap` / `ip` stack plus one `eigrp` processor module.
`ip_encap` discovers it through the process registry — the root must register `protocol` = `"eigrp"`
exactly as `[root.c]` does, because that is the key `ip_encap` maps to a stream index. The stream
between `eigrp` and `ip_encap` uses stream 0 in both directions (`EIGRPC_INSTRM` /
`EIGRPC_OUTSTRM`).

### 20.3 The routing API (`routing_api.hpp`, `sim/docs/ip.md` §"What the wave-4 routing protocols use")

Everything EIGRP needs from IP is already there; the mapping is one to one:

| OPNET | NetLab |
|---|---|
| the `IP_NOTIF` remote interrupt with code 0 | `ip_dispatch`'s remote interrupt with code 0, sent to the process registered as `eigrp` for any interface whose `Routing Protocol(s)` sets the EIGRP bit |
| the `IMPORT_TABLE` remote interrupt | the same interrupt with code 1 ("the table will be imported, stall") → our `IMPORT` state |
| `oms_pr_process_discover(node, protocol="ip", gateway node="gateway")` | `RouteApi::attach(node)`, which does exactly that discovery |
| `module_memory.ip_module_data_ptr` | the `RouteApi` wrapper over IP's shared module data |
| the EIGRP interface table indexed by IP interface index | `RouteApi::interfaces()`, same indices |
| `Eigrp_Support_Cmn_Rte_Table_Entry_Add` | `RouteApi::install(RouteSpec)` |
| `Ip_Cmn_Rte_Table_Entry_Delete(prefix, next_hop, proto)` | `RouteApi::withdraw_next_hop(prefix, proto, source_id, next_hop)` |
| `Ip_Cmn_Rte_Table_Route_Delete(prefix, proto)` | `RouteApi::withdraw(prefix, proto, source_id)` |
| `Ip_Cmn_Rte_Table_Install_Routing_Proc` | `RouteApi::set_install_hook(proto, source_id, hook)` |
| `IPC_EXT_RTE_REMOTE_INTRPT_CODE` + the `redist info` ICI | `RouteApi::set_redistribution_sink(proto, source_id, sink)`, which delivers every ADD/UPDATE/WITHDRAW |
| failure / recovery interrupts demultiplexed by `op_id_to_type` | `RouteApi::subscribe_events(module)` and the observer codes −9001…−9004, plus `last_event()` naming the code, the interface index and the time |
| `multicast_major_port` / `out_intf_index` on the request ICI | the same two fields; `out_intf_index` makes IP bypass the lookup, which is what a Hello needs |
| `IPC_DYN_RTE_EIGRP` / `IPC_DYN_RTE_EXT_EIGRP` combined with the AS id | two protocol ids with `source_id` = AS number, so internal and external EIGRP are separate owners in the FIB, and two ASes do not take each other's routes |
| per-prefix administrative weights | the per-prefix distance array IP already parses |

The one thing to be careful about: `RouteApi::subscribe_events` reports an interface going up or
down, while OPNET's root receives a *link* or *node* object id and resolves it to an interface by
scanning `conn_link_objid`. Our root therefore receives the already-resolved interface index, which
is what OPNET's child wanted anyway (`EigrpT_Event.intf_index`). A node-level failure must be
synthesised as "every interface down" or reported by its own observer code; §3.4's two branches must
both be reachable.

### 20.4 `netmodel` (`sim/docs/netmodel.md`)

EIGRP needs nothing from `netmodel` directly. It needs, indirectly:

- the link data rate, to pick the delay from the table of §7.5 — reached through the IP interface's
  physical interface record, not through `netmodel`;
- the duplex-link object identity, so that a link failure maps to an interface — in our port this is
  already resolved for us (§20.3);
- `op_sim_debug()` and the ODB trace labels of §18.3, which `process` provides.

### 20.5 `process` (`sim/docs/process.md`) — and the `op_*` KPs that are missing

Both FSMs fit the engine as it is: unforced states only, `FSM_INIT_COND` / `FSM_TEST_COND` /
`FSM_DFLT_COND` ordering, enter and exit executives, `op_pro_create` / `op_pro_invoke` /
`op_pro_invoker` / `op_pro_argmem_access` / `op_pro_parmem_access` / `op_pro_modmem_install` /
`op_pro_modmem_access` / `op_pro_tag_set` — all implemented (`sim/docs/process-kp-coverage.md`).

The KPs EIGRP uses that the process module **does not have yet**, from
`sim/docs/process-kp-coverage.md`:

| KP | status today | why EIGRP needs it | suggested resolution |
|---|---|---|---|
| `op_prg_gdf_read` | unimplemented | reads `eigrp_metric_compute_support.gdf`, the data-rate → delay table of §7.5 | implement it: a GDF file is a list of text lines with `#` comments; the one EIGRP uses is two integer columns. Pair it with `op_prg_str_decomp`, which is already implemented |
| `op_stat_dim_size_get` | unimplemented | guards per-AS statistic registration, so an AS index beyond the declared dimension registers nothing and every write is skipped | implement it; without it we cannot reproduce the "statistic silently absent for AS 4" behaviour |
| `op_stat_rename` | unimplemented | renames each per-AS handle to `"<base> [AS <id>]"`, which is what appears in the results | implement it as a per-handle display name on the statistic sink |
| `op_pk_format_print_proc_set` | unimplemented | registers the two structure print procedures, for `Parameters TLV` and `Route TLVs` (the `Opcode` one exists but is never registered — §14.1) | needed only for ODB/packet tracing; may stay unimplemented if our tracing prints fields generically, but then §18.3's `eigrp_msg` output will not match |
| `op_prg_pmo_define` / `op_prg_pmo_alloc` | unimplemented | the `"EIGRP TLV"` pool (50 objects per block) that every route TLV is allocated from | our port should allocate TLVs from the packet pool or a `std::pmr` arena instead and leave these two unimplemented; record that as a deliberate substitution |

Support packages EIGRP uses that are **not** `op_*` KPs and have no equivalent yet:

| package | what EIGRP uses it for | NetLab equivalent |
|---|---|---|
| `oms_pr_*` | process registry: register with `protocol` = `"eigrp"`, discover the IP process, fetch its `module data` pointer | `op_pro_registry_*` (adapted) + `RouteApi::attach` — **covered** |
| `oms_dist_load_from_string` / `oms_dist_outcome` | sampling the `Start Time` distribution string | `op_dist_load_from_string` / `op_dist_outcome` — **covered** |
| `oms_routing_convergence_register` / `_event_trigger` | the four convergence statistics of §17.3 | **nothing yet.** This is shared by OSPF, RIP, BGP and EIGRP, so it belongs in `ip` (or a small `oms` module), not in `eigrp`. Define it before the first wave-4 protocol lands |
| `Ip_Acl_Filter_Read` / `Ip_Acl_Apply_Route` | the inbound/outbound route filters and the offset lists' access lists | **nothing yet.** `sim/docs/ip.md` lists ACL/policy routing as a known gap (deviation 20.31). Until it exists, `Route Filters` and `Offset Lists` must be no-ops, and the spec's filter branches must be marked unreachable in the tests |
| `ip_rte_support_per_prefix_admin_weights_parse` | the per-prefix administrative distance array | the array already exists in our `Fib`; the parser does not — small addition |
| `ip_rte_support_dci_iface_info_get` | per-media default MTU / delay / bandwidth during redistribution (§12.4) | **nothing yet**; a small table keyed by interface type |
| `ip_default_smask_create`, `ip_smask_length_count`, `ip_smask_from_length_create`, `ip_address_mask` | the classful mask for auto-summary (§11.4) and prefix/mask conversion everywhere | `netaddr` has all of these; only `ip_default_smask_create` (the A/B/C boundary) may need adding |
| `ip_rte_proto_intf_attr_objid_table_build` / `_lookup` | mapping an IP interface to its row under `EIGRP Parameters` on node recovery (§13.2) | our configuration reader can keep the map; no KP needed |

### 20.6 Packet-format note

Our `packet` module's field kinds are UInt/Int/Double/String/Bytes/nested Packet
(`sim/docs/packet.md`); there is no "structure field holding a pointer to a list with a copy
constructor", which is how OPNET carries both TLV fields. The port must therefore encode the TLVs
explicitly. Two shapes work:

1. a repeated nested `eigrp_route_tlv` packet per TLV, with the parent's bulk size set to
   `tlv_count × 224` so the total size still matches §14.1 exactly; or
2. one variable-length `Bytes` field holding a serialised TLV vector, again with the bulk size set
   explicitly.

Shape 1 keeps the ODB-style field printing honest and is the recommendation. Either way the
**declared** sizes must stay 8 / 32 / 120 / 0 / 0 bits and the real payload must be carried by the
bulk size, or the traffic statistics will not match OPNET.

### 20.7 Determinism

The rules of `sim/docs/ip.md` apply unchanged. EIGRP's own sources of order are all deterministic
already and must stay that way:

- the AS array is in attribute-row order; interfaces are in IP interface index order; neighbours are
  in discovery order (tail-appended); destinations are sorted by (address, prefix length); routes are
  sorted by cost with insertion-order stability for ties;
- the **only** randomness is `op_dist_uniform(EIGRPC_START_TIME_JITTER)` added to the start time and
  whatever the `Start Time` distribution itself draws. Both come from the process's own stream;
- `eigrp_messages_to_neighbors_send` iterates interfaces then neighbours, both in index order, so the
  per-neighbour unicasts leave in a fixed order within one event;
- no unordered container may hold anything that reaches a result; the summary `out_ifaces_lptr` is an
  ordered integer list with duplicates allowed (§11.3) and must stay so, because its *contents*
  affect advertisement decisions.

---

## 21. Acceptance tests

Each test states the topology, the configuration, and the **exact** number to assert. All numbers
below are derived from the verified constants of §2, §7 and §14; the derivation is shown so a
failure can be localised. Unless stated otherwise: defaults everywhere, `K1 = K3 = 1`,
`K2 = K4 = K5 = 0`, `Variance = 1`, `Traffic Share = Balanced`, `Auto Summary = Enabled`,
`Split Horizon = Enabled`, `Hello Interval = 5 s`, `Hold Time = 15 s`,
`Start Time = constant(5)`, `EIGRP Sim Efficiency` **disabled** (so the run does not go silent at
365 s).

**21.1 Metric of a connected 10 Mbit/s Ethernet.** One router, one 10 Mbit/s Ethernet interface,
interface delay `Default`.
Expect the topology and route entry for that network to have `cost = 281600`.
*Derivation:* inverse bandwidth `floor(1e7 / 10000) = 1000`; delay from the table at 10 000 000
bit/s = 100; `(1000 + 100) × 256 = 281600`.

**21.2 Metric of a connected 100 Mbit/s Ethernet.** Expect `cost = 28160`.
*Derivation:* `floor(1e7/100000) = 100`; delay 10; `110 × 256 = 28160`.

**21.3 Metric of a connected 1.544 Mbit/s serial link.** Expect `cost = 2169856`.
*Derivation:* `floor(1e7/1544) = 6476`; delay 2000; `8476 × 256 = 2169856`.

**21.4 Metric of a loopback interface.** Expect `cost = 128256`.
*Derivation:* `floor(1e7/8000000) = floor(1.25) = 1`; delay 500; `501 × 256 = 128256`.

**21.5 Three-router chain, metric accumulation.** `R1 —10M— R2 —10M— R3 —10M— LAN`.
Expect, after convergence: R3's own entry for LAN `cost = 281600`; R2's entry for LAN
`cost = 307200` with `advertised_cost = 281600`, `delay = 200`, `bandwidth = 1000`; R1's entry for
LAN `cost = 332800` with `advertised_cost = 307200`, `delay = 300`, `bandwidth = 1000`,
`hopcount = 2`.
*Derivation:* delay accumulates 100 per hop, bandwidth is the max of the inverses (all 1000), so
`(1000+200)×256 = 307200` and `(1000+300)×256 = 332800`.

**21.6 Hello packet size and period.** One router, two EIGRP interfaces.
Expect: the first Hello on each interface at `t = 5 + u` with `0 ≤ u < 1e-5` (the same `u` for both
interfaces, because the jitter is drawn once per AS at scheduling time — assert the two times are
equal); every Hello's total size exactly **256 bits**; the inter-Hello interval exactly 5 s; the
destination address `224.0.0.10`; the `multicast_major_port` ICI field equal to the interface index
and `out_intf_index` left at `IPC_INTF_INDEX_INVALID`.

**21.7 Neighbour discovery exchange.** Two routers on one 10M Ethernet, `Start Time = constant(5)`
on both. Expect, in order: both multicast Hellos at ≈5 s; each router then sends **one unicast
Hello** (size 256 bits) and **one unicast Update** to the other; the Update carries exactly the
destinations in that router's route table that pass the advertise check; both routers end with
exactly **1** neighbour on that interface, `hold_time = 15.0`.

**21.8 Hold timer expiry.** Two routers as in 21.7. At `t = 60 s` stop R2's process (or fail its
interface so no Hello leaves). Expect R1 to declare the neighbour down at exactly
`t_last_hello + 15.0` s, the neighbour list to become empty, and the route to R2's far network to
disappear from R1's FIB.

**21.9 Update message size with *n* TLVs.** Build a router with 10 destinations that all pass the
advertise check and force a full update (bring up a new neighbour). Expect one Update of total size
`160 + 224 × 10 = 2400` bits = 300 bytes.

**21.10 MTU-driven message splitting.** Interface MTU 1500 bytes, 60 advertisable destinations, a
new neighbour comes up. Expect exactly **2** Update messages: the first with 51 TLVs
(`160 + 224×51 = 11584` bits), the second with 9 (`160 + 224×9 = 2176` bits).
*Derivation:* capacity `floor((1500×8 − 32×8 − 160) / 224) = floor(11584/224) = 51`, and the
emit test fires as soon as there is no room for one more.

**21.11 Feasibility condition accepts and rejects.** `R1` has two neighbours `A` and `B` to the same
destination `D`. `A` advertises `RD = 100000`, giving R1 `cost = 150000`, so `FD = 150000`.
Then `B` advertises `RD = 150000`: expect it to be **rejected** (`route_count` stays 1), because
`150000 >= 150000`. Then `B` advertises `RD = 149999`: expect it to be **accepted**
(`route_count = 2`) and, if its computed cost exceeds `best_cost × 1`, to be a feasible successor
and **not** appear in the FIB (`successor_count = 1`).

**21.12 Local computation, no query.** With the 21.11 state (one successor, one feasible successor),
lose the neighbour `A` (its hold timer expires). Expect: **zero** Query messages sent; the
destination stays `'P'`; `B` becomes the successor; exactly one triggered Update is sent to every
remaining neighbour.
*Correction:* the test originally said "fail the link to `A`". A **link** failure additionally puts
that interface's own connected network into DUAL (§13.3), so two Queries do leave -- carrying only
the connected network, not `D`. The zero-query claim is about the loss of a *neighbour*, which is
what the test now says; the link-failure variant is worth asserting separately, and the
implementation's test suite does both.

**21.13 Going active and the query/reply cycle.** `R1` has exactly one route to `D` through `A`, and
two other neighbours `B` and `C`. Fail the link to `A`. Expect: the destination becomes `'A'`;
`query_count = 2`; exactly **2** Query messages leave (one unicast to `B`, one to `C`); when both
replies arrive the destination returns to `'P'` and exactly **2** triggered Updates leave (one per
remaining neighbour).

**21.14 Stuck in active, with no timer.** Same as 21.13 but `C` never replies and never fails. Expect
the destination to still be `'A'` at the end of the run, `query_count = 1`, and the FIB entry still
pointing at the stale next hop with the stale metric. Assert that **no** SIA timer fires and that no
log entry is produced (this is deviation 19.10; the test pins OPNET's behaviour).

**21.15 SIA resolved by a failure.** Same as 21.14, then fail the link to `C` at `t = 100 s`. Expect
`query_count` to reach 0 at that instant, the destination to become `'P'`, and — if `C`'s synthetic
infinite reply was the only remaining one — the destination to be deleted and advertised with an
infinite-metric TLV.

**21.16 Query for an unknown prefix.** Send `R1` a Query for a prefix it has never heard of. Expect
exactly one Reply, carrying exactly one TLV with `cost = 4294967295`, `load = 256.0`,
`reliability = 0.0`, `delay = 0.0`, `bandwidth = 0.0`, `mtu = 0.0`, `hopcount = 0`,
`next_hop` = the replying interface's address.

**21.17 Query while already active.** Drive `D` active on `R1` (21.13), then have `B` send a Query
for `D` before the replies arrive. Expect `R1` to answer immediately with its stale information,
`query_count` **unchanged**, and the destination still `'A'`.

**21.18 Variance 1 versus 2.** `R1` has two routes to `D` with costs 281600 and 332800.
With `Variance = 1`: `successor_count = 1`, exactly **1** FIB entry.
With `Variance = 2`: `332800 <= 281600 × 2 = 563200`, so `successor_count = 2` and exactly **2** FIB
entries, with metrics 281600 and 332800.

**21.19 Traffic share Minimum versus Balanced.** The 21.18 `Variance = 2` state.
`Balanced`: **2** FIB entries. `Minimum`: **1** FIB entry (only the cost-281600 route), while the
EIGRP route table still holds **2** successors.

**21.20 Split horizon on and off.** `R1 —R2— R3` with R2 in the middle. Send R2 an Update from R1
that changes R2's best cost. With `Split Horizon = Enabled` on R2's interface to R1: expect R2 to
send exactly **1** triggered Update, to R3 only. With it disabled: exactly **2**, one to R3 and one
back to R1.

**21.21 Split horizon does not apply to queries.** Same topology; drive a destination active on R2
by an Update from R1. Expect R2's Query to go to **R3 only** — not because of split horizon but
because R1 is excluded as the triggering *neighbour* (deviation 19.7). Then add a second neighbour
`R1b` on the same interface as R1 and repeat: expect the Query to go to **R3 and R1b**, proving the
whole interface is not excluded.

**21.22 Auto summary at a class boundary.** `R1` has connected networks `10.1.1.0/24` and
`172.16.1.0/24`. Expect auto-summarisation to produce **2** summary addresses, `10.0.0.0/8` and
`172.16.0.0/16`, each tagged `EigrpC_Summary_Auto_Addr` and each installed in the FIB as a discard
route: next hop Null0, metric **0**, administrative distance **5**, internal EIGRP protocol id
(§11.5).

**21.23 Auto summary suppressed inside one class.** `R1` has only `10.1.1.0/24` and `10.2.2.0/24`.
Expect `eigrp_summary_auto_addr_find` to return **nothing** (one subnet address, no already-classful
network), so **0** summary destinations exist.

**21.24 Auto summary with a classful network present.** `R1` has `10.1.1.0/24` and `192.168.5.0/24`
(already classful). Expect **1** summary address, `10.0.0.0/8`: the subnet list has one entry but
`other_network_found` is true.

**21.25 Summary advertisement direction.** The 21.22 state, with `10.1.1.0/24` reached through
interface 0 and `172.16.1.0/24` through interface 1. Expect the `10.0.0.0/8` summary to be
advertised on interface 1 and **not** on interface 0, and `10.1.1.0/24` (tagged
`EigrpC_Summarized_Addr`) to be advertised on interface 0 and **not** on interface 1.

**21.26 Manual summary that summarises nothing is not advertised.** Configure a manual summary
`10.0.0.0/8` on an interface of a router with no `10.x` destinations. Expect it to exist in the
tables with `route_count == 1` and to appear in **0** Updates.

**21.27 Internal beats external.** Redistribute `10.5.0.0/16` into EIGRP on `R1` so `R2` learns it
as external with some cost `c_ext`. Then let `R2` also learn `10.5.0.0/16` as an internal EIGRP route
with a **worse** cost `c_int > c_ext`. Expect `R2` to keep only the internal route
(`route_count == 1`, `ext_data == nil`, `cost == c_int`) and its FIB entry to move from
administrative distance 170 to 90.

**21.28 External route fields survive one hop.** Redistribute a static route into EIGRP on `R1` with
`ext_prot_id = EigrpC_Ext_Protocol_Static_Route` (3) and `orig_router = R1's router id`. Expect
`R2`'s route to carry exactly those two values, `ext_prot_metric` unchanged, and the TLV that
carried it to have had type `0x0102` and total contribution `224` bits (deviation 19.16).

**21.29 Redistributed route is recognised by its next hop.** Expect every redistributed route in the
topology table to have `successor_addr == 0.0.0.0`, and expect a later DUAL completion on that
destination to make **no** FIB call at all (the `update_ip_table` guard of §9.6).

**21.30 Node failure clears everything but the summaries.** The 21.22 state plus 3 learned
destinations. Fail the node. Expect: `topology_table->num_destinations == 2` (the two summaries,
with empty route lists), `route_table->num_destinations == 2`, **0** neighbours on every interface,
**0** EIGRP packets sent, and every EIGRP-owned FIB entry gone.

**21.31 Node recovery restarts cleanly.** Recover the 21.30 node. Expect: one Hello on each
EIGRP-enabled interface immediately; every connected network reinstalled with the metric of 21.1–21.4;
the summaries rebuilt; both destination lists sorted; and the peers' next Hellos to produce one full
Update each.

**21.32 Link recovery sends one Hello.** Fail then recover one interface. Expect exactly **1** extra
Hello at the recovery instant. Whether the periodic chain is re-armed depends on the stop time,
because §6.2's guard is
`(stop_time == infinity) || (schedule_next && now + hello_period < stop_time)`:
with simulation efficiency **enabled** (a finite stop time) the recovery Hello does not re-arm the
chain and the periodic Hello stays on the original 5 s grid; with it **disabled** the first disjunct
is true and every Hello re-arms the chain, `schedule_next` or not, so the grid shifts to the
recovery instant.
*Correction:* this test's preamble disables simulation efficiency, so the "original 5 s grid" claim
as first written is only true in the other configuration. Both cases are worth asserting, and the
implementation's test suite does both. The guard's parenthesisation was re-read in the reference
while implementing, and it is as written here.

**21.33 Simulation efficiency stop time.** Leave `EIGRP Sim Efficiency` at its default and set
`EIGRP Stop Time` to 50 s with `Start Time = constant(5)`. Expect the stop time to be raised to
`5 + 125 = 130` s with a log entry, the root to be in `SHUTDOWN` from `t = 130`, **0** EIGRP packets
sent after 130 s, and any packet arriving after 130 s to be destroyed rather than queued.

**21.34 K-value modulo 256.** Configure `K1 = 257`. Expect the stored value to be 1 and the metric
of 21.1 to come out as 281600 unchanged.

**21.35 All-zero-K special case.** Configure `K1 = 0, K2 = 0, K3 = 0, K4 = 0, K5 = 0`. Expect every
metric to be exactly **1**, not 256.
*Derivation:* the special case is `FRET (1.0)` taken from *inside* the `K5 == 0` branch, so
`metric = floor(metric × EIGRPC_METRIC_COEFFICIENT)` and the `MIN` clamp are both skipped (§7.1).
*Note:* the same early return fires with `K1 = 1, K2 = K3 = K4 = K5 = 0`, i.e. a non-zero bandwidth
term still yields 1 — that is deviation 19.2. The test should assert OPNET's answer (1) on both
configurations and reference the deviation.

**21.36 Load 256 is infinity.** Feed a TLV with `load = 256`. Expect the computed cost to be exactly
`4294967295`, and the route to be dropped as unreachable rather than installed.

**21.37 Offset list applied inbound.** Configure an inbound offset of 512 for a prefix on an
interface. Expect the received TLV's `cost` to rise by exactly 512 and its `delay` by exactly
`512/256 = 2`, and the recomputed route cost to be consistent with the new delay.

**21.38 Offset list precedence.** Configure an offset of 256 on the interface and 512 on the process
for the same prefix. Expect exactly **256** to be applied (the interface table is searched first and
the first match wins).

**21.39 Statistics bookkeeping.** One router, one neighbour, a 60 s run with efficiency disabled.
Expect `EIGRP.Traffic Sent (packets/sec)` to integrate to exactly the number of packets sent;
`EIGRP AS.Traffic Sent (bits/sec)` to integrate to the sum of their total sizes; and — for a packet
arriving on a non-EIGRP interface — the node-level `EIGRP.Traffic Received (packets/sec)` to count it
while `EIGRP AS.Traffic Received (packets/sec)` does **not** (§4.1).

**21.40 Convergence statistic trigger sites.** Expect `EIGRP.Router Convergence Activity` to be
triggered exactly once per `eigrp_neighbor_add` and once per `eigrp_messages_to_neighbors_send` call,
and **not** at all for a table change that produces no message.

**21.41 Determinism.** The 21.5 chain with a link failure at 60 s and a recovery at 90 s: assert a
byte-identical results digest across 1/2/4 partitions and 1/2/4/8 threads, and across two runs with
the same seed.

**21.42 Analytic cross-check against the FIB.** For a mesh of 6 routers with all-10M links, compute
the expected per-destination metric with Dijkstra over the additive quantity
`delay_total` (bandwidth is constant, so the metric is monotone in delay) and assert every router's
FIB metric equals `(1000 + 100·hops_to_destination_network) × 256`.

---

## 22. What I could not verify, and why

1. **`EIGRPC_OPCODE_IPXSAP` (6).** Defined in `[msg.h]` and never used. I verified that no code path
   produces or consumes it, but not what it would mean.
2. **`ip_default_smask_create`'s exact boundaries.** The auto-summary class boundary (§11.4) depends
   on it. The name, the `ip_smask_length_count` call and the classful comment make /8, /16, /24
   certain in intent, but I did not read `ip_addr_v4`'s implementation, so the behaviour for class D
   and E addresses is unverified. *The port's choice:* `netaddr`'s `classful_prefix_length` answers
   32 for classes D and E, i.e. such a destination counts as "already classful" in §11.4's test and
   is never summarised. That is the only reading the length count admits (a class with no network
   part), and it only matters for a destination inside 224.0.0.0/3, which EIGRP never learns.
3. **The `ip_ext_route.ic.m` field list.** I verified that EIGRP reads exactly one attribute,
   `redist info`, and what it contains, but not the rest of the ICI's fields (§15.3).
4. **`eigrp_redist_get_best_route`'s route-map handling.** I read its call site and its contract
   (returns nil for a withdrawal or when nothing passes the maps) but not its body
   (`[as.c]` 5933–6386), so I cannot state exactly how a route map's `set metric` interacts with
   `Default Metric` and with the per-protocol `Metric`.
5. ~~**`eigrp_summary_dest_update` and `eigrp_summary_dest_route_insert` bodies.**~~ **Resolved
   while implementing:** all three were read in full (`eigrp_summary_dest_update`,
   `eigrp_summary_dest_route_insert`, `eigrp_summary_dest_route_replace`) and the arithmetic is:
   - `eigrp_summary_dest_update(dest, index, new_dest)` scans the table **upwards** from
     `index - 1`, skipping entries that are not summaries. It skips an **auto** summary when the
     destination's best route is external and the summary holds fewer than 2 routes -- an external
     route is never auto-summarised while no internal route shares the summary. It stops (returns)
     at the first summary whose address does not cover the destination, so one pass covers the
     nested summaries above it. For each summary that does cover it, `new_dest` chooses between the
     insert and the replace path, `eigrp_summary_dest_iface_list_update` then copies the summary's
     outgoing-interface list into the destination's, and an updated summary's index is prepended to
     the returned list. An `index` of 0 returns immediately, because any summary would sit above it.
   - `eigrp_summary_dest_route_insert` tags the destination `EigrpC_Summarized_Addr` (unless it is
     itself a summary), merges the summary's interface list into the destination's, and -- when the
     summary's own route is more expensive than the destination's best route -- **copies that route
     wholesale** into the summary's own route record, records which component it came from, and sets
     the summary's `best_cost` **and** `fd` to that cost through `eigrp_summary_topo_dest_update`.
     It then appends one `EigrpT_Summary_Route` per component at the tail and increments
     `route_count`. So a summary's metric is its cheapest component's metric, and its feasible
     distance follows it.
   - `eigrp_summary_dest_route_replace` does the same comparison when a component's best route
     changes, and additionally, when the component's outgoing interface changed, removes the old
     interface from the summary's list and appends the new one. It carries deviation 19.32.
6. ~~**`eigrp_delayed_replies_send`'s grouping order.**~~ **Resolved by the fact-check pass:** the
   function was read in full. Interfaces are scanned in index order and each interface's neighbours
   in list order, the first address match wins, destinations keep their order inside one Reply, and
   `query_neighbor` is cleared for every destination that reaches a message. See §9.4. Nothing about
   it is unverified any more.
7. **`eigrp_table_support.ex.c` in full.** The header, both sort procedures (§5.3.1),
   `eigrp_route_destroy`, `eigrp_topology_table_binary_tree_search` and the head of
   `eigrp_topo_table_dest_insert_sorted` were read in full; the remainder of its 1918 lines of table
   and printing code was read selectively. The binary search's handling of several entries sharing
   an address and prefix length but differing in summary role is now **verified** (it skips summaries
   when the caller asks for `EigrpC_Dest_Type_Explicit` by moving `low` past them, and returns the
   first entry it lands on for `EigrpC_Dest_Type_Any`, which for a summary/explicit pair is
   whichever the midpoint hits). Still unverified: the tail of
   `eigrp_topo_table_dest_insert_sorted` (its first three special cases were read and they key on
   address then prefix length only, with summary role **not** considered — so a freshly inserted
   destination can land on the wrong side of a same-prefix summary until the next full sort).
   `eigrp_dest_delete`'s handling of a shifting index list is no longer a question for the port:
   deviation 19.33 replaces the indices with stable ids, so deletion order cannot matter.
8. **IGRP beyond its packet format and its shared metric.** The task asked for IGRP "where it shares
   code"; what it shares is the metric algebra (§7.7), which is verified. IGRP's own FSM, its three
   timers, holddown, poison reverse and periodic updates are **not** covered here and would need
   their own pass over `igrp/igrp.pr.c` (6540 lines).
9. **Whether the per-AS statistic dimension sizes actually differ.** §17.2 notes that the packets
   handle's dimension is queried from the bits statistic's name. Whether the two declared dimensions
   are ever different depends on the statistic declarations in the `.pr.m` attribute interface, which
   I did not decode for the statistic section.
10. **OPNET's IP multipath weighting for EIGRP routes.** §10.2 asserts that the traffic split is IP's
    job; that EIGRP only installs one FIB entry per successor with its own metric is verified, but
    the weighting IP then applies is a property of IP's own model, which this document does not
    cover.
11. **Stub routing.** Verified *configurable but inert* (§19.25): two attributes exist in
    `eigrp.pr.m`, both marked as not affecting simulation behaviour, and no code reads them. The
    negative half of that — that no code reads them — rests on a `grep` for `stub` over the EIGRP
    sources and headers returning zero hits, which is a negative result: I can say the shipped EIGRP
    model implements no stub behaviour, not that OPNET 14.5 has none anywhere.
12. **The behaviour of the root's cross-AS link-failure scan** (§3.4). I verified the code: the
    "found" flag is not reset between ASes, so later ASes are invoked with their own index `i` after
    the first match. I did **not** observe the consequence in a live run, so whether it is reachable
    in a realistic multi-AS configuration is unverified.
13. **The exact set of `.nd.m` node models that instantiate an `eigrp` module**, and therefore which
    standard router models support EIGRP out of the box. I read the process models and their
    attribute interface, not the node models.
14. **Everything about the live simulator's numbers.** No scenario was run. Every number in §21 is
    derived from the verified constants and formulas, not measured. The first job after implementing
    is to run 4–5 of these against the real OPNET on the Windows VM with 20–30 seeds and compare
    aggregates, as `sim/CONTRACT.md` requires.

---

## 23. Where the implementation of this specification lives

`sim/modules/eigrp` (library `netlab_eigrp`, namespace `netlab::eigrp`). The map from this document
to the code, and the one structural decision worth stating here:

| this document | the code |
|---|---|
| §2 constants, enumerations | `include/netlab/eigrp/constants.hpp` |
| §19 switches | `include/netlab/eigrp/deviations.hpp` |
| §7 metric, delay table, offset lists | `metric.hpp`, `src/metric.cpp` |
| §14 packet format and TLVs | `message.hpp`, `src/message.cpp` |
| §5 interface, neighbour, topology and route tables | `tables.hpp`, `src/tables.cpp` |
| §16 attribute tree | `config.hpp`, `src/config.cpp`, `src/attributes.cpp` |
| §17, §18 statistics, logs, traces | `host.hpp`, `src/strings.cpp` |
| §6, §7.3, §7.4, §17 start-up and the receive path | `src/engine_core.cpp` |
| §8, §9 DUAL | `src/engine_dual.cpp` |
| §9.2, §9.4, §14.4, §14.5 message assembly | `src/engine_msg.cpp` |
| §11 summarisation | `src/engine_summary.cpp` |
| §12 redistribution | `src/engine_redist.cpp` |
| §13 failure and recovery | `src/engine_fail.cpp` |
| §3, §4, §15 the two process models | `processes.hpp`, `src/processes.cpp` |
| §21 acceptance tests | `tests/test_*.cpp`, named after the test numbers |

**The structural decision.** The per-AS protocol logic is an `AsEngine` that reaches the node only
through one interface, `AsHost` (the FIB, sending a message, timers, statistics, logs, traces). The
`eigrp_as` process model implements that interface on the `op_*` KP layer and `ip::RouteApi`; the
tests implement it as a recorder. The FSM tables of §3 and §4 are real: the process's transition
conditions test the parsed state the receive path of §4.1 produced, so the state machine still
decides what runs. The engine builds its own tables on the child's first invocation rather than in
the root's step 7 (§3.2), because the engine's host *is* the child; the order relative to everything
else the root does is unchanged, since the root invokes each child immediately after creating it.

Two further mechanical differences from the reference, both forced by our own modules and both
invisible in the results: our `packet` module's abstract own size *replaces* the declared field
sizes instead of adding to them, so the whole message size is set where the reference sets the bulk
size (§20.6); and `oms_routing_convergence_register` has no equivalent yet, so the four convergence
statistic names of §17.3 are registered directly and the trigger sites of §17.3 are reproduced
exactly.
