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
| `query_neighbor` | `IpT_Address` | the neighbour whose query made this destination active, or `IPC_ADDR_INVALID` |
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

### 5.4 Connected networks at initialisation

`eigrp_tables_conn_ntwrk_init` walks the IP interface table and, for each interface that runs EIGRP
for this AS, creates a topology destination and a route-table destination for the connected network
with one route whose `connected` flag is true, `successor_addr` the interface address, and
`cost = advertised_cost = fd = best_cost` equal to the interface metric (§7.4). Loopback interfaces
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
        return 1.0                           # note: K1 is NOT tested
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
- **The "all Ks are zero ⇒ metric 1" special case omits K1 from its test.** With the defaults
  `K1 = 1, K3 = 1` it is not reached; with `K1 = 1, K3 = 0` and everything else 0 it returns 1.0,
  although the bandwidth term is non-zero. **VERIFIED** `[met.c]`. Deviation 19.2.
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
The trace label is `eigrp_offsets`. **VERIFIED** `[as.c]`.

**UNVERIFIED**: exactly which TLV field the offset is added to (cost only, or delay as well) — I did
not read the body of `eigrp_offsets_apply` (`[as.c]` lines 5614–5700). See §22.

### 7.7 IGRP: the shared part

IGRP is a separate process model (`igrp`, one state machine, 599 lines of `.pr.m`, 6540 lines of
generated C) with its own packet format and its own periodic-update timers. What it shares with
EIGRP is exactly the **metric algebra**: the same five components, the same accumulation rules and
the same formula, **without** the ×256 scaling. The EIGRP model's own comment states that EIGRP
computes the IGRP metric and multiplies by `EIGRPC_METRIC_COEFFICIENT`. **VERIFIED** `[met.c]`
(comment and code), `[igrp]` (`IgrpT_Rte_Update` carries `dest_net_addr`, `delay`, `bandwidth`,
`mtu`, `reliability`, `load`, `hopcount` — the same five components plus hop count).

IGRP's own update record and its timer ICI are given in §14.3 for completeness. Everything else
about IGRP (periodic updates, flash updates, holddown, poison reverse, the three timers) is **out of
scope for this document** and not needed by the EIGRP port. **UNVERIFIED** beyond the packet format.
