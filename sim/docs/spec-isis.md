# spec-isis — OPNET Modeler 14.5 IS-IS (`isis` / `isis_interface_fsm` / `isis_neighbor_fsm`)

Behaviour specification for a from-scratch NetLab `isis` module, written from a study of the real
OPNET Modeler 14.5 standard model library on this machine (`~/opnet_std/std/isis/`,
`~/opnet_std/std/include/`) and of the live installation in the Windows VM. Everything below is a
paraphrase in our own words; no OPNET text, code, comment, documentation prose or model file is
reproduced. Identifier names (states, transition conditions, attributes, statistics, packet fields,
constants, log classes) are kept verbatim, because our implementation has to expose the same names
— that is a fact about the interface we must reproduce, not copied prose.

The reader is an engineer who will implement IS-IS in C++23 on the NetLab process/FSM engine
(`sim/docs/process.md`) over the NetLab IP layer (`sim/docs/ip.md`) without ever looking at OPNET.

## Source tags

Every claim carries a tag naming the file it came from and is marked **VERIFIED** (I read it there
and say what I saw) or **UNVERIFIED** (inference, standards knowledge, or something the files do not
show). Unmarked rows of a table inherit the marking stated for that table.

| tag | file (under `~/opnet_std/std/`) | how read |
|---|---|---|
| `[const.h]` | `include/isis_const.h` (185 lines) | read in full |
| `[defs.h]` | `include/isis_defs.h` (509 lines) | read in full |
| `[pdu.h]` | `include/isis_pdu_support.h` (269 lines) | read in full |
| `[tlv.h]` | `include/isis_tlv_support.h` (154 lines) | read in full |
| `[id.h]` | `include/isis_id_support.h` (88 lines) | read in full |
| `[lvl.h]` | `include/isis_level_support.h` (67 lines) | read in full |
| `[intf.h]` | `include/isis_interface_support.h` (59 lines) | read in full |
| `[nbr.h]` | `include/isis_neighbor_support.h` (37 lines) | read in full |
| `[ls.h]` | `include/isis_ls_support.h` (59 lines) | read in full |
| `[sys.h]` | `include/isis_system_support.h` (234 lines) | header scanned, prototypes used |
| `[conv.h]` | `include/oms_routing_convergence.h` | read in full |
| `[root.c]` | `isis/isis.pr.c` (142 862 bytes) — root process, generated C | FSM block read in full; `isis_proc_init`, `isis_sv_init`, `isis_startup_parameters_parse`, `isis_net_list_parse`, `isis_intf_info_parse`, `isis_redist_init`, `isis_redist_set`, `isis_message_receive`, `isis_message_process`, `isis_ls_change`, `isis_routing_table_calc_wrapper`, `isis_routing_table_calc`, `isis_ext_route_info_process`, `isis_system_status_change` read in full |
| `[intf.c]` | `isis/isis_interface_fsm.pr.c` (51 106 bytes) | FSM block read in full; every helper (`sv_init`, `state_change`, `current_event`, the `*_message_process` family, `kill_all_neighbors`, `down`, all timer setters) read in full |
| `[nbrf.c]` | `isis/isis_neighbor_fsm.pr.c` (30 832 bytes) | read in full |
| `[intf.ex]` | `isis/isis_interface_support.ex.c` (45 588 bytes) | ISH/IIH send, `pdu_send`, `send_over_ip`, ISH/LAN-IIH receive, `iih_pdu_check`, `iih_is_two_way`, `iih_nbr_list_get`, `dis_elect`, CSNP/PSNP timer setters read in full |
| `[ls.ex]` | `isis/isis_ls_support.ex.c` (85 848 bytes) | `lsp_generate`, `psnp/csnp_pdu_send`, `lsp_retransmit`, `snp_pdu_rcvd`, `lsp_pdu_rcvd`, `sim_efficiency_check`, `satisfy_hold_and_exec`, `snp_pdu_send`, `lsp_entries_list_create`, `lsp_entries_list_process`, `flood`, `snp_entry_new`, `install_zero_seq_lsps` read in full; `psn_lsp_generate` scanned |
| `[sys.ex]` | `isis/isis_system_support.ex.c` (155 385 bytes) | `lsp_hdr_compare`, `lsp_lookup`, `area_graph_get`, `graph_edges_create`, `route_table_calc`, `route_install`, `rte_entry_compare`, `net_parse`, `system_type_check` read in full; `lsp_install`, `nh_entries_add`, `nh_psn_resolve`, `old_routes_update` scanned |
| `[pdu.ex]` | `isis/isis_pdu_support.ex.c` (59 321 bytes) | `isis_pdu_header_create`, `isis_pdu_header_check`, the TLV-append length arithmetic read in full |
| `[tlv.ex]` | `isis/isis_tlv_support.ex.c` (64 097 bytes) | every `*_value_set` (the functions that fix the modelled TLV length) read in full; print procedures scanned |
| `[nbr.ex]` | `isis/isis_neighbor_support.ex.c` (6 537 bytes) | read in full |
| `[log.ex]` | `isis/isis_notif_log_support.ex.c` (17 130 bytes) | handle creation and all seven writers read |
| `[pk]` | `isis/isis_pdu.pk.m` (3 387 bytes, binary) | decoded with `strings`/`xxd`: 3 fields |
| `[ici]` | `isis/isis_pkt_rcvd.ic.m` (537 bytes, binary) | decoded: 1 field |
| `[attr]` | `isis/isis.pr.m` (395 121 bytes, binary) | attribute interface and statistic declarations decoded with `strings -n 2` in file order plus targeted `xxd`; symbolic defaults, integer ranges and IEEE-754 big-endian doubles decoded by hand |
| `[vm]` | live install, `~/bin/winrun` into the Windows 7 VM | directory listings of `models/std/isis` and `models/std`, one NetDoctor rule file |
| `inferred` | not in the files | marked UNVERIFIED wherever it appears |

Four facts shape the whole port and are worth stating before the detail:

1. **There is no level-control process.** `[lvl.h]` declares `isis_level_control_create` and an
   `IsisT_Level_Control_Invoke_Info`, and `[defs.h]` carries a commented-out `Prohandle` for it, but
   no process model exists: the directory holds exactly three `.pr.m`/`.pr.c` pairs (`isis`,
   `isis_interface_fsm`, `isis_neighbor_fsm`). "Level control" is a plain data structure
   (`IsisT_Level_Control`) owned by the root process. **VERIFIED** `[lvl.h]`, `[defs.h]`, directory
   listing of `~/opnet_std/std/isis/` and `[vm]`.
2. **IS-IS runs over IPv4, not over the link layer.** Every PDU is handed to `ip_encap` inside an
   `ip_encap_req_v4` ICI addressed to the *directed broadcast address of the sending interface's
   subnet*, with `out_intf_index` set. There is no LLC/SNAP encapsulation and no `01:80:C2:...`
   multicast MAC. **VERIFIED** `[intf.ex]` (`isis_send_over_ip`).
3. **LSPs never age.** `remaining_life` exists in `IsisT_LS_PDU` and `IsisT_LSP_Entry` and is copied
   around, but it is set to 0 at creation and never computed, decremented, compared or acted upon.
   There is no refresh timer, no zero-age purge, no expiry. Database currency is decided by sequence
   number alone. **VERIFIED** `[ls.ex]`, `[sys.ex]`, `[pdu.ex]`, `[tlv.ex]` — the only writes to
   `remaining_life` in the whole directory are the `= 0` in `isis_ls_lsp_entry_create` and the
   field-by-field copies in `isis_pdu_copy` / `isis_tlv_lsp_entries_value_copy`.
4. **A large part of the attribute interface is decoration.** The GUI exposes overload bit,
   authentication passwords, address summarisation, route leaking ("Routes Propagation"), hello
   padding, sticky DR, partition handling, LSP lifetime/refresh/max-size, multipath threshold, mesh
   groups, iSPF, LDP sync, and per-protocol redistribution target level and metric type; the
   simulation code reads none of them, and most of their help text says so. §19 lists them all.
   **VERIFIED** `[attr]` plus a directory-wide grep: none of `Target Level`, `Metric Type`,
   `Address Summarization`, `Routes Propagation`, `Overload`, `Multipath`, `Refresh Interval`,
   `Max Lifetime`, `Max Size`, `Authentication`, `Partition` appears in any `.c` file of
   `~/opnet_std/std/isis/`.

Table of contents

1. Model hierarchy: what runs where
2. Constants, enumerations and architectural values
3. Addressing: NET/NSAP, system ID, area addresses, LAN ID, LSP ID
4. `isis` — root process state table
5. `isis_interface_fsm` — interface FSM
6. `isis_neighbor_fsm` — neighbour FSM
7. Adjacency formation
8. DIS election and pseudonode LSPs
9. PDU formats, field by field, and TLVs
10. ICIs and inter-process signalling
11. The LSP database
12. Flooding, SRM/SSN and CSNP/PSNP synchronisation
13. LSP generation
14. SPF, the area graph, metrics and route installation
15. Level-1 / level-2 interaction, external routes, redistribution
16. Attributes: exact names and defaults
17. Timers (summary card)
18. Statistics
19. Deliberate simplifications versus ISO 10589 / RFC 1195 / RFC 5308
20. Log messages and traces
21. How this plugs into the existing NetLab modules; missing `op_*` KPs
22. Acceptance tests
23. What I could not verify, and why

---

## 1. Model hierarchy: what runs where

| process model | kind | role |
|---|---|---|
| `isis` | root process of the `isis` processor module, one per node | reads the whole `IS-IS Parameters` attribute tree, owns `IsisT_System` (the router), the interface table, the two `IsisT_Level_Control` blocks, the LSP database handle and the IS-IS route table; receives every IS-IS packet from `ip_encap` and dispatches it to an interface FSM; owns LSP generation, SPF scheduling, external-route intake and node/link failure handling |
| `isis_interface_fsm` | dynamic child, **one per (interface, level)** | the circuit state machine: Down / Waiting / Calc DIS / Point-to-Point / DIS / DIS-Other; owns the IIH, wait, CSNP and PSNP timers of that level, the neighbour list of that level, and the DIS/LAN-ID state |
| `isis_neighbor_fsm` | dynamic child, **one per neighbour per (interface, level)** | the adjacency state machine: Initializing / Up / Down; owns the hold timer and, on point-to-point circuits, the IIH send timer |

**VERIFIED** `[root.c]`, `[intf.c]`, `[nbrf.c]`, `[defs.h]` (`IsisT_Interface::intf_fsm_ptr` is an
array of two `IsisT_Intf_FSM*`, one per `IsisT_Intf_Level`), `[intf.ex]`
(`isis_interface_fsm_create`), `[nbr.ex]` (`op_pro_create ("isis_neighbor_fsm")`).

Consequences our engine must reproduce:

* A level-1-2 broadcast interface runs **two** independent interface FSMs and can have the local
  system be DIS at one level and DIS-Other at the other. Each level keeps its own neighbour
  processes even for the same physical neighbour. **VERIFIED** `[root.c]` (`isis_intf_info_parse`
  creates an FSM per level and inserts the interface into both level interface lists).
* Child invocation is **synchronous and nested** (`op_pro_invoke`), the argument being a short-lived
  `IsisT_Invoke_Info { int code; void* data; }` read back by the child with `op_pro_argmem_access`.
  The parent destroys the argument block immediately after the call returns, relying on the
  invocation having completed. **VERIFIED** `[root.c]` (`isis_message_process` destroys the
  `IsisT_Level_Packet_Data` right after `isis_interface_process_invoke`), `[intf.ex]`, `[nbr.ex]`.
* A neighbour process destroys **itself** on entering Down (`op_pro_destroy_options(op_pro_self())`
  inside its own enter executive, i.e. while it is on the invocation stack). **VERIFIED** `[nbrf.c]`.

### 1.1 Registration and start-up order

In the `Init` state's enter executive, on the begin-simulation interrupt, the root process:

1. caches its own module objid and process handle;
2. reads its own `process model` attribute and registers itself in the model-wide process registry
   for the node that owns it;
3. sets two registry attributes: `protocol` = `"isis"` (string) and `module ID` = its own objid;
4. registers `"isis"` with IP as a higher-layer protocol under the protocol id `IpC_Protocol_Isis`;
5. **disables** failure and recovery interrupts (re-enabled later, when IS-IS actually starts).

**VERIFIED** `[root.c]`.

IS-IS then blocks in `Init`. A packet that arrives in `Init` is destroyed (with an optional trace
line saying IS-IS is not active yet). The process only proceeds when IP sends it a **remote
interrupt with code 0** — the `IP_NOTIFICATION` condition. On it the process runs `isis_proc_init`
in the forced state `NET_check`, which:

1. initialises all IS-IS support packages;
2. runs `isis_sv_init` — reads the attribute tree, creates `IsisT_System`, the level control blocks,
   parses the NETs and the per-interface attributes, and creates the interface FSM children. A
   failure here returns `OPC_COMPCODE_FAILURE`;
3. creates an `IpT_Rte_Info`, points its `table_handle` at the IS-IS route table and its
   `inet_install_proc` at `isis_route_install`, and publishes it in the registry under
   `routing information`;
4. registers with the OMS convergence package as `OmsC_Protocol_ISIS` for the parent node;
5. schedules a **self interrupt at `isis_start_time` with code `ISISC_START_CODE` (0)**;
6. creates the list used to park interrupts that arrive before that moment.

If `isis_sv_init` failed, `CONFIG_ERROR` takes the FSM to `Stop`, which has no outgoing transition —
IS-IS is dead on that node for the rest of the run. Otherwise the FSM goes to `Wait`.
**VERIFIED** `[root.c]`.

The root also registers `ISIS System Ptr` (a pointer) in the registry, installs itself in the IP
common route table as a routing process under the unique id derived from `IPC_DYN_RTE_ISIS` with
`IPC_NO_MULTIPLE_PROC`, and registers route-map, route-policy and route-print callbacks for that id.
**VERIFIED** `[root.c]`.

### 1.2 Stream wiring

The `isis` module has exactly **one** outgoing stream, to `ip_encap`; `isis_sv_init` counts the
outgoing stream associations and aborts the whole simulation (`op_sim_end`) if the count is not 1.
The stream's `src stream` attribute gives the index IS-IS later sends on
(`IsisT_System::ip_outstrm`). Incoming packets arrive as stream interrupts; the model does not care
which input stream index they came on. **VERIFIED** `[root.c]`.

`isis` is reached from `ip_encap` by protocol demultiplexing, not by a fixed index, because of the
`Inet_Higher_Layer_Protocol_Register ("isis", IpC_Protocol_Isis)` call. **VERIFIED** `[root.c]`.

---

## 2. Constants, enumerations and architectural values

### 2.1 Interrupt codes `[const.h]` — **VERIFIED**

| name | value | used for |
|---|---|---|
| `ISISC_INIT_CODE` | −1 | first invocation of an interface or neighbour child |
| `ISISC_START_CODE` | 0 | self interrupt at the IS-IS start time |
| `ISISC_L1_RTE_TABLE_CALC_CODE` | 1 | route calc, both address families |
| `ISISC_L2_RTE_TABLE_CALC_CODE` | 2 | route calc (declared; never scheduled — see note) |
| `ISISC_MESSAGE_RCVD_CODE` | 3 | parent → interface child: a PDU arrived |
| `ISISC_LS_L1_FAIL_RECOVER_CODE` | 4 | link-state change: L1 failure/recovery |
| `ISISC_LS_L2_FAIL_RECOVER_CODE` | 5 | link-state change: L2 failure/recovery |
| `ISISC_LS_L1_INTF_CHANGE_CODE` | 6 | link-state change: L1 interface changed |
| `ISISC_LS_L2_INTF_CHANGE_CODE` | 7 | link-state change: L2 interface changed |
| `ISISC_LS_L1_NBR_CHANGE_CODE` | 8 | link-state change: L1 neighbour changed |
| `ISISC_LS_L2_NBR_CHANGE_CODE` | 9 | link-state change: L2 neighbour changed |
| `ISISC_LS_L1_SIG_CHANGE_CODE` | 10 | link-state change: TE significant change |
| `ISISC_LS_L2_EXT_ROUTE_CODE` | 11 | link-state change: external route changed |
| `ISISC_INTERFACE_DOWN_CODE` | 20 | parent → interface child |
| `ISISC_INTERFACE_UP_CODE` | 21 | parent → interface child |
| `ISISC_WAIT_TIMER_CODE` | 22 | interface child self interrupt |
| `ISISC_NEIGHBOR_CHANGE_CODE` | 23 | → interface child: re-run the DIS election |
| `ISISC_IIH_RCVD_CODE` | 30 | interface child → neighbour child (point-to-point IIH) |
| `ISISC_LAN_TWO_WAY_CODE` | 31 | interface child → neighbour child (LAN IIH that lists us) |
| `ISISC_LAN_ONE_WAY_CODE` | 32 | interface child → neighbour child (LAN IIH that does not list us) |
| `ISISC_ISH_NOT_MATCH_CODE` | 33 | declared, never used in the model code |
| `ISISC_KILL_NBR_CODE` | 34 | tear this adjacency down |
| `ISISC_L1_IPV4_RTE_TABLE_CALC_CODE` | 40 | route calc, IPv4 topology only |
| `ISISC_L1_IPV6_RTE_TABLE_CALC_CODE` | 41 | route calc, IPv6 topology only |

Note on code 2: `ISISC_L2_RTE_TABLE_CALC_CODE` appears in the `ROUTING_TABLE_CALC` transition
condition but nothing in the model ever schedules it; both levels are driven from codes 1/40/41.
**VERIFIED** `[root.c]`: a grep for the symbol finds only the macro definition and the condition.

The two macros `ISISC_IS_L1_CHANGE(code)` / `ISISC_IS_L2_CHANGE(code)` classify codes
{4, 6, 8, 10} and {5, 7, 9, 11} respectively. **VERIFIED** `[const.h]`.

### 2.2 Levels, states and types `[defs.h]`, `[pdu.h]` — **VERIFIED**

```
IsisT_Level            : IsisC_Level_1 = 1, IsisC_Level_2 = 2, IsisC_Level_1_2 = 3   (bitmask!)
IsisT_Intf_Level       : IsisC_Intf_Level_1 = 0, IsisC_Intf_Level_2 = 1, IsisC_Intf_Level_Max = 2
IsisT_Interface_Type   : IsisC_Intf_Type_P2P = 0, IsisC_Intf_Type_Broadcast = 1
IsisT_LAN_DIS_Status   : IsisC_LAN_DIS = 0, IsisC_LAN_DIS_Other = 1
IsisT_Interface_State  : Down = 0, Up, P2P, Waiting, Calc_DIS, DIS, DIS_Other, Loopback
IsisT_Neighbor_State   : Down = 0, Initializing, Up
IsisT_Rte_Type         : IsisC_Rte_L1_Internal = 1, IsisC_Rte_L2_Internal = 2, IsisC_Rte_External = 3
IsisT_IP_Support       : IsisC_No_IP = 0, IsisC_IPv4 = 1, IsisC_IPv6 = 2, IsisC_Both_IP = 3 (bitmask)
IsisT_Topology         : IsisC_IPv4_Topology = 0, IsisC_IPv6_Topology = 1, IsisC_Num_Topology = 2
IsisT_Graph_Type       : IsisC_Metric = 0, IsisC_TE_Metric, IsisC_Delay, IsisC_Num_Graphs
IsisT_PDU_Type         : Invalid = -1, L1_LAN_IIH = 0, L2_LAN_IIH, P2P_ISH, P2P_IIH,
                         L1_LSP, L2_LSP, L1_CSNP, L2_CSNP, L1_PSNP, L2_PSNP, Max = 10
IsisT_LSP_Flag_Type    : IsisC_LSP_SRM_Flag = 0, IsisC_LSP_SSN_Flag = 1
IsisT_Flag_Oper_Type   : Clr = 0, Set, Get
```

`IsisT_Level` being a bitmask is load-bearing: `system_type & level` is how the code tests whether a
level is active, so `IsisC_Level_1_2` satisfies both tests. Our port must keep the same numeric
values or the `&` tests break. **VERIFIED** `[root.c]`, `[ls.ex]`.

The PDU type values are the model's own contiguous 0-based ordering, **not** the ISO 10589 PDU type
codes; they are what travels in the packet's `Type` field and in the modelled header.
**VERIFIED** `[pdu.h]`.

### 2.3 Metric limits and metric style `[const.h]` — **VERIFIED**

| name | value | meaning |
|---|---|---|
| `ISISC_METRIC_STYLE_NARROW` | 1 | |
| `ISISC_METRIC_STYLE_WIDE` | 2 | |
| `ISISC_METRIC_STYLE_BOTH` | 3 | |
| `ISISC_MAX_LINK_METRIC_NARROW` | 63 | 6-bit link metric |
| `ISISC_MAX_PATH_METRIC_NARROW` | 1023 | 10-bit path metric |
| `ISISC_MAX_LINK_METRIC_WIDE` | 16 777 215 | 24-bit link metric |
| `ISISC_MAX_PATH_METRIC_WIDE` | 4 261 412 864 | 2^32 − 2^25 |
| `ISISC_INVALID_METRIC` | 4 294 967 295 | 2^32 − 1 |

### 2.4 System and LSP option bitmasks `[const.h]` — **VERIFIED**

System options (`IsisT_System::options`, an `unsigned char`):
`ISISC_OPT_WIDE_METRICS_L1` = 1<<0, `ISISC_OPT_WIDE_METRICS_L2` = 1<<1,
`ISISC_OPT_HELLO_PADDING` = 1<<2, `ISISC_OPT_STICKY_DR` = 1<<3,
`ISISC_OPT_PARTITION_REPAIR` = 1<<4.

Only the two wide-metric bits are ever read. `HELLO_PADDING` and `STICKY_DR` are set from the
attributes and never tested; `PARTITION_REPAIR` is never even set. **VERIFIED** `[root.c]` plus a
directory-wide grep for each symbol (two hits total, both assignments).

LSP bit fields (`IsisT_LS_PDU::lsp_bit_fields`, an `unsigned short`):
`ISISC_LSP_PARTITION_REPAIR` = 1<<7, `ISISC_LSP_ERROR_METRIC` = 1<<6,
`ISISC_LSP_EXPENSE_METRIC` = 1<<5, `ISISC_LSP_DELAY_METRIC` = 1<<4,
`ISISC_LSP_DEFAULT_METRIC` = 1<<3, `ISISC_LSP_DATABASE_OVERLOAD` = 1<<2,
`ISISC_LSP_LEVEL_2` = 1<<1, `ISISC_LSP_LEVEL_1` = 1<<0.

The model **sets** only `LEVEL_1`, `LEVEL_2` and `DEFAULT_METRIC` and **reads** only `LEVEL_2` and
`DEFAULT_METRIC` (when a level-1-only router looks for the nearest attached level-2 router).
`DATABASE_OVERLOAD` is never set and never read: the overload bit is not modelled. **VERIFIED**
`[ls.ex]`, `[sys.ex]`, plus a grep for `lsp_bit_fields` across the directory (8 hits).

In a generated LSP the bit field is therefore:

| system type | bits set |
|---|---|
| Level-1 only | `LEVEL_1` |
| Level-2 only | `LEVEL_2` + `DEFAULT_METRIC` |
| Level-1-2 | `LEVEL_1` + `LEVEL_2` + `DEFAULT_METRIC` |

and it is set the same way in a level-1 LSP as in a level-2 LSP — the bits describe the *system*, not
the LSP. The "attached" indication a level-1-only router searches for is
`LEVEL_2` plus `DEFAULT_METRIC`, which every level-2-capable router sets unconditionally; there is no
reachability test behind it. **VERIFIED** `[ls.ex]`, `[sys.ex]`.

### 2.5 Other architectural constants `[const.h]`, `[pdu.h]`, `[tlv.h]` — **VERIFIED**

| name | value | meaning |
|---|---|---|
| `ISISC_EQUAL` / `ISISC_UNEQUAL` | 0 / 1 | comparison results |
| `ISISC_NODE_DOWN` / `ISISC_NODE_UP` | 0 / 1 | |
| `ISISC_LINK_DOWN` / `ISISC_LINK_UP` | 0 / 1 | |
| `ISISC_REDIST_DISABLED` | −2 | sentinel in the redistribution metric |
| `ISISC_SYSTEM_ID_STR_MAX_LEN` | 32 | hex characters |
| `ISISC_AREA_ID_STR_MAX_LEN` | 32 | hex characters |
| `ISISC_LSP_ID_STR_MAX_LEN` | 32 | hex characters |
| `ISISC_NET_STR_MAX_LEN` | 64 | characters |
| `ISISC_INTF_INDEX_INVALID` | −1 | |
| `ISISC_MESSAGE_BUFF_SIZE` | 257 | |
| `ISISC_SMALL_STR_SIZE` / `ISISC_MED_STR_SIZE` / `ISISC_LARGE_STR_SIZE` | 33 / 129 / 257 | |
| `ISISC_DEFAULT_SYS_ID` | the string `00.0000.0000.0000.0000.00` | placeholder DIS system id at FSM init |
| `ISISC_DEFAULT_START_TIME` | 10 | seconds; also the floor on the configured start time |
| `ISISC_WAIT_MULTIPLIER` | 1.5 | wait interval = hello interval × 1.5 |
| `ISISC_DEFAULT_ID_LEN` | −1 | "compare the whole id" |
| `ISISC_PDU_HEADER_LEN` | 64 | **bits**; size of the packet's `Header` field |
| `ISISC_TLV_LSP_ENTRIES_LEN` | 8 | bytes per LSP entry, before the LSP-ID length is added |

Per-PDU-type header lengths in **bytes, assuming a zero-length system id** (`[pdu.h]`):
LAN IIH 15, P2P IIH 14, P2P ISH 10, LSP 21, CSNP 15, PSNP 11.

---

## 3. Addressing: NET/NSAP, system ID, area addresses, LAN ID, LSP ID

### 3.1 `IsisT_Id` — **VERIFIED** `[id.h]`

An IS-IS identifier is stored as a NUL-terminated **upper-case hex character string** plus an
`id_len` that is the *modelled* length in bytes — half the number of hex characters. Every size
computation uses `id_len`; every comparison uses the character string. A port should keep the same
two-part representation (or a byte array plus a canonical hex renderer), because the lexicographic
order of the character string is what decides DIS election and LSP database ordering, and because
`isis_id_len` feeds the packet-size arithmetic.

```
IsisT_Id { char* id;  unsigned int id_len; }    // id_len == strlen(id)/2
IsisT_Area_Id = IsisT_Id ;  IsisT_System_Id = IsisT_Id
```

Constructors: `isis_id_create`, `isis_id_from_str_create(str)`,
`isis_id_lan_id_create(system_id, circuit_id)` (appends one byte),
`isis_id_lsp_id_create(system_id, pseudonode_number, lsp_number)` (appends two bytes).
Comparisons: `isis_id_compare(a, b, len)` with `len = ISISC_DEFAULT_ID_LEN` meaning "whole id", and
`isis_id_and_id_length_compare(a, b)` which also compares the lengths. Predicates
`isis_id_is_psn_id`, `isis_id_is_psn_lsp_id`. **VERIFIED** `[id.h]`.

### 3.2 NET parsing — **VERIFIED** `[sys.ex]` (`isis_system_net_parse`)

With `sys_id_len` the configured `System ID Length` in bytes:

```
sys_id_str_len = 2 * sys_id_len
if sys_id_str_len < 2 or sys_id_str_len > 32      -> IsisC_Error_Invalid_Sys_Id_Len
strip every '.', upper-case the rest;
   any character that is neither '.' nor a hex digit -> IsisC_Error_Bad_NET
s = the stripped string, n = len(s)
if n == 0 or n < sys_id_str_len + 4               -> IsisC_Error_Bad_NET
if the last two characters are not "00"           -> IsisC_Error_Bad_NET    # the N-selector
drop the last two characters;      n -= 2
system_id = the last sys_id_str_len characters;  drop them;  n -= sys_id_str_len
if n > 32                                         -> IsisC_Error_Bad_NET
area_id = what remains (2..32 hex characters)
```

So the shortest legal NET is area (at least 2 hex chars) + system id + `00`, the N-selector must be
exactly `00`, and dots are purely cosmetic. The area id is *everything* in front of the system id —
the model does not require the AFI/IDI structure of a real NSAP. **VERIFIED** `[sys.ex]`.

`isis_net_list_parse` reads the `Network Entity Titles` rows and enforces
(**VERIFIED** `[root.c]`, `[log.ex]`):

* zero rows → `isisnl_no_net_configured` (configuration **error**); `isis_sv_init` fails and the node
  ends in `Stop`;
* a row that fails to parse → `isisnl_invalid_net` (configuration **error**); that NET is skipped;
* more rows than `Maximum Area Addresses` → `isisnl_too_many_nets` (configuration **warning**); only
  the first `Maximum Area Addresses` NETs are used;
* two accepted NETs whose system-id parts differ → `isisnl_nets_with_different_system_id`
  (configuration **error**); the system id of the **first** NET wins.

The accepted area ids become `IsisT_System::area_addr_lptr`; the system id becomes
`IsisT_System::system_id_ptr`. **VERIFIED** `[root.c]`.

### 3.3 Circuit id, LAN id, LSP id — **VERIFIED** `[root.c]`, `[intf.ex]`, `[ls.ex]`

* **Circuit id** = `(unsigned char)(ip interface index + 1)`, recomputed from the interface index
  wherever it is needed; stable for the run and unique within a node with fewer than 255 interfaces.
* **LAN id** = system id followed by the circuit id (one byte). Each interface FSM starts with its
  own LAN id and replaces it with the DIS's LAN id when the local system loses the election.
* A **neighbour's** id as advertised in an IS-Neighbours TLV is that neighbour's system id followed
  by a zero byte — a zero circuit byte, not the real pseudonode. That is how both IIHs and
  point-to-point LSPs name a neighbour.
* **LSP id** = system id, then pseudonode number (one byte), then LSP number (one byte). A router's
  own LSP always has pseudonode number 0 and LSP number 0: there is exactly one LSP per router per
  level and no LSP fragmentation. A pseudonode LSP uses the DIS's system id with the circuit id as
  the pseudonode number.

Because `isis_id_compare` with a truncated length can confuse a system id with an LSP id built on
it, `isis_system_route_table_calc` explicitly builds the local LSP id (system id, 0, 0) before
looking up the root vertex. Our port should use full-length typed ids and avoid the problem
entirely. **VERIFIED** `[sys.ex]`.

### 3.4 Area matching — **VERIFIED** `[intf.ex]`, `[id.h]`

Two systems "share an area" if any area id in one list equals any area id in the other
(`isis_id_area_lists_compare`). That test drives the level-1 adjacency check of §7.3.
