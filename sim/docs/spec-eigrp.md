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
| `[tbl.c]` | `eigrp/eigrp_table_support.ex.c` (1918) | read as cited |
| `[log.c]` | `eigrp/eigrp_notif_log_support.ex.c` (1033) | log handles plus every log writer read |
| `[pk]` | `eigrp/eigrp_message.pk.m`, `igrp/igrp_message.pk.m` | binary; decoded with `strings`/`xxd` |
| `[attr]` | `eigrp/eigrp.pr.m` (274 829 bytes, binary, XML-imported) | attribute interface decoded with `strings -t d` + `xxd`; IEEE-754 big-endian doubles decoded by hand |
| `[gdf]` | `C:\Program Files\OPNET\14.5.A\models\std\eigrp\eigrp_metric_compute_support.gdf` | read through `winrun 'type ...'` on the live install |
| `[igrp]` | `igrp/igrp_message.pk.m`, `igrp/igrp_timer.ic.m`, `igrp/igrp.pr.c` | read as cited |
| `inferred` | not in the files | marked UNVERIFIED everywhere it appears |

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
| 0 | `INIT` | unforced, initial | `eigrp_sv_init_start()`; then **disable** `OPC_INTRPT_FAIL` and `OPC_INTRPT_RECOVER` | read `op_intrpt_type()`/`op_intrpt_code()`; if the interrupt is a stream interrupt, destroy the packet and its contents (`eigrp_msg_destroy`) |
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
| `SHUTDOWN` | forced, unconditional | — | — | `SHUTDOWN` |
| `IMPORT` | forced, unconditional | — | — | `IMPORT` |

`WAIT` has **no default transition**: an interrupt matching none of the three conditions leaves the
process in `WAIT` with nothing executed. **VERIFIED** `[root.c]`.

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
2. `module_memory.debug_mode = op_sim_debug()`.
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
later AS is invoked too with that AS's own interface index (an oddity, not a feature — test for it);
and a link event is delivered with the interface index already resolved, so the child never
re-searches. **VERIFIED** `[root.c]`.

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
