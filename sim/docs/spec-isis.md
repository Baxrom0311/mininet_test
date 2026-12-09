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

---

## 4. `isis` — root process state table

Six states in one FSM. **VERIFIED** `[root.c]` (FSM block read in full), `[attr]` (state and
transition names).

| # | state | kind | enter executive |
|---|---|---|---|
| 0 | `Init` | unforced | on begin-simulation only: registry + protocol registration, disable fail/recover interrupts (§1.1) |
| 1 | `Wait` | unforced | nothing (waiting out the start time) |
| 2 | `Idle` | unforced | nothing |
| 3 | `import_rte_table` | unforced | disable fail and recover interrupts; nothing else |
| 4 | `NET_check` | **forced** | `isis_status = isis_proc_init()` |
| 5 | `Stop` | unforced | nothing; no outgoing transition at all |

Exit executives: `Init`, `Wait` and `Idle` each latch `op_intrpt_type()` and `op_intrpt_code()` into
locals; `Init` additionally destroys any packet that arrived on a stream.

Transition conditions, in evaluation order per state:

| condition | definition |
|---|---|
| `IP_NOTIFICATION` | remote interrupt, code 0 |
| `IMPORT_TABLE` | remote interrupt, the simulation-wide routing-table import/export flag is `IP_RTE_TABLE_IMPORT`, and the code is `IP_IMPORT_TABLE` |
| `ISIS_START` | self interrupt, code `ISISC_START_CODE` |
| `ISIS_MESSAGE_RCVD` | any stream interrupt |
| `ROUTING_TABLE_CALC` | (self **or** process) interrupt with code 1, 2, 40 or 41 |
| `EXT_ROUTE` | process interrupt, code `IPC_EXT_RTE_REMOTE_INTRPT_CODE` |
| `SIG_CHANGE` | process interrupt, code `IPTEC_INTRPT_CODE_SIG_CHANGE` |
| `FAILURE_RECOVERY` | failure **or** recovery interrupt |
| `LS_CHANGE` | process interrupt with code 4, 5, 6, 7, 8 or 9, **or** self interrupt with code 10 or 11 |
| `CONFIG_ERROR` | `isis_proc_init()` returned failure |

| from | condition | to | action | label in the model |
|---|---|---|---|---|
| `Init` | `IMPORT_TABLE` | `import_rte_table` | — | `tr_10` |
| `Init` | `IP_NOTIFICATION` | `NET_check` | — | `IP Notification` |
| `Init` | default | `Init` | — | `default_transition` |
| `Wait` | `ISIS_START` | `Idle` | `isis_start_processing()` | `Start` |
| `Wait` | default | `Wait` | `isis_intrpt_info_store(type, code)` — park the interrupt | `default_transition_0` |
| `Idle` | `ISIS_MESSAGE_RCVD` | `Idle` | `isis_message_receive()` | `message` |
| `Idle` | `ROUTING_TABLE_CALC` | `Idle` | `isis_routing_table_calc_wrapper(code)` | `Route Calc` |
| `Idle` | `FAILURE_RECOVERY` | `Idle` | `isis_failure_recovery()` | `Failure Recovery` |
| `Idle` | `EXT_ROUTE` | `Idle` | `isis_ext_route()` | `External Route` |
| `Idle` | `SIG_CHANGE` | `Idle` | `isis_sig_change()` | `Significant Change` |
| `Idle` | `LS_CHANGE` | `Idle` | `isis_ls_change(code)` | `tr_13` |
| `import_rte_table` | default | `import_rte_table` (forced self-loop) | — | `tr_11` |
| `NET_check` | `CONFIG_ERROR` | `Stop` | — | `tr_16` |
| `NET_check` | default | `Wait` | — | `IP Notification_0` |
| `Stop` | — | — | missing transition | — |

`Idle` is the steady state: every event is a self-loop, so the root process never leaves `Idle` once
IS-IS has started.

Root state variables worth naming, because they are the damping state a port must keep
(**VERIFIED** `[root.c]`): `isis_system_ptr`, `isis_start_time`, `isis_intrpt_info_lptr` (parked
interrupts), `isis_lsp_gen_evh1` / `isis_lsp_gen_evh2` (L1/L2 LSP-generation call handles),
`isis_rt_calc_evh`, `isis_ls_change_ext_evh`, `isis_ls_change_sig_ip_evh`, `isis_pdu_ici_ptr`,
`isis_unique_proc_id`, and the two `IsisT_Rte_Wrapper_Call_Code` arrays `L1_WRAPPER_CODE` /
`L2_WRAPPER_CODE` indexed by topology, initialised to
{`IsisC_Rte_Calc_L1_IPv4`, `IsisC_Rte_Calc_L1_IPv6`} and
{`IsisC_Rte_Calc_L2_IPv4`, `IsisC_Rte_Calc_L2_IPv6`}.

### 4.1 `isis_start_processing` — **VERIFIED** `[root.c]` (head and guards read in full)

1. Read the parent node's `condition` attribute. If the node is failed, return at once — IS-IS stays
   silent and will be started by the later recovery interrupt.
2. Bring every non-loopback interface whose IP interface is operational up: the per-level interface
   FSM children are invoked with `ISISC_INTERFACE_UP_CODE`.
3. Mark the system active (`IsisT_System::isis_active`).
4. Re-enable failure and recovery interrupts.
5. Replay every interrupt parked in `Wait` through `isis_pending_interrupts_process`.

The relative order of 2–5 inside the function body is **UNVERIFIED** (I read the node-condition
guard and the function's head, not every line). What matters for a port — that parked interrupts are
replayed and that fail/recover becomes enabled only now — is VERIFIED.

### 4.2 `isis_ls_change(code)` — **VERIFIED** `[root.c]`

```
now = sim_time()
if ISISC_IS_L1_CHANGE(code) and no L1 LSP-gen call is pending:
    schedule_call(now + 0.1, IsisC_Level_1, isis_ls_lsp_generate, system)
if no L2 LSP-gen call is pending:                      # NOTE: unconditional on the code
    schedule_call(now + 0.1, IsisC_Level_2, isis_ls_lsp_generate, system)
if code != ISISC_LS_L1_SIG_CHANGE_CODE:
    if the node supports IPv4 and no IPv4 route-calc event is pending:
        schedule_self(now + 0.5, ISISC_L1_IPV4_RTE_TABLE_CALC_CODE)
    if the node supports IPv6 and no IPv6 route-calc event is pending:
        schedule_self(now + 0.5, ISISC_L1_IPV6_RTE_TABLE_CALC_CODE)
```

Two constants to reproduce exactly: **0.1 s** LSP-generation damping and **0.5 s**
route-calculation damping. Note the asymmetry — an L1-only change still schedules an L2 LSP
generation, which then returns immediately inside `isis_ls_lsp_generate` if the system is not
level-2.

### 4.3 `isis_routing_table_calc(topology)` — **VERIFIED** `[root.c]`

For each level the system runs, if no calc call is already pending for that (level, topology):

```
since = now - last_rt_calc_time[level][topology]
delay = 0                        if since >  rt_calc_time[level][topology]
      = rt_calc_time - since     otherwise
last_rt_calc_time[level][topology] = now        # in BOTH branches
schedule_call(now + delay, wrapper_code[level][topology], rte_table_calc_new, system)
```

`rt_calc_time` is `SPF Calculation Parameters.Level-N.Minimum Interval` (default 5 s); for a
level-1-2 system both levels use the *minimum* of the two configured intervals. The initial
`last_..._time` is minus that interval, so the very first calculation runs with delay 0.
**VERIFIED** `[root.c]` (`isis_sv_init`, `isis_routing_table_calc`).

A port must decide consciously about the detail that `last_rt_calc_time` is set to `now` even when
the call is deferred, so the stamp records "when we last decided", not "when we last calculated".
§23 lists it as an open point; our implementation keeps OPNET's behaviour because it is what the
reference run will show.

`isis_routing_table_calc_wrapper(code)` maps code 1 → both topologies, 40 → IPv4 only, 41 → IPv6
only, anything else → fatal error. **VERIFIED** `[root.c]`.

### 4.4 Failure and recovery — **VERIFIED** `[root.c]`

A failure or recovery interrupt is classified by the object id it carries:

* the parent **node** → `isis_system_status_change(objid, new_status)`: walk every physical IP
  interface (skipping each one's sub-interfaces via `ip_rte_num_subinterfaces_get`) and fail or
  recover it with `isis_link_fail_recover(index)`, accumulating which circuit types were affected;
  if the node went down, additionally delete every IS-IS route from the IP common route table
  (`isis_system_old_routes_delete`);
* a **connected link** → `isis_connected_link_fail_recover_check(objid)` finds the interface index
  the link belongs to and `isis_link_fail_recover` is called for that one.

`isis_link_fail_recover(index)` invokes the interface FSM children of that interface with
`ISISC_INTERFACE_UP_CODE` or `ISISC_INTERFACE_DOWN_CODE` and returns the affected levels; the root
then posts the matching `ISISC_LS_L*_FAIL_RECOVER_CODE` process interrupt to itself so that §4.2
runs. **UNVERIFIED** in the last detail: I verified the function names, the interface walk, the
route deletion and that `LS_CHANGE` accepts codes 4/5 as *process* interrupts, but did not read the
posting site line by line.

### 4.5 PDU intake — `isis_message_receive` / `isis_message_process` — **VERIFIED** `[root.c]`

```
pk  = op_pk_get(op_intrpt_strm())
ici = op_intrpt_ici()
if op_pk_format(pk) != "isis_pdu":                     destroy pk and ici; return
pdu = op_pk_nfd_access(pk, "PDU Fields")               # the live IsisT_PDU, not a copy
if not isis_pdu_header_check(system, pdu->header):     # §9.2
    isisnl_discard_packet(header, node_name, "PDU Header check failed.")
    destroy pk and ici; return
read and free the ICI's src_addr and dest_addr (ip_encap allocated them dynamically)
intf_addr = ici["interface_received"]                  # an InetT_Address*
intf = isis_system_intf_ptr_from_ip_addr(system, *intf_addr)
if intf == nil:                                        destroy pk, ici, intf_addr; return
if the PDU is any IIH type:
    accept = isis_interface_iih_pdu_check(intf, pdu, &force_to_L2)        # §7.3
    if not accept:                                     destroy pk, ici, intf_addr; return
pdu_level = IsisC_Level_1_2            if the PDU is a P2P ISH
          = IsisC_Level_2              if force_to_L2
          = the PDU's own level        otherwise
if the PDU's level has no interface FSM on this interface:
    destroy pk, ici, intf_addr; return                 # level mismatch, trace only
for each level L in {1, 2} with (pdu_level & L) and (intf->circuit_type & L):
    copy  = isis_pdu_copy(pdu, pdu->pdu_len)
    data  = IsisT_Level_Packet_Data { pdu_ptr = copy, rcvd_intf_ptr = intf }
    isis_interface_process_invoke(intf, L, ISISC_MESSAGE_RCVD_CODE, data)   # synchronous
    destroy data                                       # the child owns `copy`
destroy pk, ici, intf_addr
```

Three consequences:

* A PDU arriving on a **level-1-2** circuit is **duplicated** and processed independently at both
  levels — including an ISH, which is explicitly given `IsisC_Level_1_2`. A single ISH on a
  level-1-2 point-to-point link therefore creates two neighbour processes, one per level.
* The receiving interface is found by **IP address**, not by an interface index: the ICI field is
  `interface_received` and carries the address of the receiving interface. The model's own
  `isis_pkt_rcvd` ICI (which has an `interface_rcvd` integer) is **not** used on this path.
* The original packet, and with it the original `IsisT_PDU`, is always destroyed; every level gets
  its own copy.

---

## 5. `isis_interface_fsm` — interface FSM

Seven states. **VERIFIED** `[intf.c]` (FSM block and every helper read in full).

| # | state | kind | meaning |
|---|---|---|---|
| 0 | `Init` | forced, unlabelled | initialise state variables from the invoke argument |
| 1 | `Down` | unforced | circuit not usable |
| 2 | `Waiting` | unforced | broadcast circuit waiting out the wait interval before its first DIS election |
| 3 | `Calc DIS` | **forced** | run the DIS election, then leave in the same event |
| 4 | `Point-to-Point` | unforced | steady state of a point-to-point circuit |
| 5 | `DIS` | unforced | steady state of a broadcast circuit on which we are the DIS |
| 6 | `DIS-Other` | unforced | steady state of a broadcast circuit on which someone else is |

Transition conditions — all of them test `current_event_code`, which the exit executive of every
unforced state recomputes with `isis_interface_fsm_current_event()`:

| condition | definition |
|---|---|
| `INTERFACE_UP` | event code == `ISISC_INTERFACE_UP_CODE` (21) |
| `INTERFACE_DOWN` | event code == `ISISC_INTERFACE_DOWN_CODE` (20) |
| `ISIS_MESSAGE_RCVD` | event code == `ISISC_MESSAGE_RCVD_CODE` (3) |
| `NEIGHBOR_CHANGE` | event code == `ISISC_NEIGHBOR_CHANGE_CODE` (23) |
| `WAIT_TIMER` | event code == `ISISC_WAIT_TIMER_CODE` (22) |
| `PT_TO_PT` | the parent interface's type is `IsisC_Intf_Type_P2P` |
| `DIS` | the FSM's `dis_status` is `IsisC_LAN_DIS` |
| `DIS_OTHER` | the FSM's `dis_status` is `IsisC_LAN_DIS_Other` |

| from | condition | to | action | label |
|---|---|---|---|---|
| `Init` | (forced default) | `Down` | — | `tr_10` |
| `Down` | `INTERFACE_UP && PT_TO_PT` | `Point-to-Point` | — | `tr_25` |
| `Down` | `INTERFACE_UP && !PT_TO_PT` | `Waiting` | — | `tr_44` |
| `Down` | default | `Down` | — | `tr_49` |
| `Waiting` | `WAIT_TIMER` | `Calc DIS` | — | `tr_27` |
| `Waiting` | `INTERFACE_DOWN` | `Down` | `isis_interface_fsm_down()` | `tr_43` |
| `Waiting` | `ISIS_MESSAGE_RCVD` | `Waiting` | — | `tr_63` |
| `Waiting` | default | `Waiting` | — | `tr_68` |
| `Calc DIS` | `DIS` | `DIS` | — | `tr_29` |
| `Calc DIS` | `DIS_OTHER` | `DIS-Other` | — | `tr_36` |
| `Point-to-Point` | `INTERFACE_DOWN` | `Down` | `isis_interface_fsm_down()` | `tr_26` |
| `Point-to-Point` | `ISIS_MESSAGE_RCVD` | `Point-to-Point` | — | `tr_66` |
| `DIS` | `NEIGHBOR_CHANGE` | `Calc DIS` | — | `tr_30` |
| `DIS` | `INTERFACE_DOWN` | `Down` | `isis_interface_fsm_down()` | `tr_46` |
| `DIS` | `ISIS_MESSAGE_RCVD` | `DIS` | — | `tr_65` |
| `DIS-Other` | `NEIGHBOR_CHANGE` | `Calc DIS` | — | `tr_38` |
| `DIS-Other` | `INTERFACE_DOWN` | `Down` | `isis_interface_fsm_down()` | `tr_39` |
| `DIS-Other` | `ISIS_MESSAGE_RCVD` | `DIS-Other` | — | `tr_64` |

`Calc DIS`, `Point-to-Point`, `DIS` and `DIS-Other` have **no default transition**: an event matching
nothing in those states is a missing-transition error in the engine. A port should treat it as a
hard error, exactly as OPNET does, rather than silently ignoring it. **VERIFIED** `[intf.c]` (the
generated `FSM_TRANSIT_SWITCH` for those states has no default case).

State variables (**VERIFIED** `[intf.c]`): `isis_intf_ptr`, `isis_intf_fsm_ptr`, `isis_system_ptr`,
`lan_iih_interval`, `lan_dis_iih_interval`, `isis_prev_dis_sysid_ptr`.

### 5.1 `Init` enter — `isis_interface_fsm_sv_init` — **VERIFIED** `[intf.c]`

Reads the invoke argument (the `IsisT_Intf_FSM*`), caches the parent interface and system pointers,
and for a **broadcast** interface:

* sets the DIS system id to the placeholder `ISISC_DEFAULT_SYS_ID`;
* `lan_iih_interval = lan_iih_send_interval` (this level's configured `Hello Interval`);
* `lan_dis_iih_interval = lan_iih_send_interval / hello_multiplier` — with the defaults
  10 / 3 = 3.3333… s.

Then clears `psnp_required`. Note the DIS hello interval is derived, not configurable.

### 5.2 `Down` enter and `isis_interface_fsm_down` — **VERIFIED** `[intf.c]`

`Down` enter: if the triggering event was a received PDU, run
`isis_interface_fsm_down_message_process`, which writes a packet-discard log entry (reason: a PDU
arrived on an interface in Down state) and destroys the PDU. Then
`isis_interface_fsm_state_change(IsisC_Intf_State_Down)`.

`isis_interface_fsm_state_change(new_state)` sets the **parent** interface's coarse state to `Down`
when `new_state == Down` and to `Up` otherwise, saves the FSM's old state into `prev_intf_state` and
installs the new one. That coarse `Up`/`Down` on the parent interface is what
`isis_interface_pdu_send` and `isis_ls_lsp_generate` test, and the reason a level-1-2 circuit that is
up at either level counts as up for both. **VERIFIED** `[intf.c]`, `[intf.ex]`, `[ls.ex]`.

`isis_interface_fsm_down()` — the transition action on every `INTERFACE_DOWN` arc — destroys the DIS
system-id *buffer* (keeping the `IsisT_Id` shell), cancels the LAN IIH, wait, CSNP and PSNP timers
(`isis_interface_fsm_timers_cancel`), and kills every neighbour of this (interface, level):
`isis_interface_fsm_kill_all_neighbors` removes each neighbour from the list and
`isis_neighbor_destroy`s it, which invokes the child with `ISISC_KILL_NBR_CODE` first.
**VERIFIED** `[intf.c]`, `[nbr.ex]`.

### 5.3 `Waiting` enter — **VERIFIED** `[intf.c]`

```
state_change(Waiting)
if the event was INTERFACE_UP and ip_rte_intf_is_unconnected(this interface) is false:
    isis_interface_fsm_lan_iih_timer_set(fsm, 0)   # sends an IIH now and arms the periodic timer
    isis_interface_fsm_wait_timer_set()            # single shot, wait_interval from now
if the event was a received PDU:
    isis_interface_fsm_waiting_message_process()   # = the generic LAN handler, §5.7
```

`wait_timer_set` arms the timer only if no event handle is valid yet (so it really is single-shot per
visit to `Waiting`) with `op_intrpt_schedule_self(now + wait_interval, ISISC_WAIT_TIMER_CODE)`.
`wait_interval` = `Hello Interval` × `ISISC_WAIT_MULTIPLIER` = 10 × 1.5 = **15 s** by default.
**VERIFIED** `[intf.c]`, `[root.c]`.

### 5.4 `Calc DIS` enter — **VERIFIED** `[intf.c]`

```
state_change(Calc_DIS)
destroy isis_prev_dis_sysid_ptr
isis_prev_dis_sysid_ptr = copy(fsm->dis_sysid_ptr)
fsm->dis_status = isis_interface_dis_elect(fsm)      # §8.1
```

The state is forced, so the FSM leaves it to `DIS` or `DIS-Other` within the same event.

### 5.5 `Point-to-Point` enter — **VERIFIED** `[intf.c]`

```
if the event was a received PDU: isis_interface_fsm_p2p_message_process()    # §5.7
state_change(P2P)
if the event was INTERFACE_UP and ip_rte_intf_is_unconnected(this interface) is false:
    isis_interface_fsm_ish_timer_set(intf, 0)   # sends an ISH now, arms the periodic ISH timer
    schedule_process(root, now, ISISC_LS_L1_INTF_CHANGE_CODE or ISISC_LS_L2_INTF_CHANGE_CODE)
```

A point-to-point circuit coming up asks the root process for a new LSP at this level immediately
(code 6 for level-1, 7 for level-2) **at the current time with no delay**; §4.2 then applies the
0.1 s damping.

### 5.6 `DIS` and `DIS-Other` enter/exit — **VERIFIED** `[intf.c]`

Both begin by processing a received PDU through the generic LAN handler, then
`state_change(DIS)` / `state_change(DIS_Other)`. The rest only runs when the FSM has just *arrived*
(`prev_intf_state != the new state`):

`DIS`:
1. cancel the LAN IIH timer;
2. `lan_iih_send_interval = lan_dis_iih_interval` (hello interval ÷ hello multiplier);
3. re-arm the LAN IIH timer, which sends an IIH immediately with the new (local) LAN id;
4. **generate the pseudonode LSP** for this circuit (`isis_ls_psn_lsp_generate`, §8.2);
5. if the elected DIS system id differs from `isis_prev_dis_sysid_ptr`, ask the root for a new self
   LSP at this level (process interrupt, code 6 or 7, at the current time); **otherwise** schedule a
   route calculation directly, as a process interrupt to the root at `now + 0.5` with code 1 (both
   families), 40 (IPv4 only) or 41 (IPv6 only), selected from the node's address-family support and
   from which of the two `rt_calc_evh` handles is still free.

`DIS-Other`: steps 1 and 3 only (the interval is *not* restored here), **no** pseudonode LSP, and
step 5 without the else branch — no new self LSP and no route calculation when the DIS did not
change.

The `DIS` **exit** executive restores `lan_iih_send_interval = lan_iih_interval` on every event, so a
router that stops being DIS is back on the slow hello rate.

### 5.7 PDU dispatch inside the interface FSM — **VERIFIED** `[intf.c]`

* `Down`: discard with a log entry.
* `Point-to-Point` (`isis_interface_fsm_p2p_message_process`):
  * `IsisC_PDU_P2P_ISH` → `isis_interface_ish_pdu_rcvd` (§7.1), then destroy the PDU;
  * `IsisC_PDU_P2P_IIH` → read the IIH's MT TLV; if its address-family support intersects this
    interface's support the invoke code is `ISISC_IIH_RCVD_CODE`, otherwise `ISISC_KILL_NBR_CODE`.
    If the interface has **no** neighbour yet the PDU is simply destroyed — a point-to-point IIH
    never creates a neighbour; only an ISH does. Otherwise the single neighbour at the head of the
    list is invoked with that code and takes ownership of the PDU;
  * anything else → `isis_interface_fsm_message_received(pdu)`, which routes the PDU to the
    neighbour FSM of the sender (LSP/CSNP/PSNP handling, §12).
* `Waiting`, `DIS`, `DIS-Other` (all three call `isis_interface_fsm_lan_message_process`):
  * any IIH type → `isis_interface_lan_iih_pdu_rcvd` (§7.2);
  * anything else → `isis_interface_fsm_message_received(pdu)`.

`isis_interface_fsm_message_received` matches the PDU's source system id against the neighbour list
and invokes that neighbour with `ISISC_MESSAGE_RCVD_CODE`. **UNVERIFIED** in detail: I read its
declaration and all of its call sites, and the neighbour FSM's handling of the resulting event
(§6.2, §6.3), but not its body. The observable behaviour is fixed at both ends: an LSP, CSNP or
PSNP from a neighbour in `Up` is processed; one from a neighbour in `Initializing` is dropped with a
log entry; one from an unknown sender cannot be processed at all.

### 5.8 Timers owned by the interface FSM — **VERIFIED** `[intf.c]`, `[intf.ex]`

All of them follow one shape: *if the handle is invalid or has no pending event, do the work now and
schedule the next call* — so calling the setter with code 0 both fires immediately and starts the
periodic chain. All use `op_intrpt_schedule_call` (a direct callback) except the wait timer, which
must drive a transition and is therefore a self interrupt.

| timer | period | work on each firing | guard |
|---|---|---|---|
| LAN IIH | `lan_iih_send_interval` (10 s; ÷ hello multiplier while DIS) | `isis_interface_iih_pdu_send` | simulation-efficiency check |
| ISH (point-to-point) | `ish_send_interval` (10 s) | `isis_interface_ish_pdu_send` | simulation-efficiency check |
| wait | `wait_interval` (15 s), single shot | self interrupt code 22 | handle must be invalid |
| CSNP | `csnp_interval` (10 s) | `isis_ls_csnp_pdu_send` | simulation-efficiency check |
| PSNP | **fixed 1.0 s** | send a PSNP if `psnp_required`; then `retrans_count++`; when `retrans_count >= retrans_interval` run `isis_ls_lsp_retransmit` and reset the counter | none |

The simulation-efficiency check (`isis_ls_sim_efficiency_check(interval)`) returns true if the
`Isis_Sim_Efficiency` global is disabled, or if it is enabled and `now + interval < Isis_Stop_Time`.
When it returns false the timer chain simply stops — IS-IS goes quiet towards the end of the run so
the tail of the simulation is not spent on control traffic. **VERIFIED** `[ls.ex]`.

The PSNP timer is the most surprising piece of the model: a **1-second tick** that doubles as the LSP
retransmission clock, with `retrans_interval` (the `Retransmit Interval` attribute, a double,
default 5.0) compared against an **integer tick count**, so it behaves as "retransmit every
⌈`retrans_interval`⌉ seconds". **VERIFIED** `[intf.ex]`, `[defs.h]` (`retrans_count` is a `short`,
`retrans_interval` a `double`).

---

## 6. `isis_neighbor_fsm` — neighbour FSM

Four states. **VERIFIED** `[nbrf.c]` (read in full).

| # | state | kind | meaning |
|---|---|---|---|
| 0 | `Init` | forced, unlabelled | initialise on the first invocation |
| 1 | `Down` | unforced | terminal: the process destroys itself on entry |
| 2 | `Initializing` | unforced | the adjacency is coming up |
| 3 | `Up` | unforced | the adjacency is usable |

Transition conditions (all on `current_event_code`):

| condition | definition |
|---|---|
| `P2P_IIH_RCVD` | `ISISC_IIH_RCVD_CODE` (30) |
| `LAN_TWO_WAY_RCVD` | `ISISC_LAN_TWO_WAY_CODE` (31) |
| `LAN_ONE_WAY_RCVD` | `ISISC_LAN_ONE_WAY_CODE` (32) |
| `ISIS_MESSAGE_RCVD` | `ISISC_MESSAGE_RCVD_CODE` (3) |
| `P2P_ISH_NOT_MATCH` | `ISISC_ISH_NOT_MATCH_CODE` (33) — defined, never used |
| `KILL_NBR` | `ISISC_KILL_NBR_CODE` (34) |

| from | condition | to | label |
|---|---|---|---|
| `Init` | (forced default) | `Initializing` | `tr_55` |
| `Initializing` | `P2P_IIH_RCVD` or `LAN_TWO_WAY_RCVD` | `Up` | `tr_49` |
| `Initializing` | `KILL_NBR` | `Down` | `tr_59` |
| `Initializing` | `LAN_ONE_WAY_RCVD` or `ISIS_MESSAGE_RCVD` | `Initializing` | `tr_62` |
| `Up` | `LAN_ONE_WAY_RCVD` | `Initializing` | `tr_51` |
| `Up` | `KILL_NBR` | `Down` | `tr_56` |
| `Up` | `P2P_IIH_RCVD` or `LAN_TWO_WAY_RCVD` or `ISIS_MESSAGE_RCVD` | `Up` | `tr_58` |
| `Down` | — | — | missing transition |

There is **no** transition out of `Down`: the state is only ever entered to die. Neither
`Initializing` nor `Up` has a default transition.

State variables: `isis_nbr_ptr`, `isis_intf_fsm_ptr`, `isis_intf_ptr`, `isis_system_ptr`.
**VERIFIED** `[nbrf.c]`.

### 6.1 `Init` enter — **VERIFIED** `[nbrf.c]`

If the current event is `ISISC_INIT_CODE` (−1), run `isis_neighbor_fsm_sv_init`, which caches the
neighbour, interface-FSM, interface and system pointers from the invoke argument. The state is
forced, so the FSM reaches `Initializing` in the same invocation.

### 6.2 `Initializing` enter — **VERIFIED** `[nbrf.c]`

```
if the parent interface is point-to-point:
    isis_neighbor_fsm_p2p_iih_timer_set(nbr, 0)   # sends a P2P IIH now, arms the periodic timer
if the event was ISIS_MESSAGE_RCVD:
    isis_neighbor_fsm_initializing_message_process(log = true)   # discard + packet-discard log
if the event was LAN_ONE_WAY_RCVD:
    isis_neighbor_fsm_initializing_message_process(log = false)  # discard, no log
state_change(Initializing)
```

So an LSP, CSNP or PSNP from a neighbour that is not yet `Up` is **dropped and logged**, and a
one-way LAN IIH is dropped silently. The one-way IIH is still what keeps the adjacency alive in
`Initializing`: the information it carried was already absorbed by the interface-level code before
the neighbour FSM was invoked (§7.2).

Note the asymmetry a port must keep: on a **point-to-point** circuit the periodic IIH send timer
lives in the *neighbour* process; on a **broadcast** circuit in the *interface* process. The
periodic ISH always lives in the interface process. A point-to-point circuit therefore sends ISHs
from the moment it is up and IIHs only from the moment a neighbour object exists.

### 6.3 `Up` enter — **VERIFIED** `[nbrf.c]`

```
if the event was P2P_IIH_RCVD or LAN_TWO_WAY_RCVD:
    isis_neighbor_fsm_up_iih_received()           # §6.5
if the event was ISIS_MESSAGE_RCVD:
    isis_neighbor_fsm_up_message_received()       # CSNP/PSNP -> §12.4 ; LSP -> §12.3
state_change(Up)
if prev_nbr_state == Initializing:
    intf_fsm->num_up_neighbors++
    if num_up_neighbors == 1:
        isis_interface_csnp_timer_set(intf_fsm, 0)    # first CSNP now, then every csnp_interval
        isis_interface_psnp_timer_set(intf_fsm, 0)    # the 1 s tick starts
```

The CSNP and PSNP timers are therefore **per (interface, level)** and start on the *first* adjacency
of that circuit-level, on broadcast **and** point-to-point circuits alike.

`isis_neighbor_fsm_up_message_received` dispatches on PDU type: L1/L2 CSNP and L1/L2 PSNP go to
`isis_ls_snp_pdu_rcvd` and the PDU is destroyed afterwards; L1/L2 LSP goes to
`isis_ls_lsp_pdu_rcvd` and the PDU is **not** destroyed, because the LSP machinery either installs
it in the database or destroys it itself. Any other type falls through the switch and the PDU is
destroyed. **VERIFIED** `[nbrf.c]`.

### 6.4 `Up` exit — **VERIFIED** `[nbrf.c]`

On every event recompute `current_event_code`; and if the event is `LAN_ONE_WAY_RCVD` or `KILL_NBR`
(i.e. the FSM is leaving `Up`):

```
intf_fsm->num_up_neighbors--
if num_up_neighbors == 0:
    cancel the CSNP timer (if the handle is valid)
    cancel the PSNP timer (if the handle is valid)
```

### 6.5 `isis_neighbor_fsm_up_iih_received` — **VERIFIED** `[nbrf.c]`

```
holding_time = the IIH's Holding Time field
isis_neighbor_hold_timer_reset(nbr, holding_time)
if the interface is broadcast:
    nbr->priority       = the IIH's Priority field
    nbr->nbr_lan_id_ptr = copy of the IIH's LAN ID field        # the old one is destroyed first
read the MT TLV -> nbr->nbr_ip_ver_support, nbr->nbr_mt_attach_status
    (a missing MT TLV is read as IPv4-only)
if the neighbour supports IPv4 and nbr->nbr_address is still invalid:
    nbr->nbr_address = the first address of the IIH's IP Interface Addresses TLV
if the neighbour supports IPv6 and nbr->nbr_link_local_addr is still invalid:
    nbr->nbr_link_local_addr = the IIH's IPv6 Interface Address TLV
        (absent -> fatal simulation error)
destroy the PDU
```

The neighbour's IPv4 address and IPv6 link-local address are latched on **first** sight and never
updated; its priority and LAN id are refreshed from every IIH.

### 6.6 `Down` enter — **VERIFIED** `[nbrf.c]`

Cancel the hold timer if it is valid **and** pending, `state_change(Down)`, then
`op_pro_destroy_options(op_pro_self(), OPC_PRO_DESTROY_OPT_NONE)` — the process destroys itself from
inside its own enter executive. Our engine must allow a process to request its own destruction while
it is on the invocation stack and defer teardown until the invocation unwinds;
`sim/docs/process-kp-coverage.md` records exactly that semantics for `op_pro_destroy`.

### 6.7 The hold timer — **VERIFIED** `[nbr.ex]`

`isis_neighbor_hold_timer_reset(nbr, holding_time)`: cancel the old handle if valid, then — subject
to the same simulation-efficiency test as the hello timers —
`op_intrpt_schedule_call(now + holding_time, 0, isis_neighbor_hold_timer_expired, nbr)`.
`holding_time` comes straight from the received IIH and is an **integer number of seconds**.

On expiry `isis_neighbor_hold_timer_expired` calls
`isis_interface_seek_and_destroy_neighbor(parent_intf_fsm, nbr)`: the *interface* removes the
neighbour from its list and destroys it. Destruction invokes the child with `ISISC_KILL_NBR_CODE`
first, so the FSM passes through the `Up` exit executive (decrementing `num_up_neighbors` and
possibly cancelling the CSNP/PSNP timers) into `Down`.

`isis_neighbor_create(system_id, intf_fsm)` starts the neighbour in
`IsisC_Neighbor_State_Initializing` with an invalid IPv4 address, a null LAN id and `IsisC_No_IP`
support, creates the `isis_neighbor_fsm` process and invokes it with `ISISC_INIT_CODE`.
`isis_neighbor_destroy` invokes with `ISISC_KILL_NBR_CODE`, clears the back pointer, destroys the
system id, the LAN id and the IPv6 address block, and frees the structure — the process itself is
left to destroy itself from `Down`. **VERIFIED** `[nbr.ex]`.

### 6.8 Who posts `ISISC_NEIGHBOR_CHANGE_CODE`

The interface FSM re-runs the DIS election on `NEIGHBOR_CHANGE`. I verified the condition, the
transition and the fact that the election reads only `Up` neighbours (§8.1), but I did **not** find
and read the call site that posts code 23 to the interface child. **UNVERIFIED**: the exact set of
events that triggers a re-election. §23 records it as an open point; T-12 of §22 pins the behaviour
we will implement (re-elect when a neighbour enters or leaves `Up`, and when an `Up` neighbour's
advertised priority or LAN id changes).

---

## 7. Adjacency formation

### 7.1 Point-to-point: the ISH handshake — **VERIFIED** `[intf.ex]`, `[intf.c]`

OPNET's point-to-point bring-up is a **two-PDU, two-stage** handshake, not the ISO three-way
handshake (there is no adjacency-state TLV anywhere in the model, §19.3):

1. A point-to-point circuit entering `Point-to-Point` starts sending **ISH** PDUs every
   `ish_send_interval` (default 10 s). An ISH carries nothing but the sender's system id.
2. `isis_interface_ish_pdu_rcvd(intf_fsm, pdu)` on the receiving side:
   * if the interface already has **more than one** neighbour, print a minor diagnostic naming the
     interface address and return false (the ISH is ignored);
   * if it has exactly one neighbour whose system id equals the ISH's source, nothing happens;
   * if it has exactly one neighbour with a *different* system id, that neighbour is removed from
     the list and destroyed (which sends it `ISISC_KILL_NBR_CODE`), and a new one is created;
   * if it has none, a new neighbour is created.
   Creation inserts the neighbour at the **head** of the list and invokes its FSM with
   `ISISC_INIT_CODE`, which lands in `Initializing` and immediately sends a **P2P IIH**.
3. The peer's P2P IIH arrives, the interface hands it to the single neighbour with
   `ISISC_IIH_RCVD_CODE`, and the neighbour FSM goes `Initializing → Up`.

So the adjacency comes up one IIH after the first ISH on each side; the ISH is what *creates* the
neighbour and the IIH is what *raises* it. A point-to-point IIH that arrives before any ISH is
discarded (§5.7).

### 7.2 Broadcast: the two-way check — **VERIFIED** `[intf.ex]`

`isis_interface_lan_iih_pdu_rcvd(intf_fsm, pdu)`:

```
nbr_id = the IIH's Source ID
code   = ISISC_LAN_TWO_WAY_CODE  if isis_interface_iih_is_two_way(intf, pdu)
       = ISISC_LAN_ONE_WAY_CODE  otherwise
search the level's neighbour list for nbr_id (prefix compare over the neighbour's id length)
if found:
    invoke that neighbour with `code`, handing it the PDU   (the neighbour FSM frees the PDU)
else:
    create a neighbour for nbr_id, insert it at the HEAD of the list   (-> Initializing, §6.2)
    if code == ISISC_LAN_TWO_WAY_CODE:
        invoke the new neighbour with that code and the PDU      # straight to Up, no extra cycle
    else:
        # absorb the IIH's information here, because the FSM would discard it
        read the MT TLV -> nbr_ip_ver_support, nbr_mt_attach_status (missing TLV => IPv4 only)
        if IPv4 and nbr_address invalid:   nbr_address = the IIH's IP Interface Addresses TLV
        if IPv6 and link-local invalid:    from the IPv6 Interface Address TLV
                                           (absent -> fatal simulation error)
        destroy the PDU
```

Two details worth copying exactly: a brand-new neighbour whose first IIH already lists us goes
**straight to `Up`** without a hello round trip; and the one-way branch does *not* latch the
neighbour's priority or LAN id (those are only read in `Up`, §6.5), so a neighbour that has never
been `Up` has priority 0 and a null LAN id and therefore cannot win a DIS election.

`isis_interface_iih_is_two_way(intf, pdu)`: if the interface supports IPv4, scan the IIH's
`IsisC_TLV_Type_IS_Neighbors` TLV (there should be exactly one) for an entry whose neighbour id
matches the local system id over the local system-id length; if that fails and the interface
supports IPv6, do the same over `IsisC_TLV_Type_IS_IPv6_Neighbors`. Return true on the first match.
**VERIFIED** `[intf.ex]`.

The IS-Neighbours TLV a node puts in its own IIH lists every neighbour of that (interface, level)
whose state is `Initializing` **or** `Up` and whose address-family support intersects the TLV's
family, identified by that neighbour's system id with a zero circuit byte appended. Metric, address
and interface index are deliberately left unset in an IIH's neighbour entries.
**VERIFIED** `[intf.ex]` (`isis_interface_iih_nbr_list_get`).

### 7.3 Acceptance checks on a received IIH — **VERIFIED** `[intf.ex]` (`isis_interface_iih_pdu_check`)

Run by the root process before the PDU reaches any FSM (§4.5). Returns accept/reject and sets
`force_to_L2`:

```
force_to_L2 = false
if the PDU is a Level-2 LAN IIH:                       accept, no area check at all
take the single Area Addresses TLV out of the PDU (not removed from it)
pdu_circuit_type = the IIH's Circuit Type field
area_match = any area id of this system equals any area id in the TLV
if area_match:                                         accept
else if intf->circuit_type == IsisC_Level_1 or pdu_circuit_type == IsisC_Level_1:
    reject                                             # a level-1-only circuit needs a common area
else:
    force_to_L2 = true; accept                         # usable for level-2 traffic only
```

`force_to_L2` makes the root deliver the PDU only to the level-2 interface FSM (§4.5), so two
level-1-2 routers in different areas form a level-2 adjacency only — the behaviour ISO 10589
requires, implemented here as a one-shot override rather than as adjacency state. A rejection is
traced but **not** logged as a packet discard.

### 7.4 When an adjacency goes down — **VERIFIED** `[nbrf.c]`, `[nbr.ex]`, `[intf.c]`

| cause | path |
|---|---|
| hold timer expiry | callback → `isis_interface_seek_and_destroy_neighbor` → `isis_neighbor_destroy` → `KILL_NBR` → `Down` |
| LAN IIH that no longer lists us | `LAN_ONE_WAY_RCVD` in `Up` → back to `Initializing`, **not** `Down` |
| P2P IIH whose MT support does not intersect ours | the interface sends `KILL_NBR` → `Down` |
| ISH from a different system id on a point-to-point circuit | old neighbour destroyed, new one created |
| interface goes down (link or node failure) | `isis_interface_fsm_down` kills every neighbour of that level |

There is **no** "adjacency down" notification path other than these; in particular I found nothing
in the model that sends `ISISC_LS_L1_NBR_CHANGE_CODE` or `ISISC_LS_L2_NBR_CHANGE_CODE` — see §23.

---

## 8. DIS election and pseudonode LSPs

### 8.1 `isis_interface_dis_elect(intf_fsm)` — **VERIFIED** `[intf.ex]`

```
destroy fsm->dis_sysid_ptr and fsm->lan_id_ptr
circuit_id = (unsigned char)(intf->intf_index + 1)
fsm->lan_id_ptr = lan_id(local system id, circuit_id)      # provisional: assume we win
dis_sys_id   = local system id
dis_priority = fsm->priority                               # our configured priority for this level
local_status = IsisC_LAN_DIS
fsm->dis_nbr_ptr = nil
for each neighbour n on this (interface, level), in list order:
    if n->nbr_state != Up:  continue
    if n->priority > dis_priority
       or (n->priority == dis_priority and compare(n->system_id, dis_sys_id) > 0):
        dis_priority = n->priority
        dis_sys_id   = n->nbr_system_id_ptr
        dis_lan_id   = n->nbr_lan_id_ptr
        fsm->dis_nbr_ptr = n
        local_status = IsisC_LAN_DIS_Other
fsm->dis_sysid_ptr = copy(dis_sys_id)
if local_status == IsisC_LAN_DIS_Other:
    destroy fsm->lan_id_ptr; fsm->lan_id_ptr = copy(dis_lan_id)   # the winner's LAN id
return local_status
```

Properties a port must reproduce:

* **Only `Up` neighbours take part.** A neighbour in `Initializing` is invisible to the election, so
  a LAN converges through "everybody claims to be DIS while alone", then re-elects as adjacencies
  come up.
* **Higher priority wins; ties break towards the greater system id** (`isis_id_compare` over the
  whole id, i.e. a byte-wise comparison of the upper-case hex strings). There is no SNPA/MAC
  tiebreak, because IS-IS here has no link-layer address of its own.
* The comparison is a strict improvement test against the current best, evaluated in neighbour-list
  order, so the result is order-independent for distinct (priority, system id) pairs.
* The winner's **LAN id** (its system id plus *its* circuit id for this LAN) becomes the local
  interface's LAN id and is what the local node advertises as the pseudonode in its own LSP.
* There is **no stickiness, no priority boost and no hold-down**: the `Sticky DR` attribute is read
  into `ISISC_OPT_STICKY_DR` and never tested (§2.4), so a higher-priority router that comes up
  later **pre-empts** the sitting DIS as soon as its adjacency reaches `Up` and a re-election runs.

The election itself does not change the interface state; the forced `Calc DIS` state's outgoing
transitions do (§5.4).

### 8.2 Pseudonode LSP — `isis_ls_psn_lsp_generate`

The pseudonode LSP is generated **only** by the router that has just become DIS on a circuit, in the
`DIS` enter executive, and only when it arrives there from `Calc DIS` (§5.6). **VERIFIED**
`[intf.c]` (the only call site), `[ls.h]`, `[defs.h]` (`IsisT_Level_Control::next_psn_seq_num` is a
counter separate from `next_lsp_seq_num`).

Its shape:

* an LSP whose LSP id is the DIS's system id, with the **circuit id** as the pseudonode number and
  LSP number 0;
* numbered from the level's **separate** `next_psn_seq_num` counter;
* describing the circuit's membership as IS-Neighbours entries, plus an MT TLV for the families the
  LAN carries;
* installed in the local LSP database and flooded like any other LSP (SRM set on every interface of
  that level, §12.1).

**UNVERIFIED** in these details, because I read `isis_ls_psn_lsp_generate` for structure and not line
by line: the exact metric used for the pseudonode's neighbour entries (ISO 10589 and the SPF code of
§14.2 both want 0, so that the link cost is charged once, on the router→pseudonode edge), whether the
DIS lists itself, and the exact TLV set. A reference run must confirm the metric; §23 records this
and T-13 of §22 pins what we implement.

There is **no** mechanism to **purge** a pseudonode LSP when a router stops being DIS: nothing sets a
zero sequence number or a zero lifetime, so the old pseudonode LSP stays in every database until
that router becomes DIS again and overwrites it with a higher sequence number. **VERIFIED** by
absence — a directory-wide grep for `psn` finds only id construction, the generator and the
`isis_id_is_psn_*` predicates. §19.5 and T-14 cover the consequence.
